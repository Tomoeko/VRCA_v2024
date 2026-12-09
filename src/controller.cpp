// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/controller.hpp"
#include "vrca/animation.hpp"
#include "vrca/name_references.hpp"
#include "vrca/unity_yaml.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>

namespace vrca {
namespace {
const Value& field(const Value& value, std::string_view name) {
    const auto* result = value.find(name);
    if (!result) {
        throw Error("controller field is missing: " + std::string(name));
    }
    return *result;
}
const Value& payload(const Value& value) {
    const auto* result = value.find("data");
    return result ? *result : value;
}
const std::vector<Value>& array(const Value& value, std::string_view name) {
    const auto* result = field(value, name).array();
    if (!result || result->kind != ValueKind::array) {
        throw Error("controller field is not an array: " + std::string(name));
    }
    return result->children;
}
std::uint32_t number(const Value& value, std::string_view name) {
    const auto& result = field(value, name);
    if (result.kind != ValueKind::integer || result.width > 4) {
        throw Error("controller field is not a 32-bit integer: " + std::string(name));
    }
    return std::uint32_t(result.bits);
}
std::string scalar(const Value& value) {
    if (value.kind == ValueKind::floating && value.width == 4) {
        return unity_float(value.bits, value.width);
    }
    if (value.kind == ValueKind::integer) {
        return value.unsigned_integer ? std::to_string(value.bits)
                                      : std::to_string(value.integer());
    }
    throw Error("controller field is not a scalar");
}
std::string floating(float value) {
    Value result;
    result.kind = ValueKind::floating;
    result.width = 4;
    result.bits = std::bit_cast<std::uint32_t>(value);
    return scalar(result);
}
float real(const Value& value, std::string_view name) {
    const auto& result = field(value, name);
    if (result.kind != ValueKind::floating || result.width != 4) {
        throw Error("controller field is not a float: " + std::string(name));
    }
    return std::bit_cast<float>(std::uint32_t(result.bits));
}
std::string local(std::int64_t id) {
    return "{fileID: " + std::to_string(id) + '}';
}
void header(std::ostream& output, int class_id, std::int64_t id, std::string_view type,
            std::string_view name, int flags = 1) {
    output << "--- !u!" << class_id << " &" << id << '\n'
           << type << ":\n  m_ObjectHideFlags: " << flags
           << "\n  m_CorrespondingSourceObject: {fileID: 0}\n"
              "  m_PrefabInstance: {fileID: 0}\n  m_PrefabAsset: {fileID: 0}\n  m_Name: "
           << json_string(name) << '\n';
}
struct Machine {
    const Value* entry = nullptr;
    const Value* exit = nullptr;
    std::int64_t id = 0;
    std::string path;
    std::string name;
    std::size_t parent = 0;
    std::int64_t default_state = 0;
};
struct Layer {
    const Value* runtime = nullptr;
    const Value* machine = nullptr;
    std::vector<Machine> machines;
    std::vector<std::int64_t> state_ids;
    std::vector<std::size_t> state_parents;
    std::int64_t mask = 0;
    std::vector<std::pair<std::string, float>> transform_mask;
};

// Unity 2022.3.22f1 HumanPoseMaskFromBodyMask, 0x10100ebd0. Each body part
// expands into a disjoint bit set. Reject masks that cannot be expressed exactly.
constexpr std::array<std::array<std::uint32_t, 3>, 13> kBodyParts{{{0x1, 0, 0},
                                                                   {0x3fe, 0xc0000000, 0x1},
                                                                   {0x3ffc00, 0, 0x6},
                                                                   {0x3fc00000, 0, 0x78},
                                                                   {0xc0000000, 0x3f, 0x780},
                                                                   {0, 0x7fc0, 0x7800},
                                                                   {0, 0xff8000, 0x78000},
                                                                   {0, 0x10000000, 0},
                                                                   {0, 0x20000000, 0},
                                                                   {0, 0x1000000, 0},
                                                                   {0, 0x2000000, 0},
                                                                   {0, 0x4000000, 0},
                                                                   {0, 0x8000000, 0}}};
std::array<bool, 13> body_parts(const Value& value) {
    const std::array<std::uint32_t, 3> words{number(value, "word0"), number(value, "word1"),
                                             number(value, "word2")};
    std::array<bool, 13> result{};
    std::array<std::uint32_t, 3> rebuilt{};
    for (std::size_t i = 0; i < result.size(); ++i) {
        for (std::size_t word = 0; word < words.size(); ++word) {
            result[i] = result[i] || (words[word] & kBodyParts[i][word]) != 0;
        }
        if (result[i]) {
            for (std::size_t word = 0; word < words.size(); ++word) {
                rebuilt[word] |= kBodyParts[i][word];
            }
        }
    }
    if (rebuilt != words) {
        throw Error("runtime body mask cannot be expressed by an exact AvatarMask");
    }
    return result;
}

class Recovery {
  public:
    Recovery(const Asset& asset, const ControllerReference& reference,
             const ControllerPathResolver& paths, const NameReferences* names)
        : asset_(asset), root_(*asset.value), runtime_(field(root_, "m_Controller")),
          reference_(reference), paths_(paths), references_(names) {
        for (const auto& pair : array(root_, "m_TOS")) {
            const auto hash = number(pair, "first");
            const auto name = std::string(field(pair, "second").string());
            if (unity_crc32(name) != hash || !names_.emplace(hash, name).second) {
                throw Error("invalid or ambiguous controller string hash");
            }
            add_prefixes(name);
        }
    }
    ControllerRecovery run() {
        plan_layers();
        write_root();
        for (std::size_t i = 0; i < layers_.size(); ++i) {
            write_layer(layers_[i], i);
        }
        result_.yaml = output_.str();
        return std::move(result_);
    }

