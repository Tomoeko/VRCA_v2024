// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/animation.hpp"
#include "animation_names.hpp"
#include "vrca/name_references.hpp"
#include "vrca/unity_yaml.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iomanip>
#include <limits>
#include <ostream>
#include <set>

namespace vrca {
static const Value& field(const Value& value, std::string_view name) {
    const auto* found = value.find(name);
    if (!found) {
        throw Error("missing animation field: " + std::string(name));
    }
    return *found;
}
static const std::vector<Value>& array_values(const Value& value) {
    const auto* array = value.array();
    if (!array || array->kind != ValueKind::array) {
        throw Error("expected animation value array");
    }
    return array->children;
}
static float number(const Value& value) {
    if (value.kind != ValueKind::floating || value.width != 4) {
        throw Error("expected float32 animation value");
    }
    return std::bit_cast<float>(std::uint32_t(value.bits));
}
static void add_name(std::map<std::uint32_t, std::string>& names, std::uint32_t hash,
                     std::string name) {
    const auto found = names.find(hash);
    if (found != names.end() && found->second != name) {
        throw Error("ambiguous animation name hash " + std::to_string(hash));
    }
    names.emplace(hash, std::move(name));
}
static void collect_field_names(const Value& value, const std::string& path,
                                const std::set<std::uint32_t>& wanted,
                                std::map<std::uint32_t, std::string>& names) {
    if (path.size() > 4096) {
        throw Error("animation property path exceeds limit");
    }
    if (!path.empty()) {
        const auto hash = unity_crc32(path);
        if (wanted.contains(hash)) {
            add_name(names, hash, path);
        }
    }
    if (as_pptr(value)) {
        return;
    }
    const auto* array = value.array();
    if (array && array->kind == ValueKind::array) {
        for (std::size_t i = 0; i < array->children.size(); ++i) {
            collect_field_names(array->children[i], path + ".Array.data[" + std::to_string(i) + "]",
                                wanted, names);
        }
    } else if (value.kind == ValueKind::structure) {
        for (const auto& child : value.children) {
            collect_field_names(child,
                                path.empty() ? child.node->name : path + '.' + child.node->name,
                                wanted, names);
        }
    }
}
static void add_material_property(AnimationNames& names, std::string_view property,
                                  const std::set<std::uint32_t>& wanted) {
    const auto hash = unity_crc32(property) & 0x0fffffffU;
    const auto add = [&](std::uint32_t attribute, std::string suffix) {
        if (wanted.contains(attribute)) {
            add_name(names.material_properties, attribute,
                     "material." + std::string(property) + suffix);
        }
    };
    add(hash | 0x80000000U, "");
    constexpr std::string_view vector_axes = "xyzw";
    constexpr std::string_view color_axes = "rgba";
    for (std::uint32_t i = 0; i < 4; ++i) {
        add(hash | (i << 28), "." + std::string(1, vector_axes[i]));
        add(hash | 0x40000000U | (i << 28), "." + std::string(1, color_axes[i]));
    }
}
std::vector<ScopedAnimationPath> animator_relative_paths(const AssetFile& file) {
    std::map<std::int64_t, const Asset*> game_objects;
    std::multimap<std::string_view, const Asset*> hierarchy;
    for (const auto& asset : file.assets) {
        if (asset.class_id == 1 && !asset.hierarchy_path.empty()) {
            if (!game_objects.emplace(asset.object.path_id, &asset).second) {
                throw Error("duplicate GameObject identity in animation hierarchy");
            }
            hierarchy.emplace(asset.hierarchy_path, &asset);
        }
    }
    std::set<std::int64_t> visited_hosts;
    std::vector<ScopedAnimationPath> paths;
    std::size_t path_bytes = 0;
    for (const auto& asset : file.assets) {
        if (asset.class_id != 95 || !asset.value) {
            continue;
        }
        const auto owner = as_pptr(field(*asset.value, "m_GameObject"));
        if (!owner || owner->file_id || !game_objects.contains(owner->path_id)) {
            throw Error("unresolved Animator host in animation hierarchy");
        }
        const auto& host = *game_objects.at(owner->path_id);
        if (!visited_hosts.insert(owner->path_id).second ||
            host.hierarchy_path.find('/') == std::string::npos) {
            continue;
        }
        const auto prefix = host.hierarchy_path + '/';
        for (auto descendant = hierarchy.lower_bound(prefix);
             descendant != hierarchy.end() && descendant->first.starts_with(prefix); ++descendant) {
            if (descendant->second->root_game_object != host.root_game_object) {
                continue;
            }
            const auto relative = descendant->first.substr(prefix.size());
            constexpr std::size_t kMaxPaths = 1'000'000;
            constexpr std::size_t kMaxPathBytes = 64 * 1024 * 1024;
            if (paths.size() == kMaxPaths || relative.size() > kMaxPathBytes - path_bytes) {
                throw Error("Animator hierarchy path domain exceeds limit");
            }
            path_bytes += relative.size();
            paths.push_back({descendant->first, host.hierarchy_path, relative});
        }
    }
    return paths;
}
AnimationNames collect_animation_names(const AssetFile& file, const NameReferences* references) {
    AnimationNames names;
    names.source_engine = file.file.engine_version;
    names.paths.emplace(0, "");
    for (const auto& asset : file.assets) {
        if (!asset.value) {
            continue;
        }
        if (asset.class_id == 1 && !asset.hierarchy_path.empty()) {
            const auto separator = asset.hierarchy_path.find('/');
            auto path =
                separator == std::string::npos ? "" : asset.hierarchy_path.substr(separator + 1);
            add_name(names.paths, unity_crc32(path), path);
        }
        if (asset.class_id == 91) {
            for (const auto& pair : array_values(field(*asset.value, "m_TOS"))) {
                const auto hash = std::uint32_t(field(pair, "first").bits);
                const auto& name = field(pair, "second").text;
                if (unity_crc32(name) == hash) {
                    add_name(names.properties, hash, name);
                }
            }
        }
        if (asset.class_id == 90) {
            if (const auto* table = asset.value->find("m_TOS")) {
                for (const auto& pair : array_values(*table)) {
                    const auto hash = std::uint32_t(field(pair, "first").bits);
                    const auto& name = field(pair, "second").text;
                    if (unity_crc32(name) == hash) {
                        add_name(names.paths, hash, name);
                    }
                }
            }
        }
        if (asset.class_id == 319) {
            for (const auto& element : array_values(field(*asset.value, "m_Elements"))) {
                const auto path = field(element, "m_Path").string();
                add_name(names.paths, unity_crc32(path), std::string(path));
            }
        }
        if (asset.class_id == 43) {
            for (const auto& channel :
                 array_values(field(field(*asset.value, "m_Shapes"), "channels"))) {
                const auto hash = std::uint32_t(field(channel, "nameHash").bits);
                const auto& name = field(channel, "name").text;
                if (unity_crc32(name) != hash) {
                    throw Error("mesh blend-shape name hash mismatch");
                }
                add_name(names.blend_shapes, hash, name);
            }
        }
    }
    for (const auto& path : animator_relative_paths(file)) {
        add_name(names.paths, unity_crc32(path.relative_path), std::string(path.relative_path));
    }
    for (const auto property : {"m_IsActive", "m_Enabled"}) {
        add_name(names.properties, unity_crc32(property), property);
    }
    std::map<std::int32_t, std::set<std::uint32_t>> wanted_properties;
    std::set<std::uint32_t> wanted_material_properties;
    for (const auto& asset : file.assets) {
        if (asset.class_id != 74 || !asset.value) {
            continue;
        }
        const auto& bindings =
            array_values(field(field(*asset.value, "m_ClipBindingConstant"), "genericBindings"));
        for (const auto& binding : bindings) {
            const auto hash = std::uint32_t(field(binding, "attribute").bits);
            const auto class_id = std::int32_t(field(binding, "typeID").bits);
            const auto custom = field(binding, "customType").integer();
            if ((custom == 0 || custom == 24) && class_id != 4 &&
                !names.properties.contains(hash)) {
                wanted_properties[class_id].insert(hash);
            }
            if (field(binding, "customType").integer() == 22) {
                wanted_material_properties.insert(hash);
            }
        }
    }
    std::size_t wanted_count = wanted_material_properties.size();
    if (wanted_count > 65536) {
        throw Error("animation property domain exceeds limit");
    }
    for (const auto& [class_id, properties] : wanted_properties) {
        (void)class_id;
        wanted_count += properties.size();
        if (wanted_count > 65536) {
            throw Error("animation property domain exceeds limit");
        }
    }
    if (!wanted_properties.empty()) {
        for (const auto& asset : file.assets) {
            const auto wanted = wanted_properties.find(asset.class_id);
            if (wanted != wanted_properties.end() && asset.value) {
                collect_field_names(*asset.value, "", wanted->second, names.properties);
            }
        }
    }
    if (const auto collider = wanted_properties.find(65); collider != wanted_properties.end()) {
        // Runtime clips can retain BoxCollider bindings after the component is stripped.
        for (const auto property : {"m_IsTrigger", "m_Center.x", "m_Center.y", "m_Center.z",
                                    "m_Size.x", "m_Size.y", "m_Size.z"}) {
            const auto hash = unity_crc32(property);
            if (collider->second.contains(hash)) {
                add_name(names.properties, hash, property);
            }
        }
    }
    if (!wanted_material_properties.empty()) {
        for (const auto& asset : file.assets) {
            if (!asset.value) {
                continue;
            }
            if (asset.class_id == 21) {
                const auto& saved = field(*asset.value, "m_SavedProperties");
                for (const auto table : {"m_Floats", "m_Ints", "m_Colors", "m_TexEnvs"}) {
                    const auto* entries = saved.find(table);
                    if (!entries) {
                        continue;
                    }
                    for (const auto& pair : array_values(*entries)) {
                        const auto property = field(pair, "first").string();
                        add_material_property(names, property, wanted_material_properties);
                        if (table == std::string_view("m_TexEnvs")) {
                            add_material_property(names, std::string(property) + "_ST",
                                                  wanted_material_properties);
                        }
                    }
                }
            } else if (asset.class_id == 48) {
                const auto& parsed = field(*asset.value, "m_ParsedForm");
                const auto& properties = field(field(parsed, "m_PropInfo"), "m_Props");
                for (const auto& property : array_values(properties)) {
                    const auto name = field(property, "m_Name").string();
                    add_material_property(names, name, wanted_material_properties);
                    if (field(property, "m_Type").integer() == 4) {
                        add_material_property(names, std::string(name) + "_ST",
                                              wanted_material_properties);
                    }
                }
                for (const auto& subshader : array_values(field(parsed, "m_SubShaders"))) {
                    for (const auto& pass : array_values(field(subshader, "m_Passes"))) {
                        for (const auto& pair : array_values(field(pass, "m_NameIndices"))) {
                            add_material_property(names, field(pair, "first").string(),
                                                  wanted_material_properties);
                        }
                    }
                }
            }
        }
    }
    if (references && !wanted_material_properties.empty()) {
        auto unresolved = wanted_material_properties;
        for (const auto& [hash, name] : names.material_properties) {
            (void)name;
            unresolved.erase(hash);
        }
        for (const auto& [identifier, origins] : references->shader_identifiers) {
            (void)origins;
            add_material_property(names, identifier, unresolved);
        }
        for (const auto& [identifier, origins] : references->texture_transforms) {
            (void)origins;
            add_material_property(names, identifier, unresolved);
        }
        for (const auto hash : unresolved) {
            if (const auto found = names.material_properties.find(hash);
                found != names.material_properties.end()) {
                names.referenced_material_properties.emplace(hash, found->second);
            }
        }
    }
    return names;
}
static std::string muscle_name(std::uint32_t index) {
    constexpr std::string_view roots[] = {
        "MotionT.x", "MotionT.y", "MotionT.z", "MotionQ.x", "MotionQ.y", "MotionQ.z", "MotionQ.w",
        "RootT.x",   "RootT.y",   "RootT.z",   "RootQ.x",   "RootQ.y",   "RootQ.z",   "RootQ.w"};
    if (index < std::size(roots)) {
        return std::string(roots[index]);
    }
    if (index < 42) {
        constexpr std::string_view goals[] = {"LeftFoot", "RightFoot", "LeftHand", "RightHand"};
        constexpr std::string_view components[] = {"T.x", "T.y", "T.z", "Q.x", "Q.y", "Q.z", "Q.w"};
        return std::string(goals[(index - 14) / 7]) + std::string(components[(index - 14) % 7]);
    }
    if (index < 97) {
        return std::string(kHumanMuscles[index - 42]);
    }
    if (index < 137) {
        constexpr std::string_view fingers[] = {"Thumb", "Index", "Middle", "Ring", "Little"};
        constexpr std::string_view components[] = {"1 Stretched", "Spread", "2 Stretched",
                                                   "3 Stretched"};
        const auto side = index < 117 ? "LeftHand." : "RightHand.";
        const auto finger = (index - 97) % 20;
        return std::string(side) + std::string(fingers[finger / 4]) + '.' +
               std::string(components[finger % 4]);
    }
    if (index < 200) {
        constexpr std::string_view bones[] = {
            "Spine",         "Chest",        "UpperChest",    "Neck",          "Head",
            "LeftUpperLeg",  "LeftLowerLeg", "LeftFoot",      "LeftToes",      "RightUpperLeg",
            "RightLowerLeg", "RightFoot",    "RightToes",     "LeftShoulder",  "LeftUpperArm",
            "LeftLowerArm",  "LeftHand",     "RightShoulder", "RightUpperArm", "RightLowerArm",
            "RightHand"};
        constexpr std::string_view axes = "xyz";
        const auto offset = index - 137;
        return std::string(bones[offset / 3]) + "TDOF." + axes[offset % 3];
    }
    throw Error("unsupported humanoid translation-DOF index " + std::to_string(index));
}
static std::string lookup(const std::map<std::uint32_t, std::string>& names, std::uint32_t hash,
                          std::string_view kind) {
    const auto found = names.find(hash);
    if (found == names.end()) {
        throw Error("unresolved " + std::string(kind) + " hash " + std::to_string(hash));
    }
    return found->second;
}
static std::string lookup_or_alias(const std::map<std::uint32_t, std::string>& names,
                                   std::uint32_t hash, AnimationAliasKind kind,
                                   std::vector<AnimationAlias>& aliases) {
    const auto found = names.find(hash);
    if (found != names.end()) {
        return found->second;
    }
    auto alias = unity_crc32_alias(hash);
    aliases.push_back({kind, hash, alias});
    return alias;
}

static void record_alias(AnimationRecovery& recovery, AnimationAlias alias) {
    const auto found = std::find_if(
        recovery.aliases.begin(), recovery.aliases.end(), [&](const AnimationAlias& previous) {
            return previous.kind == alias.kind && previous.source_hash == alias.source_hash;
        });
    if (found != recovery.aliases.end()) {
        return;
    }
    const auto kind =
        alias.kind == AnimationAliasKind::transform_path ? "Transform path" : "blend-shape";
    recovery.issues.push_back("unresolved " + std::string(kind) + " hash " +
                              std::to_string(alias.source_hash) +
                              "; generated hash-preserving alias " + alias.generated_name +
                              " (original name unavailable)");
    recovery.aliases.push_back(std::move(alias));
}
struct PolynomialKey {
    float time;
    std::array<float, 4> coefficients;
};
static bool matches_native_segment(const PolynomialKey& left, const PolynomialKey& right,
                                   float incoming_slope) {
    // Unity's CalculateCacheData uses rounded float intermediates in this order.
    // Keep the operations separate so compiler contraction cannot change the acceptance test.
    volatile float duration = std::max(right.time - left.time, 0.0001f);
    volatile float inverse = 1.0f / duration;
    volatile float inverse_squared = inverse * inverse;
    volatile float delta = right.coefficients[3] - left.coefficients[3];
    volatile float outgoing = left.coefficients[2] * duration;
    volatile float incoming = incoming_slope * duration;
    volatile float cubic = outgoing + incoming;
    cubic = cubic - delta;
    cubic = cubic - delta;
    volatile float quadratic = delta + delta;
    quadratic = quadratic + delta;
    quadratic = quadratic - outgoing;
    quadratic = quadratic - outgoing;
    quadratic = quadratic - incoming;
    volatile float a = inverse_squared * cubic;
    a = inverse * a;
    volatile float b = inverse_squared * quadratic;
    const auto target_a = std::bit_cast<std::uint32_t>(left.coefficients[0]);
    return std::bit_cast<std::uint32_t>(float(a)) == target_a &&
           std::bit_cast<std::uint32_t>(float(b)) ==
               std::bit_cast<std::uint32_t>(left.coefficients[1]);
}
static float recover_incoming_slope(const PolynomialKey& left, const PolynomialKey& right) {
    const auto dt = right.time - left.time;
    const auto derivative =
        left.coefficients[2] + dt * (2 * left.coefficients[1] + dt * 3 * left.coefficients[0]);
    volatile float duration = std::max(dt, 0.0001f);
    volatile float inverse = 1.0f / duration;
    volatile float inverse_squared = inverse * inverse;
    volatile float inverse_cubed = inverse * inverse_squared;
    volatile float delta = right.coefficients[3] - left.coefficients[3];
    volatile float outgoing = left.coefficients[2] * duration;
    const std::array candidates{
        right.coefficients[2], 0.0f, derivative,
        float((double(left.coefficients[0]) / inverse_cubed + 2.0 * delta - outgoing) / duration),
        float((3.0 * delta - 2.0 * outgoing - double(left.coefficients[1]) / inverse_squared) /
              duration)};
    for (const auto candidate : candidates) {
        if (std::isfinite(candidate) && matches_native_segment(left, right, candidate)) {
            return candidate;
        }
    }
    // Algebraic inversion rounds once more than the original tangent. Check its immediate
    // neighbours, retaining a candidate only when both stored coefficients are reproduced.
    for (const auto candidate : candidates) {
        if (!std::isfinite(candidate)) {
            continue;
        }
        for (const auto direction :
             {-std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()}) {
            const auto neighbour = std::nextafter(candidate, direction);
            if (std::isfinite(neighbour) && matches_native_segment(left, right, neighbour)) {
                return neighbour;
            }
        }
    }
    return derivative;
}
struct DecodedChannels {
    std::vector<AnimationChannel> curves;
    std::vector<std::optional<float>> initial_values;
};
static float discrete_value(std::uint32_t bits) {
    // Unity evaluates discrete float slots as integer bits. A numeric cast changes the value.
    const auto value = std::bit_cast<float>(bits);
    (void)unity_float(bits, 4);
    return value;
}
static DecodedChannels decode_channels(const Value& muscle,
                                       const std::set<std::size_t>& integer_channels) {
    const auto& clip = field(field(muscle, "m_Clip"), "data");
    const auto& streamed = field(clip, "m_StreamedClip");
    const auto& curve_count = field(streamed, "curveCount");
    auto stream_count = curve_count.integer();
    if (const auto* discrete = streamed.find("discreteCurveCount")) {
        if (curve_count.width != 2 || discrete->width != 2 || discrete->integer() < 0 ||
            discrete->integer() > 65535 || stream_count < 0 || stream_count > 65535) {
            throw Error("invalid split streamed channel counts");
        }
        stream_count += discrete->integer();
    }
    const auto& dense = field(clip, "m_DenseClip");
    const auto dense_count = field(dense, "m_CurveCount").integer();
    const auto& constants = array_values(field(field(clip, "m_ConstantClip"), "data"));
    if (stream_count < 0 || dense_count < 0 || stream_count > 65536 || dense_count > 65536 ||
        constants.size() > 65536) {
        throw Error("animation channel count exceeds limit");
    }
    std::vector<AnimationChannel> channels(std::size_t(stream_count + dense_count) +
                                           constants.size());
    std::vector<std::optional<float>> initial_values(channels.size());
    std::vector<std::vector<PolynomialKey>> polynomials{std::size_t(stream_count)};
    const auto& words = array_values(field(streamed, "data"));
    std::size_t cursor = 0;
    bool terminated = words.empty() && stream_count == 0;
    float previous_time = -std::numeric_limits<float>::infinity();
    while (cursor < words.size()) {
        if (words.size() - cursor < 2) {
            throw Error("truncated streamed frame");
        }
        const auto time = std::bit_cast<float>(std::uint32_t(words[cursor++].bits));
        const auto count = words[cursor++].bits;
        if (time <= previous_time || std::isnan(time) || count > (words.size() - cursor) / 5) {
            throw Error("invalid streamed frame extent or time order");
        }
        previous_time = time;
        if (std::isinf(time)) {
            if (time < 0 || count != 0 || cursor != words.size()) {
                throw Error("invalid stream terminator");
            }
            terminated = true;
            break;
        }
        std::set<std::size_t> seen;
        for (std::size_t i = 0; i < count; ++i) {
            const auto channel = std::size_t(words[cursor++].bits);
            if (channel >= std::size_t(stream_count) || !seen.insert(channel).second) {
                throw Error("invalid or duplicate streamed curve index");
            }
            PolynomialKey key{time, {}};
            for (std::size_t coefficient_index = 0; coefficient_index < 4; ++coefficient_index) {
                auto& coefficient = key.coefficients[coefficient_index];
                const auto bits = std::uint32_t(words[cursor++].bits);
                coefficient = integer_channels.contains(channel) && coefficient_index == 3
                                  ? discrete_value(bits)
                                  : std::bit_cast<float>(bits);
                if (coefficient_index == 3) {
                    (void)unity_float(bits, 4);
                } else if (!std::isfinite(coefficient)) {
                    throw Error("nonfinite streamed coefficient");
                }
                if (integer_channels.contains(channel) && coefficient_index < 3 &&
                    coefficient != 0) {
                    throw Error("integer streamed key has nonzero polynomial coefficients");
                }
            }
            if (!std::isfinite(key.coefficients[3]) &&
                (key.coefficients[0] != 0 || key.coefficients[1] != 0 ||
                 key.coefficients[2] != 0)) {
                throw Error("nonfinite streamed value requires a constant segment");
            }
            if (time == -std::numeric_limits<float>::max()) {
                initial_values[channel] = key.coefficients[3];
            } else {
                polynomials[channel].push_back(key);
            }
        }
    }
    if (!terminated) {
        throw Error("streamed clip has no terminal frame");
    }
    for (std::size_t channel = 0; channel < polynomials.size(); ++channel) {
        const auto& source = polynomials[channel];
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto& key = source[i];
            AnimationKey recovered{key.time, key.coefficients[3], key.coefficients[2],
                                   key.coefficients[2]};
            if (i != 0 && !integer_channels.contains(channel)) {
                const auto& prior = source[i - 1];
                if (!std::isfinite(prior.coefficients[3]) || !std::isfinite(key.coefficients[3])) {
                    if (prior.coefficients[0] != 0 || prior.coefficients[1] != 0 ||
                        prior.coefficients[2] != 0) {
                        throw Error("nonfinite animation boundary has a nonconstant segment");
                    }
                    channels[channel].back().out_slope = std::numeric_limits<float>::infinity();
                    recovered.in_slope = std::numeric_limits<float>::infinity();
                } else {
                    recovered.in_slope = recover_incoming_slope(prior, key);
                }
                if (prior.coefficients[0] == 0 && prior.coefficients[1] == 0 &&
                    prior.coefficients[2] == 0 && prior.coefficients[3] != key.coefficients[3]) {
                    channels[channel].back().out_slope = std::numeric_limits<float>::infinity();
                    recovered.in_slope = std::numeric_limits<float>::infinity();
                }
            }
            channels[channel].push_back(recovered);
        }
    }
    const auto frames = field(dense, "m_FrameCount").integer();
    const auto rate = number(field(dense, "m_SampleRate"));
    const auto begin = number(field(dense, "m_BeginTime"));
    const auto& samples = array_values(field(dense, "m_SampleArray"));
    if (frames < 0 ||
        (dense_count != 0 &&
         (frames == 0 || std::uint64_t(frames) > samples.size() / std::uint64_t(dense_count))) ||
        std::uint64_t(frames) * std::uint64_t(dense_count) != samples.size() ||
        !std::isfinite(begin) || (dense_count != 0 && (!(rate > 0) || !std::isfinite(rate)))) {
        throw Error("invalid dense clip dimensions");
    }
    for (std::size_t channel = 0; channel < std::size_t(dense_count); ++channel) {
        auto& keys = channels[std::size_t(stream_count) + channel];
        for (std::size_t frame = 0; frame < std::size_t(frames); ++frame) {
            const auto& sample = samples[frame * std::size_t(dense_count) + channel];
            const bool integer = integer_channels.contains(std::size_t(stream_count) + channel);
            const auto value =
                integer ? discrete_value(std::uint32_t(sample.bits)) : number(sample);
            if (!std::isfinite(value)) {
                throw Error("nonfinite dense sample");
            }
            const auto in_slope = frame == 0 || integer ? 0 : (value - keys.back().value) * rate;
            const auto out_slope =
                frame + 1 == std::size_t(frames) || integer
                    ? 0
                    : (number(samples[(frame + 1) * std::size_t(dense_count) + channel]) - value) *
                          rate;
            keys.push_back({begin + float(frame) / rate, value, in_slope, out_slope});
        }
    }
    const auto start = number(field(muscle, "m_StartTime"));
    const auto stop = number(field(muscle, "m_StopTime"));
    if (!std::isfinite(start) || !std::isfinite(stop) || stop < start) {
        throw Error("invalid animation start/stop times");
    }
    for (std::size_t i = 0; i < constants.size(); ++i) {
        auto& keys = channels[std::size_t(stream_count + dense_count) + i];
        const auto value = integer_channels.contains(std::size_t(stream_count + dense_count) + i)
                               ? discrete_value(std::uint32_t(constants[i].bits))
                               : number(constants[i]);
        (void)unity_float(value);
        keys.push_back({start, value, 0, 0});
        if (stop > start) {
            keys.push_back({stop, value, 0, 0});
        }
    }
    return {std::move(channels), std::move(initial_values)};
}
static std::pair<std::size_t, AnimationStorage> binding_layout(const Value& binding) {
    if (field(binding, "typeID").integer() != 4) {
        return {1, AnimationStorage::floating};
    }
    switch (field(binding, "attribute").integer()) {
    case 1:
        return {3, AnimationStorage::position};
    case 2:
        return {4, AnimationStorage::rotation};
    case 3:
        return {3, AnimationStorage::scale};
    case 4:
        return {3, AnimationStorage::euler};
    default:
        throw Error("unsupported transform animation attribute");
    }
}
AnimationRecovery recover_animation(const Asset& clip, const AnimationNames& names) {
    if (!clip.value || clip.class_id != 74) {
        throw Error("animation recovery requires decoded AnimationClip");
    }
    AnimationRecovery result;
    const auto& muscle = field(*clip.value, "m_MuscleClip");
    const auto& bindings =
        array_values(field(field(*clip.value, "m_ClipBindingConstant"), "genericBindings"));
    std::set<std::size_t> integer_channels;
    std::size_t binding_channels = 0;
    for (const auto& binding : bindings) {
        const auto [width, storage] = binding_layout(binding);
        const auto* integer = binding.find("isIntCurve");
        if (integer && integer->integer() != 0) {
            if (storage != AnimationStorage::floating ||
                field(binding, "isPPtrCurve").integer() != 0) {
                throw Error("integer binding has an incompatible curve type");
            }
            integer_channels.insert(binding_channels);
        }
        if (binding_channels > 196608 - width) {
            throw Error("animation binding channel count exceeds limit");
        }
        binding_channels += width;
    }
    const auto decoded = decode_channels(muscle, integer_channels);
    const auto& channels = decoded.curves;
    std::size_t channel_index = 0;
    for (const auto& binding : bindings) {
        const auto* integer_curve = binding.find("isIntCurve");
        if (!integer_curve && names.source_engine != "2019.4.31f1") {
            throw Error("missing animation field: isIntCurve");
        }
        const bool pointer_curve = field(binding, "isPPtrCurve").integer() != 0;
        if (const auto* managed_curve = binding.find("isSerializeReferenceCurve");
            managed_curve && managed_curve->integer() != 0) {
            throw Error("managed reference animation channels are not yet supported");
        }
        const auto script = as_pptr(field(binding, "script"));
        const auto class_id = std::int32_t(field(binding, "typeID").bits);
        if (!script || (script->path_id != 0 && class_id != 114)) {
            throw Error("invalid script animation binding type");
        }
        const auto custom = field(binding, "customType").integer();
        const auto attribute = std::uint32_t(field(binding, "attribute").bits);
        const auto [width, storage] = binding_layout(binding);
        if (class_id == 4 && pointer_curve) {
            throw Error("transform binding cannot be an object reference curve");
        }
        if (width > channels.size() - std::min(channel_index, channels.size())) {
            throw Error("binding channels exceed clip");
        }
        try {
            AnimationCurve curve;
            std::vector<AnimationAlias> aliases;
            curve.path = lookup_or_alias(names.paths, std::uint32_t(field(binding, "path").bits),
                                         AnimationAliasKind::transform_path, aliases);
            curve.class_id = class_id;
            curve.storage = storage;
            curve.script = *script;
            curve.integer = integer_curve && integer_curve->integer() != 0;
            if (class_id == 95 && custom == 8) {
                curve.attribute = muscle_name(attribute);
            } else if (class_id == 137 && custom == 20) {
                curve.attribute =
                    "blendShape." + lookup_or_alias(names.blend_shapes, attribute,
                                                    AnimationAliasKind::blend_shape, aliases);
            } else if ((class_id == 1773428102 && custom == 35) ||
                       (class_id == 1818360608 && custom == 31) ||
                       (class_id == 1818360609 && custom == 32)) {
                const bool parent = custom == 35;
                if (attribute == (parent ? 0xfffffff0U : 0xfffffff3U)) {
                    curve.attribute = "m_Weight";
                } else if (attribute == (parent ? 0xfffffff7U : 0xfffffffaU)) {
                    curve.attribute = "m_Active";
                } else if ((attribute & 15) == (parent ? 15U : 12U) && attribute < 0xfffffff0U) {
                    curve.attribute =
                        "m_Sources.Array.data[" + std::to_string(attribute >> 4) + "].weight";
                } else {
                    throw Error("unsupported constraint animation attribute");
                }
            } else if (custom == 21 && pointer_curve) {
                curve.attribute = "m_Materials.Array.data[" + std::to_string(attribute) + "]";
            } else if (custom == 22) {
                curve.attribute = lookup(names.material_properties, attribute, "material property");
            } else if (class_id != 4) {
                curve.attribute = lookup(names.properties, attribute, "property");
            }
            if (pointer_curve) {
                curve.storage = AnimationStorage::object_reference;
                const auto& mapping = array_values(
                    field(field(*clip.value, "m_ClipBindingConstant"), "pptrCurveMapping"));
                const auto add_key = [&](float time, float value) {
                    if (!std::isfinite(value) || value < 0 || std::trunc(value) != value ||
                        double(value) >= double(mapping.size())) {
                        throw Error("object animation mapping index is out of range");
                    }
                    const auto pointer = as_pptr(mapping[static_cast<std::size_t>(value)]);
                    if (!pointer) {
                        throw Error("object animation mapping is not a reference");
                    }
                    curve.object_keys.push_back({time, *pointer});
                };
                const auto& source = channels[channel_index];
                const auto start = number(field(muscle, "m_StartTime"));
                if (decoded.initial_values[channel_index] &&
                    (source.empty() || source.front().time > start)) {
                    add_key(start, *decoded.initial_values[channel_index]);
                }
                for (const auto& key : source) {
                    add_key(key.time, key.value);
                }
                if (curve.object_keys.empty()) {
                    throw Error("object animation curve has no key");
                }
            } else {
                for (std::size_t i = 0; i < width; ++i) {
                    auto channel = channels[channel_index + i];
                    const auto start = number(field(muscle, "m_StartTime"));
                    if (curve.integer && decoded.initial_values[channel_index + i] &&
                        (channel.empty() || channel.front().time > start)) {
                        channel.insert(channel.begin(),
                                       {start, *decoded.initial_values[channel_index + i], 0, 0});
                    }
                    if (channel.empty()) {
                        throw Error("streamed channel has no finite key");
                    }
                    curve.channels.push_back(std::move(channel));
                }
            }
            result.curves.push_back(std::move(curve));
            for (auto& alias : aliases) {
                record_alias(result, std::move(alias));
            }
        } catch (const Error& error) {
            result.issues.emplace_back(error.what());
        }
        channel_index += width;
    }
    if (channel_index != channels.size()) {
        throw Error("clip channels not exhausted by bindings");
    }
    return result;
}
static void float_yaml(std::ostream& output, float value) {
    output << unity_float(value);
}
static void component_yaml(std::ostream& output, const AnimationCurve& curve, std::size_t key,
                           float AnimationKey::* member) {
    if (curve.channels.size() == 1) {
        float_yaml(output, curve.channels[0][key].*member);
        return;
    }
    constexpr std::string_view axes[] = {"x", "y", "z", "w"};
    output << '{';
    for (std::size_t i = 0; i < curve.channels.size(); ++i) {
        if (i != 0) {
            output << ", ";
        }
        output << axes[i] << ": ";
        float_yaml(output, curve.channels[i][key].*member);
    }
    output << '}';
}
void write_animation_curves(std::ostream& output, const AnimationRecovery& recovery,
                            AnimationStorage storage, const AnimationReference& reference) {
    bool found = false;
    for (const auto& curve : recovery.curves) {
        if (curve.storage != storage) {
            continue;
        }
        if (storage == AnimationStorage::object_reference) {
            if (!reference || curve.object_keys.empty()) {
                throw Error("object animation curve requires keys and a reference writer");
            }
            if (!found) {
                output << '\n';
                found = true;
            }
            output << "  - curve:\n";
            for (const auto& key : curve.object_keys) {
                output << "    - time: " << unity_float(key.time)
                       << "\n      value: " << reference(key.value) << '\n';
            }
            output << "    attribute: " << json_string(curve.attribute)
                   << "\n    path: " << json_string(curve.path)
                   << "\n    classID: " << curve.class_id
                   << "\n    script: " << reference(curve.script) << '\n';
            continue;
        }
        for (std::size_t channel = 1; channel < curve.channels.size(); ++channel) {
            if (curve.channels[channel].size() != curve.channels[0].size()) {
                throw Error("transform channels have different key counts");
            }
            for (std::size_t key = 0; key < curve.channels[0].size(); ++key) {
                if (curve.channels[channel][key].time != curve.channels[0][key].time) {
                    throw Error("transform channels have different key times");
                }
            }
        }
        if (!found) {
            output << '\n';
            found = true;
        }
        output << "  - curve:\n      serializedVersion: 2\n      m_Curve:\n";
        for (std::size_t key = 0; key < curve.channels[0].size(); ++key) {
            output << "      - serializedVersion: 3\n        time: ";
            float_yaml(output, curve.channels[0][key].time);
            for (const auto& [name, member] :
                 std::initializer_list<std::pair<std::string_view, float AnimationKey::*>>{
                     {"value", &AnimationKey::value},
                     {"inSlope", &AnimationKey::in_slope},
                     {"outSlope", &AnimationKey::out_slope}}) {
                output << "\n        " << name << ": ";
                component_yaml(output, curve, key, member);
            }
            output << "\n        tangentMode: 0\n        weightedMode: 0\n        inWeight: ";
            if (curve.channels.size() == 1) {
                output << '0';
            } else {
                output << "{x: 0, y: 0, z: 0" << (curve.channels.size() == 4 ? ", w: 0}" : "}");
            }
            output << "\n        outWeight: ";
            if (curve.channels.size() == 1) {
                output << '0';
            } else {
                output << "{x: 0, y: 0, z: 0" << (curve.channels.size() == 4 ? ", w: 0}" : "}");
            }
            output << '\n';
        }
        output << "      m_PreInfinity: 2\n      m_PostInfinity: 2\n      m_RotationOrder: 4\n    "
                  "path: "
               << json_string(curve.path) << '\n';
        if (storage == AnimationStorage::floating) {
            output << "    attribute: " << json_string(curve.attribute)
                   << "\n    classID: " << curve.class_id << "\n    script: ";
            if (curve.script.path_id != 0) {
                if (!reference) {
                    throw Error("script animation curve requires a reference writer");
                }
                output << reference(curve.script);
            } else {
                output << "{fileID: 0}";
            }
            output << "\n    flags: " << (curve.integer ? 1 : 0) << '\n';
        }
    }
    if (!found) {
        output << " []\n";
    }
}
} // namespace vrca
