// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace vrca {
struct ProjectOptions {
    bool preserve_name_ids = false;
    std::vector<std::filesystem::path> reference_inputs{};
};
struct ProjectNames {
    std::map<std::int64_t, std::string> objects;
    std::map<std::string, std::string> paths;
    std::map<std::uint32_t, std::uint32_t> path_hashes;
    std::map<std::uint32_t, std::uint32_t> bone_name_hashes;
    std::map<std::string, std::string> bone_names;
};
// These are presentation names, never recovered original spellings. Parameters,
// blend-shape identifiers, shader names, GUIDs and serialized object IDs stay intact.
[[nodiscard]] std::string clean_object_name(std::string_view name);
[[nodiscard]] std::string project_file_stem(std::string_view name);
[[nodiscard]] ProjectNames plan_project_names(const AssetFile& file, ProjectOptions options);
// The returned asset still borrows the source inventory's schemas and byte views.
[[nodiscard]] Asset apply_project_names(const Asset& asset, const ProjectNames& names);
} // namespace vrca
