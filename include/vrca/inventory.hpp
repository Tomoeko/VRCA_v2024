// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/bundle.hpp"
#include "vrca/value.hpp"
#include <map>
namespace vrca {
struct Asset {
    Object object;
    std::int32_t class_id = 0;
    std::string class_name;
    std::string name;
    std::string error;
    std::vector<std::string> container_paths;
    std::string hierarchy_path;
    std::int64_t root_game_object = 0;
    std::optional<Value> value;
};
struct AssetFile {
    std::string member_path;
    SerializedFile file;
    std::vector<Asset> assets;
};
struct Inventory {
    std::string source_hash;
    std::string engine_version;
    std::vector<AssetFile> files;
    std::size_t failed_objects = 0;
};
// Returned byte and schema views borrow bundle and the inventory's stable schema buffers.
[[nodiscard]] Inventory inspect_bundle(const Bundle& bundle, std::string source_hash);
void write_inventory_json(std::ostream& output, const Bundle& bundle, const Inventory& inventory,
                          std::string_view match = {});
} // namespace vrca
