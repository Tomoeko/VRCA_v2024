// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

namespace vrca {
struct CacheAssetLocation {
    std::int64_t path_id;
    std::string path;
    std::string guid;
};
void install_cache_bridge_resources(const std::filesystem::path& project);
} // namespace vrca
