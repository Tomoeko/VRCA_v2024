// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/mesh_cache.hpp"
#include "unity_common_bridge.h"
#include "vrca/shader_input.hpp"
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>

namespace vrca {
namespace {
std::ofstream create_file(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    return output;
}
std::filesystem::path resource(std::string_view relative) {
    const std::string text(relative);
    std::unique_ptr<char, decltype(&std::free)> path(vrca_resource_path(text.c_str()), &std::free);
    return path ? std::filesystem::path(path.get()) : std::filesystem::path{};
}
std::string plugin_meta(std::string_view path, std::string_view operating_system) {
    const auto identity = std::string("vrca.mesh-cache-plugin.v1:") + std::string(path);
    const auto guid =
        sha256(ByteView(reinterpret_cast<const std::uint8_t*>(identity.data()), identity.size()))
            .substr(0, 32);
    return "fileFormatVersion: 2\nguid: " + guid +
           "\nPluginImporter:\n  externalObjects: {}\n  serializedVersion: 2\n"
           "  iconMap: {}\n  executionOrder: {}\n  defineConstraints: []\n"
           "  isPreloaded: 0\n  isOverridable: 0\n  isExplicitlyReferenced: 0\n"
           "  validateReferences: 1\n  platformData:\n"
           "  - first:\n      Any: \n    second:\n      enabled: 0\n      settings: {}\n"
           "  - first:\n      Editor: Editor\n    second:\n      enabled: 1\n"
           "      settings:\n        CPU: " +
           (operating_system == "OSX" ? "AnyCPU" : "x86_64") +
           "\n        DefaultValueInitialized: true\n        OS: " + std::string(operating_system) +
           "\n  userData: \n  assetBundleName: \n  assetBundleVariant: \n";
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

    const auto index = resource("vrca/cache-bridge/manifest.tsv");
    if (index.empty()) {
        throw Error(
            "mesh cache bridge resources are missing; build/install the complete vrca target");
    }
    const auto bytes = read_file(index);
    if (bytes.size() > 16384) {
        throw Error("mesh cache bridge resource manifest exceeds its limit");
    }
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    std::string line;
    if (!std::getline(input, line) || line != "vrca.cache-bridge\t1") {
        throw Error("mesh cache bridge resource manifest is unsupported");
    }
    std::set<std::string> copied;
    while (std::getline(input, line)) {
        const auto tab = line.find('\t');
        if (tab == line.npos || line.size() > 1024) {
            throw Error("invalid mesh cache bridge resource row");
        }
        const auto path = shader_input_path(line.substr(0, tab));
        const auto hash = line.substr(tab + 1);
        const std::map<std::string, std::string> supported = {
            {"OSX/vrca_unity_cache.bundle", "OSX"},
            {"Windows/vrca_unity_cache.dll", "Windows"},
            {"Linux/vrca_unity_cache.so", "Linux"}};
        const auto found = supported.find(path);
        if (found == supported.end() || !copied.insert(path).second) {
            throw Error("unsupported or repeated mesh cache plugin resource");
        }
        const auto source = resource("vrca/cache-bridge/" + path);
        if (source.empty()) {
            throw Error("mesh cache plugin resource is missing");
        }
        const auto plugin = read_file(source);
        if (plugin.size() > 16 * 1024 * 1024 || sha256(plugin) != hash) {
            throw Error("mesh cache plugin resource hash differs");
        }
        const auto target = project / "Assets/Plugins/VRCA/Editor" / path;
        auto output = create_file(target);
        output.write(reinterpret_cast<const char*>(plugin.data()), std::streamsize(plugin.size()));
        output.close();
        auto meta = create_file(target.string() + ".meta");
        meta << plugin_meta(path, found->second);
    }
    if (copied.empty()) {
        throw Error("mesh cache bridge manifest has no plugin resources");
    }
}
} // namespace vrca
