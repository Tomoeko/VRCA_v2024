// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <array>
namespace vrca {
struct AnimationKey {
    float time = 0;
    float value = 0;
    float in_slope = 0;
    float out_slope = 0;
};
using AnimationChannel = std::vector<AnimationKey>;
enum class AnimationStorage { floating, position, rotation, scale, euler };
struct AnimationCurve {
    AnimationStorage storage = AnimationStorage::floating;
    std::string path;
    std::string attribute;
    std::int32_t class_id = 0;
    std::vector<AnimationChannel> channels;
};
enum class AnimationAliasKind { transform_path, blend_shape };
struct AnimationAlias {
    AnimationAliasKind kind = AnimationAliasKind::transform_path;
    std::uint32_t source_hash = 0;
    std::string generated_name;
};
struct AnimationRecovery {
    std::vector<AnimationCurve> curves;
    std::vector<std::string> issues;
    std::vector<AnimationAlias> aliases;
};
struct AnimationNames {
    std::map<std::uint32_t, std::string> paths;
    std::map<std::uint32_t, std::string> properties;
    std::map<std::uint32_t, std::string> blend_shapes;
};
[[nodiscard]] std::uint32_t unity_crc32(std::string_view text);
// Generates a printable name with the requested CRC32. It does not recover an original name.
// Search and memory are bounded; failure throws Error. Results are deterministic.
[[nodiscard]] std::string unity_crc32_alias(std::uint32_t hash);
[[nodiscard]] AnimationNames collect_animation_names(const AssetFile& file);
[[nodiscard]] AnimationRecovery recover_animation(const Asset& clip, const AnimationNames& names);
void write_animation_curves(std::ostream& output, const AnimationRecovery& recovery,
                            AnimationStorage storage);
} // namespace vrca
