// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace vrca {
struct ProjectAssetIdentity {
    std::int64_t path_id = 0;
    std::int32_t class_id = 0;
};
struct ProjectIdentities {
    std::string source_hash;
    std::string manifest_hash;
    std::map<std::string, ProjectAssetIdentity> paths;
};
[[nodiscard]] ProjectIdentities read_project_identities(const std::filesystem::path& manifest,
                                                       std::string_view source_hash);
// Unity lowercases asset container paths when building bundles. Match the
// declared export path, never a cleaned filename guessed from a display name.
[[nodiscard]] std::optional<std::int64_t>
project_asset_identity(const Asset& asset, const ProjectIdentities& identities);
} // namespace vrca
