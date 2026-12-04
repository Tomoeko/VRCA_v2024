// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include "vrca/project_names.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
namespace vrca {
[[nodiscard]] std::string source_asset_guid(std::string_view source_hash, std::string_view member,
                                            std::int64_t path_id);
// Recover only singleton optimizer GUIDs corroborated by the locked shader name
// and a unique material reference. Shared or conflicting identities remain synthetic.
[[nodiscard]] std::map<std::pair<std::string, std::int64_t>, std::string>
recover_locked_material_guids(const Inventory& inventory);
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
                    const std::filesystem::path& shader_evidence = {},
                    ProjectOptions options = {});
} // namespace vrca
