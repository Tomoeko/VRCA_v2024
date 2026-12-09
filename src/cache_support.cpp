// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/cache_support.hpp"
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
void install_cache_bridge_resources(const std::filesystem::path& project) {
    const auto index = resource("vrca/cache-bridge/manifest.tsv");
    if (index.empty()) {
        throw Error(
            "Unity cache bridge resources are missing; build/install the complete vrca target");
    }
    const auto bytes = read_file(index);
    if (bytes.size() > 16384) {
        throw Error("Unity cache bridge resource manifest exceeds its limit");
    }
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    std::string line;
    if (!std::getline(input, line) || line != "vrca.cache-bridge\t1") {
        throw Error("Unity cache bridge resource manifest is unsupported");
    }
    std::set<std::string> copied;
    while (std::getline(input, line)) {
        const auto tab = line.find('\t');
        if (tab == line.npos || line.size() > 1024) {
            throw Error("invalid Unity cache bridge resource row");
        }
        const auto path = shader_input_path(line.substr(0, tab));
        const auto hash = line.substr(tab + 1);
        const std::map<std::string, std::string> supported = {
            {"OSX/vrca_unity_cache.bundle", "OSX"},
            {"Windows/vrca_unity_cache.dll", "Windows"},
            {"Linux/vrca_unity_cache.so", "Linux"}};
        const auto found = supported.find(path);
        if (found == supported.end() || !copied.insert(path).second) {
            throw Error("unsupported or repeated Unity cache plugin resource");
        }
        const auto source = resource("vrca/cache-bridge/" + path);
        if (source.empty()) {
            throw Error("Unity cache plugin resource is missing");
        }
        const auto plugin = read_file(source);
        if (plugin.size() > 16 * 1024 * 1024 || sha256(plugin) != hash) {
            throw Error("Unity cache plugin resource hash differs");
        }
        const auto target = project / "Assets/Plugins/VRCA/Editor" / path;
        auto output = create_file(target);
        output.write(reinterpret_cast<const char*>(plugin.data()), std::streamsize(plugin.size()));
        output.close();
        auto meta = create_file(target.string() + ".meta");
        meta << plugin_meta(path, found->second);
    }
    if (copied.empty()) {
        throw Error("Unity cache bridge manifest has no plugin resources");
    }
}
} // namespace vrca
