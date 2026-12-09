// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/value.hpp"
#include <bit>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <ostream>
#include <tuple>

namespace vrca {
const Value* Value::find(std::string_view name) const {
    for (const auto& child : children) {
        if (child.node->name == name) {
            return &child;
        }
    }
    return nullptr;
}
std::int64_t Value::integer() const {
    if (kind != ValueKind::integer) {
        throw Error("expected integer: " + node->name);
    }
    return std::bit_cast<std::int64_t>(bits);
}
std::string_view Value::string() const {
    if (kind != ValueKind::string) {
        throw Error("expected string: " + node->name);
    }
    return text;
}
const Value* Value::array() const {
    if (kind == ValueKind::array || kind == ValueKind::bytes) {
        return this;
    }
    return find("Array");
}
static unsigned scalar_width(std::string_view type) {
    if (type == "bool" || type == "char" || type == "SInt8" || type == "UInt8") {
        return 1;
    }
    if (type == "short" || type == "SInt16" || type == "unsigned short" || type == "UInt16") {
        return 2;
    }
    if (type == "int" || type == "SInt32" || type == "unsigned int" || type == "UInt32" ||
        type == "float" || type == "Type*") {
        return 4;
    }
    if (type == "long long" || type == "SInt64" || type == "unsigned long long" ||
        type == "UInt64" || type == "double" || type == "FileSize") {
        return 8;
    }
    return 0;
}
using ReferenceIdentity = std::tuple<std::string_view, std::string_view, std::string_view>;
struct DecodeContext {
    const SerializedFile& file;
    DecodeLimits limits;
    std::size_t budget;
    bool indexed_references = false;
    std::map<ReferenceIdentity, const Schema*> references;
};
static Value decode_node(const Schema& schema, std::size_t index, Reader& reader, std::size_t depth,
                         DecodeContext& context, const Value* parent);
static Value decode_reference_payload(const Node& node, Reader& reader, std::size_t depth,
                                       DecodeContext& context, const Value* parent) {
    if (!parent || parent->node->type != "ReferencedObject" || parent->children.size() != 2 ||
        node.name != "data" || node.byte_size != 0 || node.type_flags != 0 ||
        (node.meta_flags & 0x4000) != 0) {
        throw Error("managed reference data has no supported registry row context");
    }
    const auto* rid = parent->find("rid");
    const auto* type = parent->find("type");
    const auto* class_name = type ? type->find("class") : nullptr;
    const auto* namespace_name = type ? type->find("ns") : nullptr;
    const auto* assembly_name = type ? type->find("asm") : nullptr;
    if (!rid || rid->kind != ValueKind::integer || rid->width != 8 || !type ||
        type->node->type != "ReferencedManagedType" || type->children.size() != 3 ||
        !class_name || !namespace_name || !assembly_name) {
        throw Error("managed reference row has no complete identity");
    }
    const ReferenceIdentity identity{class_name->string(), namespace_name->string(),
                                     assembly_name->string()};
    Value result;
    result.node = &node;
    if (!context.indexed_references) {
        for (const auto& schema : context.file.reference_schemas) {
            const ReferenceIdentity key{schema.reference_class, schema.reference_namespace,
                                        schema.reference_assembly};
            const auto [found, unique] = context.references.emplace(key, &schema);
            if (!unique) {
                found->second = nullptr;
            }
        }
        context.indexed_references = true;
    }
    if (identity == ReferenceIdentity{"", "", ""}) {
        if (rid->bits != std::uint64_t(-2) || context.references.contains(identity)) {
            throw Error("empty managed reference identity has an unsupported RID or type");
        }
        return result;
    }
    if (identity == ReferenceIdentity{"Terminus", "UnityEngine.DMAT", "FAKE_ASM"}) {
        throw Error("managed registry terminators are unsupported");
    }
    const auto found = context.references.find(identity);
    if (found == context.references.end() || !found->second) {
        throw Error("managed reference type is missing or ambiguous");
    }
    const auto& schema = *found->second;
    if (schema.nodes.size() < 2 || schema.nodes.front().level != 0 ||
        schema.nodes.front().end != schema.nodes.size()) {
        throw Error("managed reference type has no root schema");
    }
    const auto end = schema.nodes.front().end;
    for (std::size_t child = 1; child < end; child = schema.nodes.at(child).end) {
        const auto& field = schema.nodes.at(child);
        if (field.end <= child || field.end > end) {
            throw Error("managed reference type has an invalid child boundary");
        }
        if (field.type_flags & 4) {
            if (field.type_flags != 4 || field.type != "ManagedReferencesRegistry" ||
                field.name != "references" || field.level != 1 || field.end != end) {
                throw Error("managed reference type has an unsupported registry boundary");
            }
            break;
        }
        result.children.push_back(decode_node(schema, child, reader, depth + 1, context, &result));
    }
    return result;
}
static Value decode_node(const Schema& schema, std::size_t index, Reader& reader, std::size_t depth,
                         DecodeContext& context, const Value* parent) {
    if (depth > context.limits.max_depth) {
        throw Error("decoded value exceeds depth limit");
    }
    if (context.budget == 0) {
        throw Error("decoded value exceeds element limit");
    }
    --context.budget;
    const auto& node = schema.nodes.at(index);
    if (node.type == "ReferencedObjectData") {
        return decode_reference_payload(node, reader, depth, context, parent);
    }
    if (node.type == "ManagedReferencesRegistry") {
        if (node.type_flags != 4 || node.level != 1 || node.name != "references" ||
            node.end != schema.nodes.front().end || index + 1 >= node.end ||
            schema.nodes[index + 1].name != "version" ||
            schema.nodes[index + 1].type != "int") {
            throw Error("unsupported managed registry schema boundary");
        }
        auto preview = reader;
        if (preview.uint_value(4) != 2) {
            throw Error("unsupported managed registry version");
        }
    }
    Value value;
    value.node = &node;
    value.width = scalar_width(node.type);
    if (node.type == "string") {
        value.kind = ValueKind::string;
        value.text = reader.string();
    } else if (node.type == "TypelessData") {
        value.kind = ValueKind::bytes;
        value.bytes = reader.take(reader.count(1024 * 1024 * 1024));
    } else if ((node.type_flags & 1) != 0) {
        value.kind = ValueKind::array;
        const auto count = reader.count(16'777'216);
        if (index + 2 >= node.end || schema.nodes[index + 1].name != "size") {
            throw Error("unsupported array schema: " + node.name);
        }
        const auto element_index = index + 2;
        const auto& element = schema.nodes[element_index];
        if (scalar_width(element.type) == 1 && element.end == element_index + 1 &&
            (element.meta_flags & 0x4000) == 0) {
            value.kind = ValueKind::bytes;
            value.bytes = reader.take(count);
        } else {
            if (count > context.budget ||
                (element.byte_size > 0 &&
                 count > reader.remaining() / static_cast<std::size_t>(element.byte_size))) {
                throw Error("array count exceeds remaining bytes or value budget");
            }
            value.children.reserve(count);
            for (std::size_t i = 0; i < count; ++i) {
                value.children.push_back(
                    decode_node(schema, element_index, reader, depth + 1, context, &value));
            }
        }
    } else if (value.width != 0) {
        value.kind = node.type == "float" || node.type == "double" ? ValueKind::floating
                                                                   : ValueKind::integer;
        value.unsigned_integer = node.type.starts_with("U") || node.type.starts_with("unsigned") ||
                                 node.type == "bool" || node.type == "char" ||
                                 node.type == "FileSize";
        if (value.kind == ValueKind::floating || value.unsigned_integer) {
            value.bits = reader.uint_value(value.width);
        } else {
            value.bits = std::bit_cast<std::uint64_t>(reader.int_value(value.width));
        }
    } else if (node.end > index + 1) {
        for (std::size_t child = index + 1; child < node.end; child = schema.nodes[child].end) {
            value.children.push_back(decode_node(schema, child, reader, depth + 1, context, &value));
        }
    } else if (node.byte_size == 0) {
        value.kind = ValueKind::structure;
    } else {
        throw Error("unsupported leaf type " + node.type + " / " + node.name);
    }
    if ((node.meta_flags & 0x4000) != 0) {
        reader.align(4);
    }
    return value;
}
Value decode_object(const SerializedFile& file, const Object& object, DecodeLimits limits) {
    if (limits.max_depth > 128) {
        throw Error("decoded depth policy exceeds supported limit");
    }
    const auto& schema = file.schemas.at(object.type_index);
    if (schema.nodes.empty()) {
        throw Error("no embedded TypeTree for class " + std::to_string(schema.class_id));
    }
    Reader reader(file.bytes.subspan(object.offset, object.size), file.big_endian, object.offset);
    DecodeContext context{file, limits, limits.max_values, false, {}};
    auto value = decode_node(schema, 0, reader, 0, context, nullptr);
    if (reader.remaining() != 0) {
        throw Error("object has " + std::to_string(reader.remaining()) + " unconsumed bytes");
    }
    return value;
}
std::optional<PPtr> as_pptr(const Value& value) {
    if (!value.node->type.starts_with("PPtr<")) {
        return std::nullopt;
    }
    const auto* file_id = value.find("m_FileID");
    const auto* path_id = value.find("m_PathID");
    if (!file_id || !path_id) {
        throw Error("malformed PPtr fields");
    }
    return PPtr{static_cast<std::int32_t>(file_id->integer()), path_id->integer()};
}
void write_value_json(std::ostream& output, const Value& value) {
    switch (value.kind) {
    case ValueKind::structure:
        output << '{';
        for (std::size_t i = 0; i < value.children.size(); ++i) {
            if (i != 0) {
                output << ',';
            }
            output << json_string(value.children[i].node->name) << ':';
            write_value_json(output, value.children[i]);
        }
        output << '}';
        break;
    case ValueKind::array:
        output << '[';
        for (std::size_t i = 0; i < value.children.size(); ++i) {
            if (i != 0) {
                output << ',';
            }
            write_value_json(output, value.children[i]);
        }
        output << ']';
        break;
    case ValueKind::bytes:
        output << "{\"byte_count\":" << value.bytes.size()
               << ",\"sha256\":" << json_string(sha256(value.bytes)) << '}';
        break;
    case ValueKind::string:
        output << json_string(value.text);
        break;
    case ValueKind::integer:
        if (value.unsigned_integer) {
            output << value.bits;
        } else {
            output << value.integer();
        }
        break;
    case ValueKind::floating: {
        const double number = value.width == 4
                                  ? double(std::bit_cast<float>(std::uint32_t(value.bits)))
                                  : std::bit_cast<double>(value.bits);
        if (std::isfinite(number)) {
            output << std::setprecision(17) << number;
        } else {
            output << "{\"float_bits\":" << value.bits << '}';
        }
        break;
    }
    }
}
} // namespace vrca
