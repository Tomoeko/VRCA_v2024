// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/animation_compare.hpp"
#include <algorithm>
#include <map>
#include <ostream>
#include <tuple>

namespace vrca {
namespace {
using AssetIndex = std::map<std::int64_t, const Asset*>;

AssetIndex index_assets(const AssetFile& file) {
    AssetIndex result;
    for (const auto& asset : file.assets) {
        if (asset.object.path_id == 0 || !result.emplace(asset.object.path_id, &asset).second) {
            throw Error("animation comparison has a zero or duplicate object identity");
        }
    }
    return result;
}

class Comparison {
  public:
    Comparison(const AssetIndex& source, const AssetIndex& rebuilt, const AssetFile& source_file,
               const AssetFile& rebuilt_file, const ProjectIdentities& identities)
        : source_(source), rebuilt_(rebuilt), source_file_(source_file),
          rebuilt_file_(rebuilt_file), identities_(identities) {}

    std::vector<std::string> run(const Asset& source, const Asset& rebuilt) {
        if (!source.value || !rebuilt.value) {
            throw Error("animation comparison requires decoded clips");
        }
        compare(*source.value, *rebuilt.value, "AnimationClip", 0);
        return std::move(differences_);
    }

  private:
    const AssetIndex& source_;
    const AssetIndex& rebuilt_;
    const AssetFile& source_file_;
    const AssetFile& rebuilt_file_;
    const ProjectIdentities& identities_;
    std::vector<std::string> differences_;
    std::size_t visited_ = 0;

    void difference(const std::string& path, std::string_view reason) {
        if (differences_.size() == 4096) {
            throw Error("animation comparison difference limit exceeded");
        }
        differences_.push_back(path + ": " + std::string(reason));
    }

    // External references retain their declared file identity and PathID. They
    // are not resolved by guessing a matching basename in another bundle member.
    using Reference = std::tuple<bool, std::int64_t, std::int32_t, std::string, std::string>;
    std::optional<Reference> reference(PPtr pointer, bool rebuilt) const {
        if (pointer.file_id < 0 || (pointer.path_id == 0 && pointer.file_id != 0)) {
            throw Error("animation clip has an invalid object reference");
        }
        if (pointer.path_id == 0) {
            return Reference{};
        }
        if (pointer.file_id != 0) {
            const auto& externals = (rebuilt ? rebuilt_file_ : source_file_).file.externals;
            const auto index = std::size_t(pointer.file_id - 1);
            if (index >= externals.size()) {
                throw Error("animation clip external reference exceeds the file table");
            }
            const auto& external = externals[index];
            if ((external.guid.empty() ||
                 external.guid.find_first_not_of('0') == std::string::npos) &&
                external.path.empty()) {
                throw Error("animation clip external reference has no file identity");
            }
            return Reference{true, pointer.path_id, external.type, external.guid, external.path};
        }
        const auto& assets = rebuilt ? rebuilt_ : source_;
        const auto found = assets.find(pointer.path_id);
        if (found == assets.end()) {
            throw Error("animation clip has a dangling local reference");
        }
        const auto& asset = *found->second;
        const auto identity =
            rebuilt ? project_asset_identity(asset, identities_) : std::optional(pointer.path_id);
        if (!identity) {
            return std::nullopt;
        }
        if (!source_.contains(*identity) || source_.at(*identity)->class_id != asset.class_id) {
            throw Error("animation reference has no valid declared source identity");
        }
        return Reference{false, *identity, asset.class_id, {}, {}};
    }

