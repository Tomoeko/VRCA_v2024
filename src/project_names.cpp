// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/project_names.hpp"
#include "vrca/animation.hpp"
#include <algorithm>
#include <set>
extern "C" {
#include "common/utf8.h"
}

namespace vrca {
namespace {
bool hexadecimal(std::string_view text) {
    return !text.empty() && text.find_first_not_of("0123456789abcdefABCDEF") == text.npos;
}
bool uuid(std::string_view text) {
    return text.size() == 36 && text[8] == '-' && text[13] == '-' && text[18] == '-' &&
           text[23] == '-' && hexadecimal(text.substr(0, 8)) && hexadecimal(text.substr(9, 4)) &&
           hexadecimal(text.substr(14, 4)) && hexadecimal(text.substr(19, 4)) &&
           hexadecimal(text.substr(24, 12));
}
std::string lower(std::string text) {
    for (auto& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = char(c - 'A' + 'a');
        }
    }
    return text;
}
std::string unique_name(std::string base, std::set<std::string>& used) {
    auto result = base;
    for (std::size_t index = 2; !used.insert(lower(result)).second; ++index) {
        result = base + " (" + std::to_string(index) + ')';
    }
    return result;
}
void add_path_mapping(ProjectNames& names, std::string source, std::string target) {
    const auto [path, added] = names.paths.emplace(source, target);
    if (!added && path->second != target) {
        throw Error("incompatible hierarchy name mappings across animation roots");
    }
    const auto [hash, new_hash] =
        names.path_hashes.emplace(unity_crc32(source), unity_crc32(target));
    if (!new_hash && hash->second != unity_crc32(target)) {
        throw Error("ambiguous source hierarchy CRC32 during name cleanup");
    }
}
Value* child(Value& value, std::string_view name) {
    for (auto& entry : value.children) {
        if (entry.node->name == name) {
            return &entry;
        }
    }
    return nullptr;
}
void rewrite_hashes(Value& value, const std::map<std::uint32_t, std::uint32_t>& hashes) {
    if (value.kind == ValueKind::integer && value.width == 4) {
        if (const auto found = hashes.find(std::uint32_t(value.bits)); found != hashes.end()) {
            value.bits = found->second;
        }
    } else {
        for (auto& entry : value.children) {
            rewrite_hashes(entry, hashes);
        }
    }
}
void rewrite_paths(Value& value, const ProjectNames& names, bool avatar) {
    const auto field = value.node->name;
    if (value.kind == ValueKind::string && (field == "path" || field == "m_Path")) {
        if (const auto found = names.paths.find(value.text); found != names.paths.end()) {
            value.text = found->second;
        }
    }
    if (value.kind == ValueKind::integer && field == "path") {
        rewrite_hashes(value, names.path_hashes);
    }
    if (avatar && (field == "m_ID" || field == "m_RootMotionBoneNameID")) {
        rewrite_hashes(value, names.path_hashes);
        return;
    }
    if (avatar && field == "m_SkeletonNameIDArray") {
        rewrite_hashes(value, names.bone_name_hashes);
        return;
    }
    if (avatar && value.kind == ValueKind::string && (field == "m_BoneName" || field == "m_Name")) {
        if (const auto found = names.bone_names.find(value.text); found != names.bone_names.end()) {
            value.text = found->second;
        }
    }
    for (auto& entry : value.children) {
        rewrite_paths(entry, names, avatar);
    }
}
} // namespace

