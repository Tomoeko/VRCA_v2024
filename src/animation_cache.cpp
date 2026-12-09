// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/animation_cache.hpp"
#include "vrca/shader_input.hpp"
#include <algorithm>
#include <fstream>
#include <set>

namespace vrca {
namespace {
const Value& field(const Value& value, std::string_view name) {
    const auto* found = value.find(name);
    if (!found) {
        throw Error("missing animation cache field: " + std::string(name));
    }
    return *found;
}
std::uint32_t float_bits(const Value& value) {
    if (value.kind != ValueKind::floating || value.width != 4) {
        throw Error("animation cache field is not float32");
    }
    return std::uint32_t(value.bits);
}
void write_transform(std::ostream& output, const Value& value, bool& first) {
    for (const auto name : {"t", "q", "s"}) {
        const std::string_view axes = name == std::string_view("q") ? "xyzw" : "xyz";
        for (const auto axis : axes) {
            if (!first) {
                output << ',';
            }
            first = false;
            output << float_bits(field(field(value, name), std::string_view(&axis, 1)));
        }
    }
}
} // namespace

void export_animation_cache_support(const Inventory& inventory,
                                    const std::filesystem::path& project,
                                    std::span<const CacheAssetLocation> locations) {
    if (locations.size() > 65536) {
        throw Error("animation cache entry limit exceeded");
    }
    std::size_t source_clips = 0;
    for (const auto& file : inventory.files) {
        source_clips += std::count_if(file.assets.begin(), file.assets.end(),
                                      [](const Asset& asset) { return asset.class_id == 74; });
    }
    if (source_clips != locations.size()) {
        throw Error("animation cache locations do not account for every source clip");
    }
    std::set<std::int64_t> seen_ids;
    std::set<std::string> seen_paths;
    std::set<std::string> seen_guids;
    std::vector<std::pair<const CacheAssetLocation*, const Asset*>> clips;
    for (const auto& location : locations) {
        const auto path = shader_input_path(location.path);
        if (path != location.path || !path.starts_with("Assets/Recovered/AnimationClip/") ||
            std::filesystem::path(path).extension() != ".anim" || location.guid.size() != 32 ||
            location.guid.find_first_not_of("0123456789abcdef") != std::string::npos ||
            location.guid.find_first_not_of('0') == std::string::npos ||
            !seen_ids.insert(location.path_id).second || !seen_paths.insert(path).second ||
            !seen_guids.insert(location.guid).second) {
            throw Error("invalid or repeated animation cache location");
        }
        const Asset* clip = nullptr;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.object.path_id == location.path_id && asset.class_id == 74) {
                    if (clip) {
                        throw Error("ambiguous original animation cache identity");
                    }
                    clip = &asset;
                }
            }
        }
        if (!clip || !clip->value) {
            throw Error("missing original animation cache identity");
        }
        const auto& size = field(*clip->value, "m_MuscleClipSize");
        const auto& legacy = field(*clip->value, "m_Legacy");
        if (size.kind != ValueKind::integer || size.bits > 16 * 1024 * 1024 ||
            legacy.kind != ValueKind::integer || legacy.bits > 1) {
            throw Error("invalid original animation cache size or legacy flag");
        }
        if (size.bits != 0 && legacy.bits == 0) {
            clips.emplace_back(&location, clip);
        }
    }
    const auto destination = project / "Recovery/animation-caches.json";
    std::filesystem::create_directories(destination.parent_path());
    std::ofstream output(destination, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << "{\"schema\":\"vrca.animation-caches\",\"version\":1,\"source_sha256\":"
           << json_string(inventory.source_hash)
           << ",\"scope\":\"derived start/stop transforms only\",\"source_clips\":"
           << locations.size()
           << ",\"uncached_or_legacy_clips\":" << locations.size() - clips.size() << ",\"clips\":[";
    bool first_clip = true;
    for (const auto& [location, clip] : clips) {
        if (!first_clip) {
            output << ',';
        }
        first_clip = false;
        const auto& muscle = field(*clip->value, "m_MuscleClip");
        output << "{\"path_id\":" << location->path_id
               << ",\"path\":" << json_string(location->path)
               << ",\"guid\":" << json_string(location->guid)
               << ",\"asset_sha256\":" << json_string(sha256(read_file(project / location->path)))
               << ",\"meta_sha256\":"
               << json_string(sha256(read_file(project / (location->path + ".meta"))))
               << ",\"source_muscle_clip_bytes\":" << field(*clip->value, "m_MuscleClipSize").bits
               << ",\"range_bits\":[" << float_bits(field(muscle, "m_StartTime")) << ','
               << float_bits(field(muscle, "m_StopTime")) << "],\"transform_bits\":[";
        bool first_word = true;
        write_transform(output, field(muscle, "m_StartX"), first_word);
        write_transform(output, field(muscle, "m_StopX"), first_word);
        output << "]}";
    }
    output << "]}\n";
    output.close();
    if (!clips.empty()) {
        install_cache_bridge_resources(project);
    }
}
} // namespace vrca