    void compare(const Value& a, const Value& b, const std::string& path, unsigned depth) {
        if (depth > 128 || ++visited_ > 4'000'000) {
            throw Error("animation comparison traversal limit exceeded");
        }
        if (!a.node || !b.node) {
            throw Error("animation comparison needs decoded field names");
        }
        // Type trees use both "UInt32" and "unsigned int" for the same wire
        // scalar. Width, signedness and literal bits below define that type.
        const bool scalar = a.kind == ValueKind::integer || a.kind == ValueKind::floating;
        if (a.node->name != b.node->name || (!scalar && a.node->type != b.node->type) ||
            a.kind != b.kind) {
            difference(path, "field names, types or value kinds differ");
            return;
        }
        const auto pointer_a = as_pptr(a);
        const auto pointer_b = as_pptr(b);
        if (pointer_a || pointer_b) {
            if (!pointer_a || !pointer_b) {
                throw Error("animation comparison has a malformed object reference");
            }
            const auto source_reference = reference(*pointer_a, false);
            const auto rebuilt_reference = reference(*pointer_b, true);
            if (!source_reference || !rebuilt_reference) {
                difference(path, "reference has no declared source identity");
            } else if (source_reference != rebuilt_reference) {
                difference(path, "resolved object identities differ");
            }
            return;
        }
        switch (a.kind) {
        case ValueKind::integer:
        case ValueKind::floating:
            if (a.width != b.width || a.bits != b.bits ||
                a.unsigned_integer != b.unsigned_integer) {
                difference(path, "scalar types or bits differ");
            }
            break;
        case ValueKind::string:
            if (a.text != b.text) {
                difference(path, "strings differ");
            }
            break;
        case ValueKind::bytes:
            if (!std::equal(a.bytes.begin(), a.bytes.end(), b.bytes.begin(), b.bytes.end())) {
                difference(path, "byte arrays differ");
            }
            break;
        case ValueKind::structure: {
            const auto fields = [](const Value& parent) {
                std::map<std::string_view, const Value*> result;
                for (const auto& child : parent.children) {
                    if (!child.node || !result.emplace(child.node->name, &child).second) {
                        throw Error("animation structure has missing or duplicate field names");
                    }
                }
                return result;
            };
            const auto fields_a = fields(a);
            const auto fields_b = fields(b);
            if (fields_a.size() == fields_b.size() &&
                !std::equal(a.children.begin(), a.children.end(), b.children.begin(),
                            [](const Value& ca, const Value& cb) {
                                return ca.node->name == cb.node->name;
                            })) {
                difference(path, "structure field names or ordering differ");
            }
            for (const auto& [name, value] : fields_a) {
                const auto found = fields_b.find(name);
                const auto child_path = path + '/' + std::string(name);
                if (found == fields_b.end()) {
                    difference(child_path, "rebuilt field is missing");
                } else {
                    compare(*value, *found->second, child_path, depth + 1);
                }
            }
            for (const auto& [name, value] : fields_b) {
                (void)value;
                if (!fields_a.contains(name)) {
                    difference(path + '/' + std::string(name), "extra rebuilt field");
                }
            }
            break;
        }
        case ValueKind::array:
            if (a.children.size() != b.children.size()) {
                difference(path, "field or array counts differ (" +
                                     std::to_string(a.children.size()) + " versus " +
                                     std::to_string(b.children.size()) + ')');
            }
            for (std::size_t i = 0; i < std::min(a.children.size(), b.children.size()); ++i) {
                if (!a.children[i].node) {
                    throw Error("animation comparison child has no decoded field name");
                }
                compare(a.children[i], b.children[i], path + '/' + std::to_string(i), depth + 1);
            }
            break;
        }
    }
};
} // namespace

bool compare_animation_bundles(std::ostream& output, const Inventory& source,
                               const std::vector<Inventory>& rebuilt,
                               const ProjectIdentities& identities) {
    if (source.files.size() != 1 || source.failed_objects != 0 || rebuilt.empty()) {
        throw Error("animation comparison requires one complete source member and rebuilt bundles");
    }
    if (identities.source_hash != source.source_hash) {
        throw Error("project identities belong to another source bundle");
    }
    const auto& source_file = source.files.front();
    const auto source_assets = index_assets(source_file);
    std::map<std::int64_t, std::vector<std::string>> reports;
    std::vector<std::tuple<std::string, std::string, std::int64_t>> extra_clips;
    for (const auto& inventory : rebuilt) {
        if (inventory.failed_objects != 0) {
            throw Error("rebuilt animation bundle has undecoded objects");
        }
        for (const auto& file : inventory.files) {
            const auto rebuilt_assets = index_assets(file);
            for (const auto& asset : file.assets) {
                if (asset.class_id != 74) {
                    continue;
                }
                const auto id = project_asset_identity(asset, identities);
                if (!id) {
                    extra_clips.emplace_back(inventory.source_hash, file.member_path,
                                             asset.object.path_id);
                    continue;
                }
                const auto found = source_assets.find(*id);
                if (found == source_assets.end() || found->second->class_id != 74) {
                    throw Error("rebuilt clip identity does not refer to a source AnimationClip");
                }
                if (reports.contains(*id)) {
                    throw Error("duplicate rebuilt animation source identity");
                }
                reports.emplace(
                    *id, Comparison(source_assets, rebuilt_assets, source_file, file, identities)
                             .run(*found->second, asset));
            }
        }
    }
    const auto clip_count = std::count_if(source_file.assets.begin(), source_file.assets.end(),
                                          [](const Asset& asset) { return asset.class_id == 74; });
    if (clip_count == 0) {
        throw Error("source bundle has no animation clips to compare");
    }
    bool equal = extra_clips.empty();
    output << "{\"schema\":\"vrca.animation-comparison\",\"version\":1,\"source_sha256\":"
           << json_string(source.source_hash)
           << ",\"identity_manifest_sha256\":" << json_string(identities.manifest_hash)
           << ",\"rebuilt_sha256\":[";
    for (std::size_t i = 0; i < rebuilt.size(); ++i) {
        if (i) {
            output << ',';
        }
        output << json_string(rebuilt[i].source_hash);
    }
    output << "],\"scope\":\"all serialized clip fields and resolved references; referenced asset "
              "contents and runtime playback excluded\",\"clips\":[";
    bool first = true;
    for (const auto& [id, asset] : source_assets) {
        if (asset->class_id != 74) {
            continue;
        }
        if (!first) {
            output << ',';
        }
        first = false;
        output << "{\"path_id\":" << id << ",\"name\":" << json_string(asset->name)
               << ",\"differences\":[";
        const auto found = reports.find(id);
        if (found == reports.end()) {
            equal = false;
            output << "\"rebuilt animation clip is missing\"";
        } else {
            equal = equal && found->second.empty();
            for (std::size_t i = 0; i < found->second.size(); ++i) {
                if (i) {
                    output << ',';
                }
                output << json_string(found->second[i]);
            }
        }
        output << "]}";
    }
    output << "],\"extra_rebuilt_clips\":[";
    std::sort(extra_clips.begin(), extra_clips.end());
    for (std::size_t i = 0; i < extra_clips.size(); ++i) {
        if (i) {
            output << ',';
        }
        const auto& [hash, member, id] = extra_clips[i];
        output << "{\"bundle_sha256\":" << json_string(hash)
               << ",\"member\":" << json_string(member) << ",\"path_id\":" << id << '}';
    }
    output << "],\"animation_fields_equal\":" << (equal ? "true" : "false") << "}\n";
    return equal;
}
} // namespace vrca
