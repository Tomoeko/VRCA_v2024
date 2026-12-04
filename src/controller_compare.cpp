// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/controller_compare.hpp"
#include <algorithm>
#include <charconv>
#include <map>
#include <ostream>
#include <sstream>

namespace vrca {
namespace {
struct Result {
    std::vector<std::string> differences;
    bool behaviour_assignments_equal = false;
};
const Value& field(const Value& value, std::string_view name) {
    const auto* result = value.find(name);
    if (!result) {
        throw Error("controller comparison field is missing: " + std::string(name));
    }
    return *result;
}
std::int64_t origin_id(const Asset& asset, const AssetFile& source,
                       const ProjectIdentities* identities) {
    if (identities) {
        const auto id = project_asset_identity(asset, *identities);
        if (id && std::any_of(source.assets.begin(), source.assets.end(), [&](const Asset& original) {
                return original.object.path_id == *id && original.class_id == asset.class_id;
            })) {
            return *id;
        }
        throw Error("rebuilt reference has no declared source identity in this project");
    }
    std::optional<std::int64_t> result;
    for (const auto& path : asset.container_paths) {
        const auto stem = std::filesystem::path(path).stem().string();
        const auto start = stem.find_last_of('_');
        if (start == std::string::npos) {
            continue;
        }
        std::int64_t id = 0;
        const auto* begin = stem.data() + start + 1;
        const auto [end, error] = std::from_chars(begin, stem.data() + stem.size(), id);
        if (error != std::errc() || end != stem.data() + stem.size()) {
            continue;
        }
        const auto found =
            std::find_if(source.assets.begin(), source.assets.end(), [&](const Asset& original) {
                return original.object.path_id == id && original.class_id == asset.class_id &&
                       original.name == asset.name;
            });
        if (found == source.assets.end() || (result && *result != id)) {
            throw Error("rebuilt asset container path has no unambiguous source identity");
        }
        result = id;
    }
    if (!result) {
        throw Error("rebuilt reference has no generated source PathID in its container paths");
    }
    return *result;
}
class Comparison {
  public:
    Comparison(const Asset& original, const AssetFile& source, const Asset& rebuilt,
               const AssetFile& rebuilt_file, const ProjectIdentities* identities)
        : original_(original), source_(source), rebuilt_(rebuilt), rebuilt_file_(rebuilt_file),
          identities_(identities) {}

    Result run() {
        if (!original_.value || !rebuilt_.value) {
            throw Error("controller comparison requires decoded objects");
        }
        for (const auto key : {"m_Controller", "m_StateMachineBehaviourVectorDescription",
                               "m_StateMachineBehaviours", "m_MultiThreadedStateMachine"}) {
            compare(field(*original_.value, key), field(*rebuilt_.value, key), key);
        }
        return {std::move(differences_), assignments(false) == assignments(true)};
    }

  private:
    const Asset& original_;
    const AssetFile& source_;
    const Asset& rebuilt_;
    const AssetFile& rebuilt_file_;
    const ProjectIdentities* identities_;
    std::vector<std::string> differences_;

