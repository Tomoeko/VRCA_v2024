// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <span>

namespace vrca {
struct MeshCacheLocation {
    std::int64_t path_id;
    std::string path;
    std::string guid;
};
// Retains original serialized bone-bound cache values separately from geometry.
// The Editor bridge applies them only to unchanged exported mesh assets.
void export_mesh_cache_support(const Inventory& inventory, const std::filesystem::path& project,
                               std::span<const MeshCacheLocation> locations);
} // namespace vrca
