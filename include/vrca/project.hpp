// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
namespace vrca {
[[nodiscard]] std::string source_asset_guid(std::string_view source_hash, std::string_view member,
                                            std::int64_t path_id);
struct ScriptReference {
    std::string guid;
    std::int64_t file_id = 0;
};
using ScriptMap = std::map<std::string, ScriptReference>;
[[nodiscard]] ScriptMap read_script_map(const std::filesystem::path& path);
// A project candidate is published transactionally. Its report retains unverified gates.
void export_project(const Bundle& bundle, const Inventory& inventory,
                    const std::filesystem::path& output, const ScriptMap& scripts,
                    const std::filesystem::path& sdk_root, const std::filesystem::path& source_path,
                    const std::filesystem::path& shader_evidence = {});
} // namespace vrca
