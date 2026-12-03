// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/value.hpp"
#include <bit>
#include <cmath>
#include <iomanip>
#include <limits>
#include <ostream>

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
static Value decode_node(const Schema& schema, std::size_t index, Reader& reader, std::size_t depth,
                         std::size_t& budget) {
    if (depth > 128 || budget == 0) {
        throw Error("decoded value exceeds depth or element limit");
    }
    --budget;
    const auto& node = schema.nodes.at(index);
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
            if (count > budget ||
                (element.byte_size > 0 &&
                 count > reader.remaining() / static_cast<std::size_t>(element.byte_size))) {
                throw Error("array count exceeds remaining bytes or value budget");
            }
            value.children.reserve(count);
            for (std::size_t i = 0; i < count; ++i) {
                value.children.push_back(
                    decode_node(schema, element_index, reader, depth + 1, budget));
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
            value.children.push_back(decode_node(schema, child, reader, depth + 1, budget));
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
Value decode_object(const SerializedFile& file, const Object& object) {
    const auto& schema = file.schemas.at(object.type_index);
    if (schema.nodes.empty()) {
        throw Error("no embedded TypeTree for class " + std::to_string(schema.class_id));
    }
    Reader reader(file.bytes.subspan(object.offset, object.size), file.big_endian, object.offset);
    std::size_t budget = 4'194'304;
    auto value = decode_node(schema, 0, reader, 0, budget);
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