  private:
    const Asset& asset_;
    const Value& root_;
    const Value& runtime_;
    const ControllerReference& reference_;
    const ControllerPathResolver& paths_;
    const NameReferences* references_;
    ControllerRecovery result_;
    std::map<std::uint32_t, std::string> names_;
    std::map<std::uint32_t, std::string> prefixes_;
    std::vector<Layer> layers_;
    std::ostringstream output_;
    std::int64_t next_id_ = 1100000000000000;

    std::int64_t allocate() {
        if (next_id_ == asset_.object.path_id) {
            ++next_id_;
        }
        return next_id_++;
    }
    void add_prefixes(std::string_view name) {
        for (std::size_t end = 0; end <= name.size(); ++end) {
            if (end != name.size() && name[end] != '.') {
                continue;
            }
            const auto prefix = std::string(name.substr(0, end));
            const auto [found, inserted] = prefixes_.emplace(unity_crc32(prefix), prefix);
            if (!inserted && found->second != prefix) {
                throw Error("ambiguous controller machine path hash");
            }
        }
    }
    std::string name(std::uint32_t hash) const {
        if (hash == 0 || hash == 0xffffffff) {
            return {};
        }
        const auto found = names_.find(hash);
        if (found == names_.end()) {
            throw Error("unresolved controller string hash " + std::to_string(hash));
        }
        return found->second;
    }
    std::map<std::uint32_t, std::string> machine_paths(const std::vector<Value>& selectors) {
        std::map<std::uint32_t, std::string> paths;
        std::set<std::uint32_t> pending;
        for (std::size_t i = 0; i < selectors.size(); i += 2) {
            const auto hash = number(payload(selectors[i]), "m_FullPathID");
            if (const auto found = prefixes_.find(hash); found != prefixes_.end()) {
                paths.emplace(hash, found->second);
            } else {
                pending.insert(hash);
            }
        }
        if (pending.empty()) {
            return paths;
        }
        std::set<std::string> destinations;
        for (const auto& [hash, text] : names_) {
            (void)hash;
            for (auto arrow = text.find(" -> "); arrow != text.npos;
                 arrow = text.find(" -> ", arrow + 4)) {
                const auto destination = text.substr(arrow + 4);
                if (!destination.empty() && destination.size() <= 4096) {
                    destinations.insert(destination);
                }
            }
            if (destinations.size() > 65536) {
                throw Error("controller transition-name domain exceeds limit");
            }
        }
        const auto stored_destinations = destinations;
        if (references_) {
            for (const auto& [candidate, origins] : references_->controller_names) {
                (void)origins;
                destinations.insert(candidate);
            }
            if (destinations.size() > 65536) {
                throw Error("controller reference-name domain exceeds limit");
            }
        }
        std::size_t tested_bytes = 0;
        while (!pending.empty()) {
            bool progress = false;
            for (auto unresolved = pending.begin(); unresolved != pending.end();) {
                std::optional<std::string> recovered;
                std::optional<std::string> reference_name;
                bool stored = false;
                const auto check = [&](std::string candidate, const std::string& suffix) {
                    if (candidate.size() > 4096) {
                        return;
                    }
                    if (candidate.size() > 16 * 1024 * 1024 - tested_bytes) {
                        throw Error("controller name recovery candidate budget exceeded");
                    }
                    tested_bytes += candidate.size();
                    if (unity_crc32(candidate) == *unresolved) {
                        if (recovered && *recovered != candidate) {
                            throw Error("ambiguous controller machine path candidate");
                        }
                        recovered = std::move(candidate);
                        if (stored_destinations.contains(suffix)) {
                            stored = true;
                        } else {
                            reference_name = suffix;
                        }
                    }
                };
                for (const auto& destination : destinations) {
                    check(destination, destination);
                    for (const auto& [hash, parent] : paths) {
                        (void)hash;
                        check(parent + '.' + destination, destination);
                    }
                }
                if (recovered) {
                    if (!stored && reference_name) {
                        result_.name_references.push_back(
                            {*unresolved, *recovered, *reference_name});
                    }
                    paths.emplace(*unresolved, std::move(*recovered));
                    unresolved = pending.erase(unresolved);
                    progress = true;
                } else {
                    ++unresolved;
                }
            }
            if (!progress) {
                throw Error("unresolved controller machine path " +
                            std::to_string(*pending.begin()));
            }
        }
        return paths;
    }
    void plan_layers() {
        const auto& machines = array(runtime_, "m_StateMachineArray");
        for (const auto& wrapped : array(runtime_, "m_LayerArray")) {
            const auto& runtime = payload(wrapped);
            const auto index = number(runtime, "m_StateMachineIndex");
            if (index >= machines.size() ||
                number(runtime, "m_StateMachineSynchronizedLayerIndex") != 0) {
                throw Error("unsupported synchronized controller layer");
            }
            Layer layer;
            layer.runtime = &runtime;
            layer.machine = &payload(machines[index]);
            if (number(*layer.machine, "m_SynchronizedLayerCount") != 1) {
                throw Error("unsupported synchronized state machine");
            }
            const auto& selectors = array(*layer.machine, "m_SelectorStateConstantArray");
            if (selectors.empty() || selectors.size() % 2 != 0) {
                throw Error("controller selectors must be entry/exit pairs");
            }
            const auto paths = machine_paths(selectors);
            for (std::size_t i = 0; i < selectors.size(); i += 2) {
                Machine machine;
                machine.entry = &payload(selectors[i]);
                machine.exit = &payload(selectors[i + 1]);
                const auto hash = number(*machine.entry, "m_FullPathID");
                if (number(*machine.entry, "m_IsEntry") != 1 ||
                    number(*machine.exit, "m_IsEntry") != 0 ||
                    number(*machine.exit, "m_FullPathID") != hash) {
                    throw Error("controller selector pair does not match");
                }
                machine.path = paths.at(hash);
                machine.id = allocate();
                layer.machines.push_back(std::move(machine));
            }
            for (std::size_t i = 0; i < layer.machines.size(); ++i) {
                auto& machine = layer.machines[i];
                machine.name = machine.path;
                if (i != 0) {
                    std::size_t longest = 0;
                    bool found_parent = false;
                    for (std::size_t parent = 0; parent < layer.machines.size(); ++parent) {
                        const auto prefix = layer.machines[parent].path + '.';
                        if (machine.path.starts_with(prefix) && prefix.size() > longest) {
                            found_parent = true;
                            longest = prefix.size();
                            machine.parent = parent;
                        }
                    }
                    if (!found_parent) {
                        throw Error("state machine has no recovered parent");
                    }
                    machine.name.erase(0, longest);
                }
            }
            for (const auto& wrapped_state : array(*layer.machine, "m_StateConstantArray")) {
                const auto& state = payload(wrapped_state);
                const auto full = name(number(state, "m_FullPathID"));
                const auto short_name = name(number(state, "m_NameID"));
                if (!full.ends_with('.' + short_name)) {
                    throw Error("state full path does not contain its short name");
                }
                const auto path = full.substr(0, full.size() - short_name.size() - 1);
                const auto found =
                    std::find_if(layer.machines.begin(), layer.machines.end(),
                                 [&](const Machine& candidate) { return candidate.path == path; });
                if (found == layer.machines.end()) {
                    throw Error("state has no recovered parent machine");
                }
                layer.state_parents.push_back(std::size_t(found - layer.machines.begin()));
                layer.state_ids.push_back(allocate());
                ++result_.states;
            }
            for (auto& machine : layer.machines) {
                const auto& entries = array(*machine.entry, "m_TransitionConstantArray");
                if (entries.empty()) {
                    throw Error("entry selector has no default destination");
                }
                const auto& last = payload(entries.back());
                if (!array(last, "m_ConditionConstantArray").empty()) {
                    throw Error("entry selector default has conditions");
                }
                const auto state = number(last, "m_Destination");
                if (state != 0xffffffff) {
                    if (state >= layer.state_ids.size()) {
                        throw Error("entry default state exceeds state table");
                    }
                    machine.default_state = layer.state_ids[state];
                }
            }
            for (const auto& entry : array(payload(field(runtime, "m_SkeletonMask")), "m_Data")) {
                if (!paths_) {
                    throw Error("transform avatar masks require a source path resolver");
                }
                const auto hash = number(entry, "m_PathHash");
                auto path = paths_(hash);
                if (path.source_hash != hash || unity_crc32(path.source_path) != hash) {
                    throw Error("transform mask path does not preserve its source identity");
                }
                const auto weight = real(entry, "m_Weight");
                if (weight != 0 && weight != 1) {
                    throw Error("unsupported nonbinary transform mask weight");
                }
                layer.transform_mask.emplace_back(path.exported_path, weight);
                result_.mask_paths.push_back(std::move(path));
            }
            const auto parts = body_parts(field(runtime, "m_BodyMask"));
            if (!layer.transform_mask.empty() ||
                !std::all_of(parts.begin(), parts.end(), [](bool value) { return value; })) {
                layer.mask = allocate();
            }
            layers_.push_back(std::move(layer));
            ++result_.layers;
        }
    }
    void write_root() {
        header(output_, 91, asset_.object.path_id, "AnimatorController", asset_.name, 0);
        output_ << "  serializedVersion: 5\n  m_AnimatorParameters:";
        const auto& parameters = array(payload(field(runtime_, "m_Values")), "m_ValueArray");
        const auto& defaults = payload(field(runtime_, "m_DefaultValues"));
        output_ << (parameters.empty() ? " []\n" : "\n");
        for (const auto& parameter : parameters) {
            const auto type = number(parameter, "m_Type");
            const auto index = number(parameter, "m_Index");
            std::string float_value = "0";
            std::string int_value = "0";
            unsigned bool_value = 0;
            if (type == 1 || type == 3) {
                const auto& values = array(defaults, type == 1 ? "m_FloatValues" : "m_IntValues");
                if (index >= values.size()) {
                    throw Error("parameter default index exceeds value table");
                }
                (type == 1 ? float_value : int_value) = scalar(values[index]);
            } else if (type == 4 || type == 9) {
                const auto* values = field(defaults, "m_BoolValues").array();
                if (!values || values->kind != ValueKind::bytes || index >= values->bytes.size()) {
                    throw Error("parameter default index exceeds boolean table");
                }
                bool_value = values->bytes[index];
                if (bool_value > 1) {
                    throw Error("parameter default is not boolean");
                }
            } else {
                throw Error("unsupported Animator parameter type");
            }
            output_ << "  - m_Name: " << json_string(name(number(parameter, "m_ID")))
                    << "\n    m_Type: " << type << "\n    m_DefaultFloat: " << float_value
                    << "\n    m_DefaultInt: " << int_value << "\n    m_DefaultBool: " << bool_value
                    << "\n    m_Controller: {fileID: 0}\n";
        }
        output_ << "  m_AnimatorLayers:" << (layers_.empty() ? " []\n" : "\n");
        for (const auto& layer : layers_) {
            output_ << "  - serializedVersion: 5\n    m_Name: "
                    << json_string(name(number(*layer.runtime, "m_Binding")))
                    << "\n    m_StateMachine: " << local(layer.machines.front().id)
                    << "\n    m_Mask: " << local(layer.mask)
                    << "\n    m_Motions: []\n    m_Behaviours: []\n    m_BlendingMode: "
                    << number(*layer.runtime, "(int&)m_LayerBlendingMode")
                    << "\n    m_SyncedLayerIndex: -1\n    m_DefaultWeight: "
                    << scalar(field(*layer.runtime, "m_DefaultWeight"))
                    << "\n    m_IKPass: " << number(*layer.runtime, "m_IKPass")
                    << "\n    m_SyncedLayerAffectsTiming: "
                    << number(*layer.runtime, "m_SyncedLayerAffectsTiming")
                    << "\n    m_Controller: " << local(asset_.object.path_id) << '\n';
        }
    }
    std::string destination(const Layer& layer, std::uint32_t target, std::size_t owner) const {
        std::int64_t state = 0;
        std::int64_t machine = 0;
        bool exit = false;
        if (target < layer.state_ids.size()) {
            state = layer.state_ids[target];
        } else if (target >= 30000 && target - 30000 < layer.machines.size() * 2) {
            const auto selector = target - 30000;
            exit = (selector & 1) != 0;
            if (exit && selector / 2 != owner) {
                throw Error("exit destination differs from transition's owner");
            }
            if (!exit) {
                machine = layer.machines[selector / 2].id;
            }
        } else {
            throw Error("invalid controller transition destination");
        }
        return "  m_DstStateMachine: " + local(machine) + "\n  m_DstState: " + local(state) +
               "\n  m_Solo: 0\n  m_Mute: 0\n  m_IsExit: " + (exit ? "1\n" : "0\n");
    }
    std::int64_t transition(const Layer& layer, const Value& value, std::size_t owner,
                            bool selector) {
        const auto id = allocate();
        const auto label = selector ? std::string{} : name(number(value, "m_UserID"));
        header(output_, selector ? 1109 : 1101, id,
               selector ? "AnimatorTransition" : "AnimatorStateTransition", label);
        const auto& conditions = array(value, "m_ConditionConstantArray");
        output_ << "  m_Conditions:" << (conditions.empty() ? " []\n" : "\n");
        for (const auto& wrapped : conditions) {
            const auto& condition = payload(wrapped);
            output_ << "  - m_ConditionMode: " << number(condition, "m_ConditionMode")
                    << "\n    m_ConditionEvent: "
                    << json_string(name(number(condition, "m_EventID")))
                    << "\n    m_EventTreshold: " << scalar(field(condition, "m_EventThreshold"))
                    << '\n';
        }
        output_ << destination(
            layer, number(value, selector ? "m_Destination" : "m_DestinationState"), owner);
        if (!selector) {
            output_ << "  serializedVersion: 3\n";
            for (const auto key : {"m_TransitionDuration", "m_TransitionOffset", "m_ExitTime",
                                   "m_HasExitTime", "m_HasFixedDuration", "m_InterruptionSource",
                                   "m_OrderedInterruption", "m_CanTransitionToSelf"}) {
                output_ << "  " << key << ": " << scalar(field(value, key)) << '\n';
            }
        }
        return id;
    }
    std::vector<std::int64_t> transitions(const Layer& layer, const std::vector<Value>& values,
                                          std::size_t owner, bool selector,
                                          std::size_t omit_last = 0) {
        if (omit_last > values.size()) {
            throw Error("cannot omit missing selector default");
        }
        std::vector<std::int64_t> ids;
        for (std::size_t i = 0; i < values.size() - omit_last; ++i) {
            ids.push_back(transition(layer, payload(values[i]), owner, selector));
        }
        return ids;
    }
    void pointer_list(std::string_view key, const std::vector<std::int64_t>& ids) {
        output_ << "  " << key << ':' << (ids.empty() ? " []\n" : "\n");
        for (const auto id : ids) {
            output_ << "  - " << local(id) << '\n';
        }
    }
    void behaviours(std::uint32_t hash, std::size_t layer_index) {
        const auto& description = field(root_, "m_StateMachineBehaviourVectorDescription");
        const auto& indices = array(description, "m_StateMachineBehaviourIndices");
        const auto& pointers = array(root_, "m_StateMachineBehaviours");
        std::vector<PPtr> found;
        for (const auto& range : array(description, "m_StateMachineBehaviourRanges")) {
            const auto& first = field(range, "first");
            if (number(first, "m_StateID") != hash ||
                number(first, "m_LayerIndex") != layer_index) {
                continue;
            }
            const auto& second = field(range, "second");
            const auto start = number(second, "m_StartIndex");
            const auto count = number(second, "m_Count");
            if (start > indices.size() || count > indices.size() - start) {
                throw Error("behaviour range exceeds index table");
            }
            for (std::size_t i = start; i < start + count; ++i) {
                const auto index = indices[i].integer();
                if (index < 0 || std::uint64_t(index) >= pointers.size()) {
                    throw Error("behaviour index exceeds pointer table");
                }
                const auto pointer = as_pptr(pointers[std::size_t(index)]);
                if (!pointer) {
                    throw Error("invalid behaviour pointer");
                }
                found.push_back(*pointer);
            }
        }
        output_ << "  m_StateMachineBehaviours:" << (found.empty() ? " []\n" : "\n");
        for (const auto pointer : found) {
            output_ << "  - " << reference_(pointer) << '\n';
        }
    }
    std::string motion(const Value& state) {
        const auto& indices = array(state, "m_BlendTreeConstantIndexArray");
        if (indices.size() != 1) {
            throw Error("unsupported synchronized blend tree indices");
        }
        const auto index = indices.front().integer();
        if (index == -1) {
            return local(0);
        }
        const auto& trees = array(state, "m_BlendTreeConstantArray");
        if (index < 0 || std::uint64_t(index) >= trees.size()) {
            throw Error("blend tree index exceeds table");
        }
        const auto& nodes = array(payload(trees[std::size_t(index)]), "m_NodeArray");
        if (nodes.empty() || nodes.size() > 100000) {
            throw Error("invalid blend tree node count");
        }
        std::set<std::size_t> active;
        std::map<std::size_t, std::string> completed;
        return blend_node(nodes, 0, active, completed);
    }
    std::string blend_node(const std::vector<Value>& nodes, std::size_t index,
                           std::set<std::size_t>& active,
                           std::map<std::size_t, std::string>& completed) {
        if (const auto found = completed.find(index); found != completed.end()) {
            return found->second;
        }
        if (index >= nodes.size() || active.size() >= 128 || !active.insert(index).second) {
            throw Error("invalid or cyclic blend tree");
        }
        const auto& node = payload(nodes[index]);
        const auto& children = array(node, "m_ChildIndices");
        const auto clip_index = number(node, "m_ClipID");
        if (children.empty() && clip_index != 0xffffffff) {
            const auto& clips = array(root_, "m_AnimationClips");
            if (clip_index >= clips.size()) {
                throw Error("blend tree clip index exceeds pointer table");
            }
            const auto pointer = as_pptr(clips[clip_index]);
            if (!pointer) {
                throw Error("blend tree clip is not a reference");
            }
            const auto result = reference_(*pointer);
            active.erase(index);
            completed.emplace(index, result);
            return result;
        }
        const auto type = number(node, "m_BlendType");
        if (type > 4) {
            throw Error("unsupported blend tree type");
        }
        const auto id = allocate();
        const auto& thresholds =
            array(payload(field(node, "m_Blend1dData")), "m_ChildThresholdArray");
        const auto& positions =
            array(payload(field(node, "m_Blend2dData")), "m_ChildPositionArray");
        const auto& direct = payload(field(node, "m_BlendDirectData"));
        const auto& parameters = array(direct, "m_ChildBlendEventIDArray");
        if ((type == 0 && thresholds.size() != children.size()) ||
            (type > 0 && type < 4 && positions.size() != children.size()) ||
            (type == 4 && parameters.size() != children.size())) {
            throw Error("blend tree child metadata counts disagree");
        }
        std::vector<std::string> motions;
        for (const auto& child : children) {
            motions.push_back(blend_node(nodes, std::size_t(child.integer()), active, completed));
        }
        header(output_, 206, id, "BlendTree", "Recovered BlendTree " + std::to_string(id), 0);
        output_ << "  m_Childs:" << (children.empty() ? " []\n" : "\n");
        for (std::size_t i = 0; i < children.size(); ++i) {
            const auto& child = payload(nodes[std::size_t(children[i].integer())]);
            const auto duration = real(child, "m_Duration");
            const bool leaf = array(child, "m_ChildIndices").empty();
            if (leaf && (!std::isfinite(duration) || duration == 0)) {
                throw Error("invalid blend tree leaf duration");
            }
            output_ << "  - serializedVersion: 2\n    m_Motion: " << motions[i]
                    << "\n    m_Threshold: " << (type == 0 ? scalar(thresholds[i]) : "0")
                    << "\n    m_Position: {x: "
                    << (type > 0 && type < 4 ? scalar(field(positions[i], "x")) : "0")
                    << ", y: " << (type > 0 && type < 4 ? scalar(field(positions[i], "y")) : "0")
                    << "}\n    m_TimeScale: " << floating(leaf ? 1.0f / duration : 1.0f)
                    << "\n    m_CycleOffset: " << scalar(field(child, "m_CycleOffset"))
                    << "\n    m_DirectBlendParameter: "
                    << json_string(type == 4 ? name(std::uint32_t(parameters[i].bits)) : "")
                    << "\n    m_Mirror: " << number(child, "m_Mirror") << '\n';
        }
        output_ << "  m_BlendParameter: " << json_string(name(number(node, "m_BlendEventID")))
                << "\n  m_BlendParameterY: " << json_string(name(number(node, "m_BlendEventYID")))
                << "\n  m_MinThreshold: " << (thresholds.empty() ? "0" : scalar(thresholds.front()))
                << "\n  m_MaxThreshold: " << (thresholds.empty() ? "1" : scalar(thresholds.back()))
                << "\n  m_UseAutomaticThresholds: 0\n  m_NormalizedBlendValues: "
                << number(direct, "m_NormalizedBlendValues") << "\n  m_BlendType: " << type << '\n';
        ++result_.blend_trees;
        active.erase(index);
        const auto result = local(id);
        completed.emplace(index, result);
        return result;
    }
    void write_layer(const Layer& layer, std::size_t layer_index) {
        const auto& states = array(*layer.machine, "m_StateConstantArray");
        for (std::size_t i = 0; i < states.size(); ++i) {
            const auto& state = payload(states[i]);
            const auto ids = transitions(layer, array(state, "m_TransitionConstantArray"),
                                         layer.state_parents[i], false);
            const auto state_motion = motion(state);
            header(output_, 1102, layer.state_ids[i], "AnimatorState",
                   name(number(state, "m_NameID")));
            output_ << "  serializedVersion: 6\n  m_Speed: " << scalar(field(state, "m_Speed"))
                    << "\n  m_CycleOffset: " << scalar(field(state, "m_CycleOffset")) << '\n';
            pointer_list("m_Transitions", ids);
            behaviours(number(state, "m_FullPathID"), layer_index);
            output_ << "  m_Position: {x: 50, y: 50, z: 0}\n";
            for (const auto key : {"m_IKOnFeet", "m_WriteDefaultValues", "m_Mirror"}) {
                output_ << "  " << key << ": " << number(state, key) << '\n';
            }
            constexpr std::pair<std::string_view, std::string_view> parameters[] = {
                {"Speed", "m_SpeedParamID"},
                {"Mirror", "m_MirrorParamID"},
                {"CycleOffset", "m_CycleOffsetParamID"},
                {"Time", "m_TimeParamID"}};
            for (const auto& [prefix, key] : parameters) {
                output_ << "  m_" << prefix << "ParameterActive: " << (number(state, key) != 0)
                        << '\n';
            }
            output_ << "  m_Motion: " << state_motion
                    << "\n  m_Tag: " << json_string(name(number(state, "m_TagID"))) << '\n';
            for (const auto& [prefix, key] : parameters) {
                output_ << "  m_" << prefix
                        << "Parameter: " << json_string(name(number(state, key))) << '\n';
            }
        }
        const auto any = transitions(
            layer, array(*layer.machine, "m_AnyStateTransitionConstantArray"), 0, false);
        for (std::size_t i = 0; i < layer.machines.size(); ++i) {
            const auto& machine = layer.machines[i];
            const auto entries =
                transitions(layer, array(*machine.entry, "m_TransitionConstantArray"), i, true, 1);
            std::map<std::int64_t, std::vector<std::int64_t>> exits;
            for (std::size_t child = 1; child < layer.machines.size(); ++child) {
                const auto& nested = layer.machines[child];
                if (nested.parent != i) {
                    continue;
                }
                const auto& values = array(*nested.exit, "m_TransitionConstantArray");
                bool implicit = false;
                if (values.size() == 1) {
                    const auto& value = payload(values.front());
                    const auto target = number(value, "m_Destination");
                    implicit = array(value, "m_ConditionConstantArray").empty() &&
                               target < layer.state_ids.size() &&
                               layer.state_ids[target] == machine.default_state;
                }
                if (!implicit) {
                    exits.emplace(nested.id, transitions(layer, values, i, true));
                }
            }
            header(output_, 1107, machine.id, "AnimatorStateMachine", machine.name);
            output_ << "  serializedVersion: 6\n  m_ChildStates:";
            bool has_states = false;
            for (std::size_t state = 0; state < states.size(); ++state) {
                if (layer.state_parents[state] == i) {
                    output_ << (has_states ? "" : "\n") << "  - serializedVersion: 1\n    m_State: "
                            << local(layer.state_ids[state])
                            << "\n    m_Position: {x: " << 200 + state * 40 << ", y: " << state * 60
                            << ", z: 0}\n";
                    has_states = true;
                }
            }
            if (!has_states) {
                output_ << " []\n";
            }
            output_ << "  m_ChildStateMachines:";
            bool has_children = false;
            for (std::size_t child = 1; child < layer.machines.size(); ++child) {
                if (layer.machines[child].parent == i) {
                    output_ << (has_children ? "" : "\n")
                            << "  - serializedVersion: 1\n    m_StateMachine: "
                            << local(layer.machines[child].id)
                            << "\n    m_Position: {x: 400, y: " << child * 80 << ", z: 0}\n";
                    has_children = true;
                }
            }
            if (!has_children) {
                output_ << " []\n";
            }
            pointer_list("m_AnyStateTransitions", i == 0 ? any : std::vector<std::int64_t>{});
            pointer_list("m_EntryTransitions", entries);
            output_ << "  m_StateMachineTransitions:" << (exits.empty() ? " {}\n" : "\n");
            for (const auto& [child, ids] : exits) {
                output_ << "  - first: " << local(child)
                        << "\n    second:" << (ids.empty() ? " []\n" : "\n");
                for (const auto id : ids) {
                    output_ << "    - " << local(id) << '\n';
                }
            }
            behaviours(number(*machine.entry, "m_FullPathID"), layer_index);
            output_ << "  m_AnyStatePosition: {x: 50, y: 20, z: 0}\n  m_EntryPosition: {x: 50, y: "
                       "120, z: 0}\n"
                       "  m_ExitPosition: {x: 800, y: 120, z: 0}\n  m_ParentStateMachinePosition: "
                       "{x: 800, y: 20, z: 0}\n"
                       "  m_DefaultState: "
                    << local(machine.default_state) << '\n';
        }
        if (layer.mask != 0) {
            header(output_, 319, layer.mask, "AvatarMask",
                   "Recovered mask for " + name(number(*layer.runtime, "m_Binding")));
            output_ << "  m_Mask:";
            const auto parts = body_parts(field(*layer.runtime, "m_BodyMask"));
            for (const auto part : parts) {
                output_ << "\n  - " << part;
            }
            output_ << "\n  m_Elements:";
            if (layer.transform_mask.empty()) {
                output_ << " []\n";
            } else {
                output_ << '\n';
                for (const auto& [path, weight] : layer.transform_mask) {
                    output_ << "  - m_Path: " << json_string(path)
                            << "\n    m_Weight: " << floating(weight) << '\n';
                }
            }
        }
    }
};
} // namespace
ControllerRecovery recover_controller(const Asset& asset, const ControllerReference& reference,
                                      const ControllerPathResolver& paths,
                                      const NameReferences* names) {
    if (!asset.value || asset.class_id != 91) {
        throw Error("controller recovery requires a decoded AnimatorController");
    }
    return Recovery(asset, reference, paths, names).run();
}
} // namespace vrca