std::string clean_object_name(std::string_view name) {
    if (name.starts_with("prefab-id-v1_avtr_") && name.size() > 55 && uuid(name.substr(18, 36)) &&
        name[54] == '_' && name.substr(55).find_first_not_of("0123456789") == name.npos) {
        return "Recovered Avatar";
    }
    for (;;) {
        std::size_t cut = name.size();
        for (const auto length : {std::size_t(36), std::size_t(32)}) {
            if (name.size() > length + 1) {
                const auto suffix = name.substr(name.size() - length);
                const auto separator = name[name.size() - length - 1];
                if ((separator == '$' || separator == '_' || separator == '-') &&
                    (length == 36 ? uuid(suffix) : hexadecimal(suffix))) {
                    cut = name.size() - length - 1;
                    // Exported signed IDs may have a separate underscore before the minus.
                    if (separator == '-' && cut && name[cut - 1] == '_') {
                        --cut;
                    }
                }
            }
        }
        const auto digit = name.find_last_not_of("0123456789");
        if (digit != name.npos && name.size() - digit - 1 >= 8 && digit > 0 &&
            (name[digit] == '_' || name[digit] == '-')) {
            cut = std::min(cut, digit);
            if (name[digit] == '-' && name[digit - 1] == '_') {
                cut = std::min(cut, digit - 1);
            }
        }
        if (cut == name.size() || cut == 0) {
            return std::string(name);
        }
        name = name.substr(0, cut);
    }
}
std::string project_file_stem(std::string_view name) {
    if (name.empty()) {
        return "unnamed";
    }
    const auto valid =
        common_utf8_validate(reinterpret_cast<const std::uint8_t*>(name.data()), name.size());
    if (valid.status != COMMON_UTF8_OK) {
        throw Error("invalid UTF-8 in an export name");
    }
    std::string result;
    std::size_t offset = 0;
    while (offset < name.size()) {
        std::uint32_t scalar = 0;
        std::size_t count = 0;
        const auto decoded =
            common_utf8_decode_one(reinterpret_cast<const std::uint8_t*>(name.data() + offset),
                                   name.size() - offset, &scalar, &count);
        if (decoded.status != COMMON_UTF8_OK) {
            throw Error("invalid UTF-8 in an export name");
        }
        if (result.size() + count > 80) {
            break;
        }
        if (scalar < 32 || scalar == 127 ||
            (scalar < 128 && std::string_view("<>:\"/\\|?*").find(char(scalar)) != name.npos)) {
            result += '_';
        } else {
            result.append(name.substr(offset, count));
        }
        offset += count;
    }
    while (!result.empty() && (result.back() == '.' || result.back() == ' ')) {
        result.pop_back();
    }
    if (result.empty() || result == "." || result == "..") {
        result = "unnamed";
    }
    const auto device = lower(result.substr(0, result.find('.')));
    if (device == "con" || device == "prn" || device == "aux" || device == "nul" ||
        (device.size() == 4 && (device.starts_with("com") || device.starts_with("lpt")) &&
         device[3] >= '1' && device[3] <= '9')) {
        result.insert(0, "_");
    }
    return result;
}
ProjectNames plan_project_names(const AssetFile& file, ProjectOptions options) {
    ProjectNames result;
    std::map<std::string, std::vector<const Asset*>> siblings;
    for (const auto& asset : file.assets) {
        result.objects.emplace(asset.object.path_id,
                               options.preserve_name_ids || asset.class_id == 48 ||
                                       asset.class_id == 115 || asset.class_id == 142
                                   ? asset.name
                                   : clean_object_name(asset.name));
        if (asset.class_id == 1 && !asset.hierarchy_path.empty()) {
            const auto parent = asset.hierarchy_path.rfind('/');
            const auto group = parent == asset.hierarchy_path.npos
                                   ? "root:" + std::to_string(asset.object.path_id)
                                   : asset.hierarchy_path.substr(0, parent);
            siblings[group].push_back(&asset);
        }
    }
    if (!options.preserve_name_ids) {
        for (auto& [parent, assets] : siblings) {
            (void)parent;
            std::sort(assets.begin(), assets.end(), [&](const Asset* a, const Asset* b) {
                const bool a_changed = result.objects.at(a->object.path_id) != a->name;
                const bool b_changed = result.objects.at(b->object.path_id) != b->name;
                return a_changed != b_changed ? !a_changed : a->object.path_id < b->object.path_id;
            });
            std::set<std::string> used;
            for (const auto* asset : assets) {
                auto& name = result.objects.at(asset->object.path_id);
                // Existing duplicate siblings retain their original semantics. Only a
                // cleanup-created ambiguity receives a short presentation suffix.
                if (name == asset->name) {
                    used.insert(lower(name));
                } else {
                    name = unique_name(name, used);
                }
            }
        }
    }
    std::map<std::string, std::string> complete_paths;
    std::vector<const Asset*> hierarchy;
    for (const auto& asset : file.assets) {
        if (asset.class_id == 1 && !asset.hierarchy_path.empty()) {
            hierarchy.push_back(&asset);
        }
    }
    std::sort(hierarchy.begin(), hierarchy.end(), [](const Asset* a, const Asset* b) {
        return a->hierarchy_path.size() < b->hierarchy_path.size();
    });
    for (const auto* asset : hierarchy) {
        const auto& source = asset->hierarchy_path;
        const auto separator = source.rfind('/');
        const auto name = result.objects.at(asset->object.path_id);
        std::string exported = name;
        if (separator != source.npos) {
            const auto parent = complete_paths.find(source.substr(0, separator));
            if (parent == complete_paths.end()) {
                throw Error("unresolved parent hierarchy path during name cleanup");
            }
            exported = parent->second + '/' + name;
        }
        const auto [entry, inserted] = complete_paths.emplace(source, exported);
        if (!inserted && entry->second != exported) {
            throw Error("ambiguous source hierarchy path during name cleanup");
        }
        const auto root = source.find('/');
        const auto exported_root = exported.find('/');
        const auto relative = root == source.npos ? "" : source.substr(root + 1);
        const auto target =
            exported_root == exported.npos ? "" : exported.substr(exported_root + 1);
        add_path_mapping(result, relative, target);
        const auto old_name_hash = unity_crc32(asset->name);
        const auto new_name_hash = unity_crc32(name);
        const auto [bone, new_bone] = result.bone_name_hashes.emplace(old_name_hash, new_name_hash);
        if (!new_bone && bone->second != new_name_hash) {
            throw Error("ambiguous bone name during name cleanup");
        }
        result.bone_names.emplace(asset->name, name);
    }
    for (const auto& path : animator_relative_paths(file)) {
        const auto& exported = complete_paths.at(std::string(path.source_path));
        const auto prefix = complete_paths.at(std::string(path.scope_path)) + '/';
        if (!exported.starts_with(prefix)) {
            throw Error("renamed Animator descendant is outside its animation root");
        }
        add_path_mapping(result, std::string(path.relative_path), exported.substr(prefix.size()));
    }
    // A renamed path must not collide with any unchanged or renamed path's CRC32.
    std::map<std::uint32_t, std::string> exported_hashes;
    for (const auto& [source, target] : result.paths) {
        (void)source;
        const auto [entry, inserted] = exported_hashes.emplace(unity_crc32(target), target);
        if (!inserted && entry->second != target) {
            throw Error("exported hierarchy paths have a CRC32 collision");
        }
    }
    return result;
}
Asset apply_project_names(const Asset& asset, const ProjectNames& names) {
    auto result = asset;
    result.name = names.objects.at(asset.object.path_id);
    if (!result.value) {
        return result;
    }
    if (auto* name = child(*result.value, "m_Name")) {
        name->text = result.name;
    }
    if (asset.class_id == 74 || asset.class_id == 319 || asset.class_id == 90) {
        rewrite_paths(*result.value, names, asset.class_id == 90);
    }
    if (asset.class_id == 90) {
        if (auto* tos = child(*result.value, "m_TOS")) {
            // Maps can carry an Array wrapper; visit only their first/second pairs.
            const auto visit = [&](auto&& self, Value& value) -> void {
                auto* hash = child(value, "first");
                auto* path = child(value, "second");
                if (hash && path && path->kind == ValueKind::string) {
                    if (const auto found = names.paths.find(path->text);
                        found != names.paths.end()) {
                        if (unity_crc32(path->text) != hash->bits) {
                            throw Error("invalid Avatar path hash during name cleanup");
                        }
                        path->text = found->second;
                        hash->bits = unity_crc32(path->text);
                    }
                } else {
                    for (auto& entry : value.children) {
                        self(self, entry);
                    }
                }
            };
            visit(visit, *tos);
        }
    }
    if (asset.class_id == 43) {
        for (const auto field : {"m_BoneNameHashes", "m_RootBoneNameHash"}) {
            if (auto* hashes = child(*result.value, field)) {
                rewrite_hashes(*hashes, names.path_hashes);
            }
        }
    }
    return result;
}
} // namespace vrca
