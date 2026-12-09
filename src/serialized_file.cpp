// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/serialized_file.hpp"
#include "unity_common_bridge.h"
#include <algorithm>
#include <memory>
#include <set>

namespace vrca {
static Schema read_schema(Reader& reader, ByteView metadata, bool has_tree, bool reference_type,
                          bool big_endian, std::uint32_t format_version) {
    const auto wire_offset = reader.position();
    auto position = wire_offset;
    std::unique_ptr<VrcaSchema, decltype(&vrca_schema_free)> source(
        vrca_schema_read(metadata.data(), metadata.size(), &position, has_tree, reference_type,
                         big_endian, format_version),
        vrca_schema_free);
    if (!source) {
        throw Error("invalid or unsupported TypeTree at byte " + std::to_string(reader.position()));
    }
    reader.seek(position);
    Schema schema;
    schema.wire_offset = wire_offset;
    schema.class_id = vrca_schema_class_id(source.get());
    schema.script_index = vrca_schema_script_index(source.get());
    if (reference_type) {
        const auto identity = vrca_schema_reference_identity(source.get());
        if (!identity.class_name || !identity.namespace_name || !identity.assembly_name) {
            throw Error("reference type has no complete serialized identity");
        }
        schema.reference_class = identity.class_name;
        schema.reference_namespace = identity.namespace_name;
        schema.reference_assembly = identity.assembly_name;
    }
    const auto count = vrca_schema_node_count(source.get());
    if (count > 1'048'576) {
        throw Error("TypeTree exceeds node limit");
    }
    schema.nodes.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto view = vrca_schema_node(source.get(), index);
        schema.nodes.push_back({view.type, view.name, view.byte_size, view.meta_flags, view.version,
                                view.level, view.type_flags, count});
    }
    std::vector<std::size_t> ancestors;
    for (std::size_t index = 0; index < count; ++index) {
        while (!ancestors.empty() &&
               schema.nodes[ancestors.back()].level >= schema.nodes[index].level) {
            schema.nodes[ancestors.back()].end = index;
            ancestors.pop_back();
        }
        ancestors.push_back(index);
    }
    return schema;
}
SerializedFile read_serialized_file(ByteView bytes) {
    Reader header(bytes, true);
    auto metadata_size = header.uint_value(4);
    auto file_size = header.uint_value(4);
    const auto format_version = header.uint_value(4);
    auto data_offset = header.uint_value(4);
    std::uint64_t endian = 0;
    std::size_t header_size = 0;
    if (format_version == 22) {
        metadata_size = header.uint_value(8);
        file_size = header.uint_value(8);
        data_offset = header.uint_value(8);
        endian = header.uint_value(1);
        (void)header.take(7);
        header_size = 48;
    } else if (format_version == 21) {
        endian = header.uint_value(1);
        (void)header.take(3);
        header_size = 20;
    } else {
        throw Error("expected SerializedFile v21 or v22");
    }
    if (file_size != bytes.size()) {
        throw Error("serialized file size differs from member size");
    }
    if (endian > 1 || data_offset > bytes.size() || data_offset < header_size ||
        metadata_size > data_offset - header_size) {
        throw Error("invalid serialized metadata bounds or endianness");
    }
    SerializedFile file;
    file.format_version = static_cast<std::uint32_t>(format_version);
    file.bytes = bytes;
    file.big_endian = endian != 0;
    const auto metadata = bytes.first(header_size + static_cast<std::size_t>(metadata_size));
    Reader reader(metadata, file.big_endian);
    reader.seek(header_size);
    file.engine_version = reader.cstring(128);
    if (!supported_engine(file.engine_version)) {
        throw Error("unsupported serialized engine: " + file.engine_version);
    }
    if ((format_version == 21) != (file.engine_version == "2019.4.31f1")) {
        throw Error("unsupported serialized engine and format combination");
    }
    file.platform = static_cast<std::int32_t>(reader.int_value(4));
    const auto tree_flag = reader.uint_value(1);
    if (tree_flag > 1) {
        throw Error("invalid TypeTree presence flag");
    }
    file.has_type_tree = tree_flag != 0;
    const auto type_count = reader.count(65'536);
    for (std::size_t i = 0; i < type_count; ++i) {
        file.schemas.push_back(
            read_schema(reader, metadata, file.has_type_tree, false, file.big_endian,
                        file.format_version));
    }
    const auto object_count = reader.count();
    std::set<std::int64_t> path_ids;
    for (std::size_t i = 0; i < object_count; ++i) {
        reader.align(4);
        Object object;
        object.path_id = reader.int_value(8);
        const auto relative_offset = reader.uint_value(format_version == 22 ? 8 : 4);
        object.size = static_cast<std::size_t>(reader.uint_value(4));
        object.type_index = static_cast<std::size_t>(reader.uint_value(4));
        if (relative_offset > bytes.size() - data_offset ||
            object.size > bytes.size() - data_offset - relative_offset ||
            object.type_index >= file.schemas.size() || !path_ids.insert(object.path_id).second) {
            throw Error("invalid or duplicate object table row " + std::to_string(i));
        }
        object.offset = static_cast<std::size_t>(data_offset + relative_offset);
        file.objects.push_back(object);
    }
    auto ordered = file.objects;
    std::sort(ordered.begin(), ordered.end(),
              [](const Object& left, const Object& right) { return left.offset < right.offset; });
    std::size_t prior_end = static_cast<std::size_t>(data_offset);
    for (const auto& object : ordered) {
        if (object.size != 0) {
            if (object.offset < prior_end) {
                throw Error("overlapping serialized object payloads");
            }
            prior_end = object.offset + object.size;
        }
    }
    const auto script_count = reader.count();
    for (std::size_t i = 0; i < script_count; ++i) {
        (void)reader.take(4);
        reader.align(4);
        (void)reader.take(8);
    }
    const auto external_count = reader.count(65'536);
    for (std::size_t i = 0; i < external_count; ++i) {
        (void)reader.cstring();
        External external;
        external.guid = hex(reader.take(16));
        external.type = static_cast<std::int32_t>(reader.int_value(4));
        external.path = reader.cstring();
        file.externals.push_back(std::move(external));
    }
    const auto reference_count = reader.count(65'536);
    for (std::size_t i = 0; i < reference_count; ++i) {
        file.reference_schemas.push_back(read_schema(reader, metadata, file.has_type_tree, true,
                                                     file.big_endian, file.format_version));
    }
    (void)reader.cstring();
    if (reader.remaining() != 0) {
        throw Error("unaccounted serialized metadata bytes: " + std::to_string(reader.remaining()));
    }
    return file;
}
} // namespace vrca