    void difference(const std::string& path, std::string_view reason) {
        differences_.push_back(path + ": " + std::string(reason));
    }
    std::int64_t reference(PPtr pointer, bool rebuilt) const {
        if (pointer.file_id != 0) {
            throw Error("controller comparison needs all references in one bundle member");
        }
        if (pointer.path_id == 0 || !rebuilt) {
            return pointer.path_id;
        }
        const auto found = std::find_if(
            rebuilt_file_.assets.begin(), rebuilt_file_.assets.end(),
            [&](const Asset& asset) { return asset.object.path_id == pointer.path_id; });
        if (found == rebuilt_file_.assets.end()) {
            throw Error("rebuilt controller has a dangling reference");
        }
        return origin_id(*found, source_, identities_);
    }
    std::int64_t clip(const Value& index, bool rebuilt) const {
        if (std::uint32_t(index.bits) == 0xffffffff) {
            return 0;
        }
        const auto& controller = rebuilt ? rebuilt_ : original_;
        const auto* clips = field(*controller.value, "m_AnimationClips").array();
        if (!clips || index.bits >= clips->children.size()) {
            throw Error("controller clip index exceeds pointer table");
        }
        const auto pointer = as_pptr(clips->children[std::size_t(index.bits)]);
        if (!pointer) {
            throw Error("controller clip table entry is not a reference");
        }
        return reference(*pointer, rebuilt);
    }
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::int64_t>>
    assignments(bool rebuilt) const {
        const auto& asset = rebuilt ? rebuilt_ : original_;
        const auto& description = field(*asset.value, "m_StateMachineBehaviourVectorDescription");
        const auto* ranges = field(description, "m_StateMachineBehaviourRanges").array();
        const auto* indices = field(description, "m_StateMachineBehaviourIndices").array();
        const auto* pointers = field(*asset.value, "m_StateMachineBehaviours").array();
        if (!ranges || !indices || !pointers) {
            throw Error("invalid controller behaviour tables");
        }
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::int64_t>> result;
        for (const auto& range : ranges->children) {
            const auto& key = field(range, "first");
            const auto& span = field(range, "second");
            const auto start = field(span, "m_StartIndex").bits;
            const auto count = field(span, "m_Count").bits;
            if (start > indices->children.size() || count > indices->children.size() - start) {
                throw Error("behaviour range exceeds index table");
            }
            std::vector<std::int64_t> values;
            for (std::size_t i = std::size_t(start); i < start + count; ++i) {
                const auto index = indices->children[i].bits;
                if (index >= pointers->children.size()) {
                    throw Error("behaviour index exceeds pointer table");
                }
                const auto pointer = as_pptr(pointers->children[std::size_t(index)]);
                if (!pointer) {
                    throw Error("behaviour table entry is not a reference");
                }
                values.push_back(reference(*pointer, rebuilt));
            }
            const auto identity = std::pair(std::uint32_t(field(key, "m_StateID").bits),
                                            std::uint32_t(field(key, "m_LayerIndex").bits));
            if (!result.emplace(identity, std::move(values)).second) {
                throw Error("duplicate behaviour assignment range");
            }
        }
        return result;
    }
    void compare(const Value& a, const Value& b, const std::string& path) {
        if (a.kind != b.kind) {
            difference(path, "value kinds differ");
            return;
        }
        if (a.node->name == "m_ClipID") {
            if (clip(a, false) != clip(b, true)) {
                difference(path, "clip source identities differ");
            }
            return;
        }
        if (const auto pointer = as_pptr(a)) {
            const auto target = as_pptr(b);
            if (!target || reference(*pointer, false) != reference(*target, true)) {
                difference(path, "object source identities differ");
            }
            return;
        }
        switch (a.kind) {
        case ValueKind::integer:
        case ValueKind::floating:
            if (a.width != b.width || a.bits != b.bits) {
                std::ostringstream reason;
                reason << "scalar bits differ (0x" << std::hex << a.bits << " versus 0x" << b.bits
                       << ')';
                difference(path, reason.str());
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
        case ValueKind::structure:
        case ValueKind::array:
            if (a.children.size() != b.children.size()) {
                difference(path, "field or array counts differ (" +
                                     std::to_string(a.children.size()) + " versus " +
                                     std::to_string(b.children.size()) + ')');
                return;
            }
            for (std::size_t i = 0; i < a.children.size(); ++i) {
                const auto& child_a = a.children[i];
                const auto& child_b = b.children[i];
                const auto child_path =
                    path + '/' +
                    (a.kind == ValueKind::array ? std::to_string(i) : child_a.node->name);
                if (child_a.node->name != child_b.node->name) {
                    difference(child_path, "field names or ordering differ");
                } else {
                    compare(child_a, child_b, child_path);
                }
            }
            break;
        }
    }
};
} // namespace
bool compare_controller_bundles(std::ostream& output, const Inventory& source,
                                const std::vector<Inventory>& rebuilt,
                                const ProjectIdentities* identities) {
    if (source.files.size() != 1 || source.failed_objects != 0) {
        throw Error("controller comparison requires one complete source serialized member");
    }
    if (identities && identities->source_hash != source.source_hash) {
        throw Error("project identities belong to another source bundle");
    }
    const auto& original_file = source.files.front();
    std::map<std::int64_t, Result> reports;
    for (const auto& inventory : rebuilt) {
        if (inventory.failed_objects != 0) {
            throw Error("rebuilt bundle has undecoded objects");
        }
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.class_id != 91) {
                    continue;
                }
                const auto id = origin_id(asset, original_file, identities);
                const auto found = std::find_if(
                    original_file.assets.begin(), original_file.assets.end(),
                    [&](const Asset& original) { return original.object.path_id == id; });
                if (reports.contains(id)) {
                    throw Error("duplicate rebuilt controller source identity");
                }
                reports.emplace(id, Comparison(*found, original_file, asset, file, identities).run());
            }
        }
    }
    bool equal = true;
    bool first = true;
    output << "{\"schema\":\"vrca.controller-comparison\",\"version\":1,\"source_sha256\":"
           << json_string(source.source_hash) << ",\"rebuilt_sha256\":[";
    for (std::size_t i = 0; i < rebuilt.size(); ++i) {
        if (i) {
            output << ',';
        }
        output << json_string(rebuilt[i].source_hash);
    }
    output << "],\"scope\":\"runtime controller fields; referenced asset contents "
              "excluded\",\"controllers\":[";
    for (const auto& asset : original_file.assets) {
        if (asset.class_id != 91) {
            continue;
        }
        if (!first) {
            output << ',';
        }
        first = false;
        output << "{\"path_id\":" << asset.object.path_id << ",\"name\":" << json_string(asset.name)
               << ",\"differences\":[";
        const auto found = reports.find(asset.object.path_id);
        if (found == reports.end()) {
            output << "\"rebuilt controller is missing\"";
            equal = false;
        } else {
            for (std::size_t i = 0; i < found->second.differences.size(); ++i) {
                if (i) {
                    output << ',';
                }
                output << json_string(found->second.differences[i]);
            }
            equal = equal && found->second.differences.empty();
        }
        output << "],\"behaviour_assignments_equal\":"
               << (found != reports.end() && found->second.behaviour_assignments_equal ? "true"
                                                                                       : "false")
               << '}';
    }
    if (first) {
        throw Error("source bundle has no controllers to compare");
    }
    output << "],\"controller_fields_equal\":" << (equal ? "true" : "false") << "}\n";
    return equal;
}
} // namespace vrca
