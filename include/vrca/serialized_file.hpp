// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/binary.hpp"
namespace vrca {
struct Node {
    std::string type;
    std::string name;
    std::int32_t byte_size = 0;
    std::uint32_t meta_flags = 0;
    std::uint16_t version = 0;
    std::uint8_t level = 0;
    std::uint8_t type_flags = 0;
    std::size_t end = 0;
};
struct Schema {
    std::size_t wire_offset = 0;
    std::int32_t class_id = 0;
    std::uint16_t script_index = 0xffff;
    std::vector<Node> nodes;
    std::string reference_class;
    std::string reference_namespace;
    std::string reference_assembly;
};
struct Object {
    std::int64_t path_id = 0;
    std::size_t offset = 0;
    std::size_t size = 0;
    std::size_t type_index = 0;
};
struct External {
    std::string guid;
    std::int32_t type = 0;
    std::string path;
};
struct SerializedFile {
    std::uint32_t format_version = 22;
    std::string engine_version;
    std::int32_t platform = 0;
    bool big_endian = false;
    bool has_type_tree = false;
    std::vector<Schema> schemas;
    std::vector<Schema> reference_schemas;
    std::vector<Object> objects;
    std::vector<External> externals;
    ByteView bytes;
};
// Borrows the complete immutable input; it must outlive the returned file and decoded byte views.
[[nodiscard]] SerializedFile read_serialized_file(ByteView bytes);
} // namespace vrca
