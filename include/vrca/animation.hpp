// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <array>
#include <functional>
namespace vrca {
struct NameReferences;
struct AnimationKey {
    float time = 0;
    float value = 0;
    float in_slope = 0;
    float out_slope = 0;
};
using AnimationChannel = std::vector<AnimationKey>;
enum class AnimationStorage { floating, position, rotation, scale, euler, object_reference };
struct AnimationObjectKey {
    float time = 0;
    PPtr value;
};
struct AnimationCurve {
    AnimationStorage storage = AnimationStorage::floating;
    std::string path;
    std::string attribute;
    std::int32_t class_id = 0;
    std::vector<AnimationChannel> channels;
    std::vector<AnimationObjectKey> object_keys;
    PPtr script;
    bool integer = false;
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
    std::map<std::uint32_t, std::string> material_properties;
    std::map<std::uint32_t, std::string> referenced_material_properties;
    std::string source_engine;
};
struct ScopedAnimationPath {
    std::string_view source_path;
    std::string_view scope_path;
    std::string_view relative_path;
};
// Views borrow the inventory's hierarchy strings. Includes descendants of nested
// Animator hosts; prefab-root paths are already available in the main inventory.
[[nodiscard]] std::vector<ScopedAnimationPath> animator_relative_paths(const AssetFile& file);
[[nodiscard]] std::uint32_t unity_crc32(std::string_view text);
// Generates a printable name with the requested CRC32. It does not recover an original name.
// Search and memory are bounded; failure throws Error. Results are deterministic.
[[nodiscard]] std::string unity_crc32_alias(std::uint32_t hash);
[[nodiscard]] AnimationNames collect_animation_names(const AssetFile& file,
                                                     const NameReferences* references = nullptr);
[[nodiscard]] AnimationRecovery recover_animation(const Asset& clip, const AnimationNames& names);
// Non-null script bindings require a writer relative to the exported clip.
using AnimationReference = std::function<std::string(PPtr)>;
void write_animation_curves(std::ostream& output, const AnimationRecovery& recovery,
                            AnimationStorage storage, const AnimationReference& reference = {});
} // namespace vrca
