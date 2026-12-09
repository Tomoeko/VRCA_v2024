// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/mesh_cache.hpp"
#include <fstream>
#include <set>

namespace vrca {
namespace {
std::ofstream create_file(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    return output;
}
} // namespace
void export_mesh_cache_support(const Inventory& inventory, const std::filesystem::path& project,
                               std::span<const MeshCacheLocation> locations) {
    if (locations.empty()) {
        return;
    }
    auto manifest = create_file(project / "Recovery/mesh-caches.json");
    manifest << "{\"schema\":\"vrca.mesh-caches\",\"version\":1,\"source_sha256\":"
             << json_string(inventory.source_hash) << ",\"meshes\":[";
    bool first = true;
    std::set<std::int64_t> seen;
    for (const auto& location : locations) {
        const Asset* mesh = nullptr;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.object.path_id == location.path_id && asset.class_id == 43) {
                    if (mesh) {
                        throw Error("ambiguous original mesh cache identity");
                    }
                    mesh = &asset;
                }
            }
        }
        if (!mesh || !mesh->value || !seen.insert(location.path_id).second) {
            throw Error("missing or repeated original mesh cache identity");
        }
        const auto* bounds = mesh->value->find("m_BonesAABB");
        const auto* rows = bounds ? bounds->array() : nullptr;
        if (!rows || rows->kind != ValueKind::array || rows->children.size() > 65536) {
            throw Error("unsupported original bone-bound cache");
        }
        if (!first) {
            manifest << ',';
        }
        first = false;
        manifest << "{\"path_id\":" << location.path_id
                 << ",\"path\":" << json_string(location.path)
                 << ",\"guid\":" << json_string(location.guid)
                 << ",\"asset_sha256\":" << json_string(sha256(read_file(project / location.path)))
                 << ",\"bits\":[";
        bool first_word = true;
        for (const auto& row : rows->children) {
            for (const auto side : {"m_Min", "m_Max"}) {
                const auto* vector = row.find(side);
                for (const auto axis : {"x", "y", "z"}) {
                    const auto* value = vector ? vector->find(axis) : nullptr;
                    if (!value || value->kind != ValueKind::floating || value->width != 4) {
                        throw Error("bone-bound coordinate is not a float32");
                    }
                    if (!first_word) {
                        manifest << ',';
                    }
                    first_word = false;
                    manifest << std::uint32_t(value->bits);
                }
            }
        }
        manifest << "]}";
    }
    manifest << "]}\n";
    manifest.close();

    install_cache_bridge_resources(project);
}
} // namespace vrca
