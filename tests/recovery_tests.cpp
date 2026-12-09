// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/animation.hpp"
#include "vrca/animation_cache.hpp"
#include "vrca/animation_compare.hpp"
#include "vrca/controller.hpp"
#include "vrca/controller_compare.hpp"
#include "vrca/mesh_cache.hpp"
#include "vrca/name_references.hpp"
#include "vrca/project.hpp"
#include "vrca/publication.hpp"
#include "vrca/shader_catalog.hpp"
#include "vrca/shader_compare.hpp"
#include "vrca/shader_export.hpp"
#include "vrca/shaders.hpp"
#include "vrca/unity_yaml.hpp"
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <set>
#include <sstream>

namespace {
using vrca::Value;
using vrca::ValueKind;
void check(bool condition, std::string_view message) {
    if (!condition) {
        throw vrca::Error(std::string(message));
    }
}
void reject(const std::function<void()>& operation) {
    bool rejected = false;
    try {
        operation();
    } catch (const vrca::Error&) {
        rejected = true;
    }
    check(rejected, "invalid recovery input was accepted");
}
struct Fixture {
    std::deque<vrca::Node> nodes;
    std::array<std::uint8_t, 1> booleans{1};
    Value value(std::string name, ValueKind kind, std::vector<Value> children = {}) {
        vrca::Node node;
        node.name = std::move(name);
        nodes.push_back(std::move(node));
        Value result;
        result.node = &nodes.back();
        result.kind = kind;
        result.children = std::move(children);
        return result;
    }
    Value object(std::string name, std::vector<Value> children) {
        return value(std::move(name), ValueKind::structure, std::move(children));
    }
    Value array(std::string name, std::vector<Value> children = {}) {
        return value(std::move(name), ValueKind::array, std::move(children));
    }
    Value integer(std::string name, std::uint32_t bits) {
        auto result = value(std::move(name), ValueKind::integer);
        result.bits = bits;
        result.width = 4;
        result.unsigned_integer = true;
        return result;
    }
    Value real(std::string name, float number) {
        auto result = value(std::move(name), ValueKind::floating);
        result.bits = std::bit_cast<std::uint32_t>(number);
        result.width = 4;
        return result;
    }
    Value text(std::string name, std::string text) {
        auto result = value(std::move(name), ValueKind::string);
        result.text = std::move(text);
        return result;
    }
    Value pointer(std::string name, std::uint32_t id) {
        auto result = object(std::move(name), {integer("m_FileID", 0), integer("m_PathID", id)});
        nodes.back().type = "PPtr<Object>";
        return result;
    }
    Value selector(bool entry, unsigned destination) {
        return object("data", {integer("m_IsEntry", entry),
                               integer("m_FullPathID", vrca::unity_crc32("Layer")),
                               array("m_TransitionConstantArray",
                                     {object("data", {integer("m_Destination", destination),
                                                      array("m_ConditionConstantArray")})})});
    }
    vrca::Asset clip(bool streamed) {
        std::vector<Value> words;
        const auto word = [&](std::uint32_t bits) { words.push_back(integer("data", bits)); };
        const auto float_word = [&](float value) { word(std::bit_cast<std::uint32_t>(value)); };
        if (streamed) {
            float_word(0);
            word(1);
            word(0);
            for (const auto value : {1.0f, 2.0f, 3.0f, 4.0f}) {
                float_word(value);
            }
            float_word(1);
            word(1);
            word(0);
            for (const auto value : {0.0f, 0.0f, 0.0f, 10.0f}) {
                float_word(value);
            }
        }
        float_word(std::numeric_limits<float>::infinity());
        word(0);
        auto script = object("script", {integer("m_FileID", 0), integer("m_PathID", 0)});
        nodes.back().type = "PPtr<MonoScript>";
        vrca::Asset result;
        result.class_id = 74;
        result.value = object(
            "Base",
            {integer("m_MuscleClipSize", 0), integer("m_Legacy", 0),
             object(
                 "m_MuscleClip",
                 {real("m_StartTime", 0), real("m_StopTime", 1),
                  object("m_Clip",
                         {object("data",
                                 {object("m_StreamedClip", {integer("curveCount", streamed ? 1 : 0),
                                                            array("data", words)}),
                                  object("m_DenseClip",
                                         {integer("m_FrameCount", 0), integer("m_CurveCount", 0),
                                          real("m_SampleRate", 60), real("m_BeginTime", 0),
                                          array("m_SampleArray")}),
                                  object("m_ConstantClip",
                                         {array("data", streamed ? std::vector<Value>{}
                                                                 : std::vector<Value>{real(
                                                                       "data", 0.75f)})})})})}),
             object("m_ClipBindingConstant",
                    {array("genericBindings",
                           {object("data", {integer("path", 0),
                                            integer("attribute", vrca::unity_crc32("Speed")),
                                            integer("typeID", 95), integer("customType", 0),
                                            integer("isPPtrCurve", 0), integer("isIntCurve", 0),
                                            script})})})});
        return result;
    }
    vrca::Asset controller() {
        auto bools = value("m_BoolValues", ValueKind::bytes);
        bools.bytes = booleans;
        auto no_motion = integer("data", 0xffffffff);
        no_motion.bits = std::uint64_t(-1);
        no_motion.unsigned_integer = false;
        auto state = object(
            "data",
            {array("m_TransitionConstantArray"),
             array("m_BlendTreeConstantIndexArray", {no_motion}), array("m_BlendTreeConstantArray"),
             integer("m_NameID", vrca::unity_crc32("Idle")),
             integer("m_FullPathID", vrca::unity_crc32("Layer.Idle")), integer("m_TagID", 0),
             integer("m_SpeedParamID", 0), integer("m_MirrorParamID", 0),
             integer("m_CycleOffsetParamID", 0), integer("m_TimeParamID", 0), real("m_Speed", 1),
             real("m_CycleOffset", 0), integer("m_IKOnFeet", 0), integer("m_WriteDefaultValues", 1),
             integer("m_Mirror", 0)});
        auto machine = object(
            "data",
            {array("m_StateConstantArray", {state}), array("m_AnyStateTransitionConstantArray"),
             array("m_SelectorStateConstantArray", {selector(true, 0), selector(false, 30000)}),
             integer("m_SynchronizedLayerCount", 1)});
        auto layer = object(
            "data",
            {integer("m_StateMachineIndex", 0), integer("m_StateMachineSynchronizedLayerIndex", 0),
             object("m_BodyMask", {integer("word0", 0xffffffff), integer("word1", 0xffffffff),
                                   integer("word2", 0x7ffff)}),
             object("m_SkeletonMask", {array("m_Data")}),
             integer("m_Binding", vrca::unity_crc32("Layer")),
             integer("(int&)m_LayerBlendingMode", 0), real("m_DefaultWeight", 1),
             integer("m_IKPass", 0), integer("m_SyncedLayerAffectsTiming", 0)});
        auto parameter = [&](std::string_view name, unsigned type) {
            return object("data", {integer("m_ID", vrca::unity_crc32(name)),
                                   integer("m_Type", type), integer("m_Index", 0)});
        };
        std::vector<Value> names;
        for (const auto* name : {"", "Layer", "Layer.Idle", "Idle", "Speed", "Flag"}) {
            names.push_back(
                object("data", {integer("first", vrca::unity_crc32(name)), text("second", name)}));
        }
        vrca::Asset result;
        result.class_id = 91;
        result.object.path_id = 9100000;
        result.name = "Controlled";
        result.value = object(
            "Base",
            {array("m_TOS", names),
             object("m_Controller",
                    {array("m_LayerArray", {layer}), array("m_StateMachineArray", {machine}),
                     object("m_Values",
                            {array("m_ValueArray", {parameter("Speed", 1), parameter("Flag", 4)})}),
                     object("m_DefaultValues", {array("m_FloatValues", {real("data", 0.75f)}),
                                                array("m_IntValues"), bools})}),
             array("m_AnimationClips"), array("m_StateMachineBehaviours"),
             integer("m_MultiThreadedStateMachine", 1),
             object("m_StateMachineBehaviourVectorDescription",
                    {array("m_StateMachineBehaviourRanges"),
                     array("m_StateMachineBehaviourIndices")})});
        return result;
    }
};
Value& member(Value& value, std::string_view name) {
    for (auto& child : value.children) {
        if (child.node->name == name) {
            return child;
        }
    }
    throw vrca::Error("test fixture field missing");
}
void test_controller() {
    Fixture fixture;
    const auto asset = fixture.controller();
    const auto reference = [](vrca::PPtr) -> std::string {
        throw vrca::Error("unexpected reference");
    };
    const auto result = vrca::recover_controller(asset, reference);
    check(result.layers == 1 && result.states == 1 && result.blend_trees == 0,
          "controller graph counts");
    check(result.yaml.find("m_DefaultFloat: 0.75") != std::string::npos, "parameter float default");
    check(result.yaml.find("m_DefaultBool: 1") != std::string::npos, "parameter boolean default");
    auto changed = asset;
    auto& runtime = member(*changed.value, "m_Controller");
    auto& layer = member(runtime, "m_LayerArray").children.front();
    member(layer, "m_StateMachineIndex").bits = 9;
    reject([&] { (void)vrca::recover_controller(changed, reference); });
    changed = asset;
    auto& machines = member(member(*changed.value, "m_Controller"), "m_StateMachineArray");
    auto& selectors = member(machines.children.front(), "m_SelectorStateConstantArray");
    member(selectors.children.front(), "m_IsEntry").bits = 0;
    reject([&] { (void)vrca::recover_controller(changed, reference); });
    changed = asset;
    auto& changed_layer =
        member(member(*changed.value, "m_Controller"), "m_LayerArray").children.front();
    member(member(changed_layer, "m_BodyMask"), "word0").bits = 2;
    reject([&] { (void)vrca::recover_controller(changed, reference); });
    changed = asset;
    auto& values =
        member(member(member(*changed.value, "m_Controller"), "m_Values"), "m_ValueArray");
    member(values.children.front(), "m_Index").bits = 100;
    reject([&] { (void)vrca::recover_controller(changed, reference); });
    changed = asset;
    member(member(*changed.value, "m_TOS").children.front(), "second").text = "changed";
    reject([&] { (void)vrca::recover_controller(changed, reference); });
}

void test_controller_transition_names() {
    Fixture fixture;
    auto controller = fixture.controller();
    auto& selectors =
        member(member(member(*controller.value, "m_Controller"), "m_StateMachineArray").children[0],
               "m_SelectorStateConstantArray");
    const auto hash = vrca::unity_crc32("Layer.Unoccupied");
    auto entry = fixture.selector(true, 0xffffffffU);
    auto exit = fixture.selector(false, 0);
    member(entry, "m_FullPathID").bits = hash;
    member(exit, "m_FullPathID").bits = hash;
    selectors.children.push_back(entry);
    selectors.children.push_back(exit);
    const auto reference = [](vrca::PPtr) { return std::string("{fileID: 0}"); };
    reject([&] { (void)vrca::recover_controller(controller, reference); });
    const std::string source = "--- !u!1107 &71\nAnimatorStateMachine:\n  m_Name: Unoccupied\n";
    vrca::ShaderInput input;
    input.files.push_back({"Controlled.controller", vrca::Bytes(source.begin(), source.end())});
    input.source_hash = vrca::sha256(input.files[0].bytes);
    vrca::NameReferences references;
    vrca::collect_name_references(references, input);
    const auto supplied = vrca::recover_controller(controller, reference, {}, &references);
    check(supplied.name_references.size() == 1 && supplied.name_references[0].source_hash == hash &&
              supplied.name_references[0].full_path == "Layer.Unoccupied" &&
              supplied.name_references[0].reference_name == "Unoccupied",
          "supplied machine labels require a full-path CRC match and explicit provenance");
    const std::string label = "Idle -> Unoccupied";
    member(*controller.value, "m_TOS")
        .children.push_back(
            fixture.object("data", {fixture.integer("first", vrca::unity_crc32(label)),
                                    fixture.text("second", label)}));
    const auto recovered = vrca::recover_controller(controller, reference);
    check(recovered.issues.empty() &&
              recovered.yaml.find("m_Name: \"Unoccupied\"") != std::string::npos &&
              vrca::recover_controller(controller, reference, {}, &references)
                  .name_references.empty(),
          "empty machine names use stored transition labels only after full-path CRC validation");
    member(selectors.children.back(), "m_FullPathID").bits ^= 1;
    reject([&] { (void)vrca::recover_controller(controller, reference); });
}

void test_controller_transform_masks() {
    Fixture fixture;
    auto controller = fixture.controller();
    auto& layer = member(member(*controller.value, "m_Controller"), "m_LayerArray").children[0];
    const std::string original = "Rig/Probe_7182930405";
    const auto hash = vrca::unity_crc32(original);
    auto& entries = member(member(layer, "m_SkeletonMask"), "m_Data");
    entries.children = {
        fixture.object("data", {fixture.integer("m_PathHash", 0), fixture.real("m_Weight", 1)}),
        fixture.object("data", {fixture.integer("m_PathHash", hash), fixture.real("m_Weight", 0)})};
    const auto reference = [](vrca::PPtr) { return std::string("{fileID: 0}"); };
    reject([&] { (void)vrca::recover_controller(controller, reference); });
    const auto paths = [&](std::uint32_t requested) {
        return requested == 0 ? vrca::ControllerTransformPath{0, "", ""}
                              : vrca::ControllerTransformPath{requested, original, "Rig/Probe"};
    };
    const auto recovered = vrca::recover_controller(controller, reference, paths);
    check(recovered.mask_paths.size() == 2 && recovered.mask_paths[1].source_hash == hash &&
              recovered.mask_paths[1].source_path == original &&
              recovered.mask_paths[1].exported_path == "Rig/Probe" &&
              recovered.yaml.find("m_Path: \"Rig/Probe\"") != std::string::npos,
          "transform masks preserve weights and carry explicit source-to-export path mapping");
    reject([&] {
        (void)vrca::recover_controller(controller, reference, [](std::uint32_t requested) {
            return vrca::ControllerTransformPath{requested, "Wrong", "Rig/Probe"};
        });
    });
    member(entries.children[1], "m_Weight").bits = std::bit_cast<std::uint32_t>(0.25f);
    reject([&] { (void)vrca::recover_controller(controller, reference, paths); });
}
void test_float_preservation() {
    std::uint32_t state = 0x1267abcd;
    for (unsigned i = 0; i < 10000; ++i) {
        state = state * 1664525U + 1013904223U;
        const float value = std::bit_cast<float>(state);
        if (!std::isfinite(value)) {
            continue;
        }
        const auto text = vrca::unity_float(value);
        char* end = nullptr;
        const auto parsed = std::strtof(text.c_str(), &end);
        check(end == text.data() + text.size() && std::bit_cast<std::uint32_t>(parsed) == state,
              "float bit preservation");
    }
    check(vrca::unity_float(-0.0f) == "-0", "negative zero preservation");
    check(vrca::unity_float(std::numeric_limits<float>::infinity()) == "Infinity",
          "Unity infinity syntax");
    check(vrca::unity_float(0x7fc00000U, 4) == "NaN" && vrca::unity_float(0xffc00000U, 4) == "-NaN",
          "canonical float32 NaN signs use independently checked native parser spellings");
    reject([] { (void)vrca::unity_float(0x7fc00001U, 4); });
    reject([] { (void)vrca::unity_float(0, 2); });
}
void test_unity_maps() {
    std::vector<vrca::Node> schema(6);
    constexpr std::string_view types[] = {"map", "Array", "int", "pair", "UInt32", "string"};
    constexpr std::string_view names[] = {"m_Table", "Array", "size", "data", "first", "second"};
    for (std::size_t i = 0; i < schema.size(); ++i) {
        schema[i].type = types[i];
        schema[i].name = names[i];
        schema[i].end = i == 2 ? 3 : i == 4 ? 5 : 6;
    }
    schema[1].type_flags = 1;
    vrca::Value key{.node = &schema[4],
                    .kind = vrca::ValueKind::integer,
                    .bits = 0xffffffffu,
                    .unsigned_integer = true,
                    .width = 4};
    vrca::Value mapped{.node = &schema[5], .kind = vrca::ValueKind::string, .text = "first"};
    vrca::Value pair{.node = &schema[3], .children = {key, mapped}};
    vrca::Value array{.node = &schema[1], .kind = vrca::ValueKind::array, .children = {pair, pair}};
    array.children[1].children[0].bits = 7;
    array.children[1].children[1].text = "second";
    vrca::Value table{.node = &schema[0], .children = {array}};
    const vrca::UnityYamlValueWriter write_value =
        [](std::ostream& output, const vrca::Value& value, std::size_t indent) {
            check(indent == 4, "map value callback retains nesting depth");
            output << ' ';
            if (value.kind == vrca::ValueKind::string) {
                output << vrca::json_string(value.text);
            } else {
                output << vrca::unity_float(value.bits, value.width);
            }
            output << '\n';
        };
    std::ostringstream numeric;
    vrca::write_unity_map(numeric, table, schema, 2, write_value);
    check(numeric.str() == "\n    4294967295: \"first\"\n    7: \"second\"\n",
          "numeric Unity maps retain unsigned keys and source entry order");
    table.children[0].children[1].children[0].bits = 0xffffffffu;
    std::ostringstream duplicate;
    reject([&] { vrca::write_unity_map(duplicate, table, schema, 2, write_value); });
    check(duplicate.str().empty(), "duplicate numeric map keys fail before output");
    schema[4].type = "string";
    schema[5].type = "float";
    for (auto& entry : table.children[0].children) {
        entry.children[0].kind = vrca::ValueKind::string;
        entry.children[0].text = "key: false";
        entry.children[1].kind = vrca::ValueKind::floating;
        entry.children[1].width = 4;
        entry.children[1].bits = std::bit_cast<std::uint32_t>(0.375f);
    }
    std::ostringstream strings;
    vrca::write_unity_map(strings, table, schema, 2, write_value);
    check(strings.str() == "\n  - \"key: false\": 0.375\n  - \"key: false\": 0.375\n",
          "string Unity maps use singleton mappings and retain duplicate entries");
    const auto valid_end = schema[4].end;
    schema[4].end = schema.size();
    reject([&] { vrca::write_unity_map(strings, table, schema, 2, write_value); });
    schema[4].end = valid_end;
    auto other_schema = schema;
    reject([&] { vrca::write_unity_map(strings, table, other_schema, 2, write_value); });
    auto malformed = table;
    malformed.children[0].children[0].children[0].node = nullptr;
    reject([&] { vrca::write_unity_map(strings, malformed, schema, 2, write_value); });
    malformed.children[0].children[0].children.pop_back();
    reject([&] { vrca::write_unity_map(strings, malformed, schema, 2, write_value); });
    table.children[0].children.clear();
    std::ostringstream empty_string;
    vrca::write_unity_map(empty_string, table, schema, 2, write_value);
    check(empty_string.str() == " []\n", "empty string map retains its sequence form");
    schema[4].type = "UInt32";
    std::ostringstream empty_numeric;
    vrca::write_unity_map(empty_numeric, table, schema, 2, write_value);
    check(empty_numeric.str() == " {}\n", "empty numeric map retains its mapping form");
}

void test_builtin_references() {
    vrca::External builtin{"00000000000000000e00000000000000", 0,
                           "Library/unity default resources"};
    check(vrca::unity_builtin_reference(builtin, 10202) ==
              "{fileID: 10202, guid: 0000000000000000e000000000000000, type: 0}",
          "intrinsic resource references preserve the stored object identity");
    builtin.path = "Other/unity default resources";
    check(!vrca::unity_builtin_reference(builtin, 10202),
          "a matching filename cannot establish an intrinsic resource identity");
    builtin.path = "Library/unity default resources";
    builtin.guid[0] = 'a';
    check(!vrca::unity_builtin_reference(builtin, 10202),
          "intrinsic resource names cannot override a different GUID");
}

void test_animation_aliases() {
    check(vrca::unity_crc32("123456789") == 0xcbf43926U, "standard CRC32 check vector");
    check(vrca::unity_crc32_alias(314931956U) == "__VRCA_HASH_ALIAS_pyLg8I",
          "controlled native transform alias is reproduced");
    check(vrca::unity_crc32_alias(4051092426U) == "__VRCA_HASH_ALIAS_MPuaAC",
          "controlled native blend-shape alias is reproduced");
    std::mt19937 random(2022);
    for (unsigned i = 0; i < 34; ++i) {
        const auto hash = i == 0 ? 0U : i == 1 ? 0xffffffffU : static_cast<std::uint32_t>(random());
        const auto alias = vrca::unity_crc32_alias(hash);
        check(alias.starts_with("__VRCA_HASH_ALIAS_") && alias.size() < 64,
              "generated alias is recognizable and bounded");
        check(alias.find_first_not_of(
                  "_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") ==
                  std::string::npos,
              "generated alias is printable and has no path separator or NUL");
        check(vrca::unity_crc32(alias) == hash && vrca::unity_crc32_alias(hash) == alias,
              "alias preserves its requested hash deterministically");
    }

    Fixture fixture;
    auto clip = fixture.clip(false);
    auto& binding =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children.front();
    vrca::AnimationNames names;
    names.paths.emplace(0, "");
    names.properties.emplace(vrca::unity_crc32("Speed"), "Speed");
    member(binding, "path").bits = 314931956U;
    auto recovered = vrca::recover_animation(clip, names);
    check(recovered.curves.size() == 1 && recovered.aliases.size() == 1 &&
              recovered.issues.size() == 1,
          "missing path keeps its curve and explicit original-name issue");
    check(recovered.curves[0].path == "__VRCA_HASH_ALIAS_pyLg8I" &&
              recovered.aliases[0].kind == vrca::AnimationAliasKind::transform_path &&
              recovered.aliases[0].source_hash == 314931956U &&
              recovered.aliases[0].generated_name == recovered.curves[0].path &&
              recovered.curves[0].channels[0][0].value == 0.75f,
          "path alias provenance and recovered channel value are retained");
    names.paths.emplace(314931956U, "RecoveryTarget");
    recovered = vrca::recover_animation(clip, names);
    check(recovered.curves[0].path == "RecoveryTarget" && recovered.aliases.empty() &&
              recovered.issues.empty(),
          "available original paths take precedence over generated aliases");

    member(binding, "typeID").bits = 137;
    member(binding, "customType").bits = 20;
    member(binding, "attribute").bits = 4051092426U;
    recovered = vrca::recover_animation(clip, names);
    check(recovered.curves.size() == 1 && recovered.aliases.size() == 1 &&
              recovered.issues.size() == 1 &&
              recovered.curves[0].attribute == "blendShape.__VRCA_HASH_ALIAS_MPuaAC" &&
              recovered.aliases[0].kind == vrca::AnimationAliasKind::blend_shape &&
              recovered.aliases[0].source_hash == 4051092426U,
          "missing blend-shape name retains the exact source hash and explicit provenance");
    names.blend_shapes.emplace(4051092426U, "ControlledSmile");
    recovered = vrca::recover_animation(clip, names);
    check(recovered.curves[0].attribute == "blendShape.ControlledSmile" &&
              recovered.aliases.empty() && recovered.issues.empty(),
          "available original blend-shape names take precedence over generated aliases");

    names.blend_shapes.clear();
    auto second = binding;
    member(second, "path").bits = vrca::unity_crc32("Other");
    names.paths.emplace(vrca::unity_crc32("Other"), "Other");
    member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings")
        .children.push_back(second);
    auto& constants =
        member(member(member(member(member(*clip.value, "m_MuscleClip"), "m_Clip"), "data"),
                      "m_ConstantClip"),
               "data")
            .children;
    auto value = constants.front();
    value.bits = std::bit_cast<std::uint32_t>(0.5f);
    constants.push_back(value);
    recovered = vrca::recover_animation(clip, names);
    check(recovered.curves.size() == 2 && recovered.aliases.size() == 1 &&
              recovered.issues.size() == 1 && recovered.curves[1].path == "Other" &&
              recovered.curves[1].channels[0][0].value == 0.5f,
          "repeated missing names share provenance while retaining both bindings and values");

    clip = fixture.clip(false);
    auto& unsupported =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children.front();
    member(unsupported, "path").bits = 123U;
    names.properties.clear();
    recovered = vrca::recover_animation(clip, names);
    check(recovered.curves.empty() && recovered.aliases.empty() && recovered.issues.size() == 1,
          "a later unsupported property does not publish an unused path alias");
}

void test_animation_profiles_and_scripts() {
    Fixture fixture;
    vrca::AnimationNames names;
    names.paths.emplace(0, "");
    names.properties.emplace(vrca::unity_crc32("Speed"), "Speed");
    names.properties.emplace(vrca::unity_crc32("weight"), "weight");
    auto legacy = fixture.clip(false);
    auto& legacy_binding =
        member(member(*legacy.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    std::erase_if(legacy_binding.children,
                  [](const Value& value) { return value.node->name == "isIntCurve"; });
    reject([&] { (void)vrca::recover_animation(legacy, names); });
    names.source_engine = "2019.4.31f1";
    check(vrca::recover_animation(legacy, names).curves.size() == 1,
          "legacy binding layout is admitted only with its source profile");
    names.source_engine = "2022.3.22f1";
    reject([&] { (void)vrca::recover_animation(legacy, names); });

    auto empty = fixture.clip(false);
    auto& data = member(member(member(*empty.value, "m_MuscleClip"), "m_Clip"), "data");
    member(member(data, "m_StreamedClip"), "data").children.clear();
    member(member(data, "m_ConstantClip"), "data").children.clear();
    member(member(*empty.value, "m_ClipBindingConstant"), "genericBindings").children.clear();
    const auto no_motion = vrca::recover_animation(empty, names);
    check(no_motion.curves.empty() && no_motion.issues.empty(),
          "empty streamed channel set needs no manufactured terminal frame");
    member(member(data, "m_StreamedClip"), "curveCount").bits = 1;
    reject([&] { (void)vrca::recover_animation(empty, names); });

    auto script_clip = fixture.clip(false);
    auto& binding =
        member(member(*script_clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    member(binding, "typeID").bits = 114;
    member(binding, "customType").bits = 24;
    member(binding, "attribute").bits = vrca::unity_crc32("weight");
    auto& script_id = member(member(binding, "script"), "m_PathID");
    script_id.bits = std::uint64_t(std::int64_t(-7130365));
    script_id.width = 8;
    script_id.unsigned_integer = false;
    const auto recovered = vrca::recover_animation(script_clip, names);
    check(recovered.issues.empty() && recovered.curves.size() == 1 &&
              recovered.curves[0].class_id == 114 && recovered.curves[0].attribute == "weight" &&
              recovered.curves[0].script.path_id == -7130365 &&
              recovered.curves[0].channels[0][0].value == 0.75f,
          "script float curve retains its component identity and samples");
    std::ostringstream missing_writer;
    reject([&] {
        vrca::write_animation_curves(missing_writer, recovered, vrca::AnimationStorage::floating);
    });
    std::ostringstream yaml;
    vrca::write_animation_curves(
        yaml, recovered, vrca::AnimationStorage::floating, [](vrca::PPtr pointer) {
            check(pointer.file_id == 0 && pointer.path_id == -7130365,
                  "animation reference writer receives the source ID");
            return "{fileID: 11500000, guid: " + std::string(32, 'c') + ", type: 3}";
        });
    check(yaml.str().find("classID: 114") != std::string::npos &&
              yaml.str().find("script: {fileID: 11500000, guid: " + std::string(32, 'c')) !=
                  std::string::npos,
          "script curve YAML uses the resolved component reference");
    member(binding, "typeID").bits = 95;
    reject([&] { (void)vrca::recover_animation(script_clip, names); });
    member(binding, "typeID").bits = 114;
    binding.children.push_back(fixture.integer("isSerializeReferenceCurve", 1));
    reject([&] { (void)vrca::recover_animation(script_clip, names); });
}

void test_animation_input_names() {
    Fixture fixture;
    auto clip = fixture.clip(false);
    auto& bindings = member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings");
    member(bindings.children[0], "typeID").bits = 114;
    member(bindings.children[0], "attribute").bits = vrca::unity_crc32("settings.weight");
    auto second = bindings.children[0];
    member(second, "attribute").bits = vrca::unity_crc32("sources.Array.data[0].weight");
    bindings.children.push_back(second);
    auto collider_binding = bindings.children[0];
    member(collider_binding, "typeID").bits = 65;
    member(collider_binding, "attribute").bits = vrca::unity_crc32("m_Center.x");
    bindings.children.push_back(collider_binding);
    vrca::Asset component;
    component.class_id = 114;
    component.value = fixture.object(
        "Base",
        {fixture.object("settings", {fixture.real("weight", 0.25f)}),
         fixture.array("sources", {fixture.object("data", {fixture.real("weight", 0.5f)})})});
    vrca::Asset collider;
    collider.class_id = 65;
    collider.value =
        fixture.object("Base", {fixture.object("m_Center", {fixture.real("x", 0.25f)})});
    vrca::Asset avatar;
    avatar.class_id = 90;
    avatar.value = fixture.object(
        "Base",
        {fixture.array(
            "m_TOS",
            {fixture.object("data", {fixture.integer("first", vrca::unity_crc32("Rig/Probe")),
                                     fixture.text("second", "Rig/Probe")})})});
    vrca::AssetFile file;
    file.file.engine_version = "2022.3.22f1";
    file.assets = {clip, component, avatar, collider};
    const auto names = vrca::collect_animation_names(file);
    check(names.source_engine == file.file.engine_version &&
              names.paths.at(vrca::unity_crc32("Rig/Probe")) == "Rig/Probe",
          "stored Avatar paths and source engine remain available to animation recovery");
    check(names.properties.at(vrca::unity_crc32("settings.weight")) == "settings.weight" &&
              names.properties.at(vrca::unity_crc32("sources.Array.data[0].weight")) ==
                  "sources.Array.data[0].weight",
          "script property names come from existing nested fields and array elements");
    check(!names.properties.contains(vrca::unity_crc32("settings.unknown")),
          "script property collection does not invent absent fields");
    check(names.properties.at(vrca::unity_crc32("m_Center.x")) == "m_Center.x",
          "native component property paths come from matching source class fields");
    file.assets.pop_back();
    const auto stripped = vrca::collect_animation_names(file);
    check(stripped.properties.at(vrca::unity_crc32("m_Center.x")) == "m_Center.x",
          "known BoxCollider bindings remain readable when the component was stripped");
    vrca::Asset mask;
    mask.class_id = 319;
    mask.value = fixture.object(
        "Base", {fixture.array("m_Elements",
                               {fixture.object("data", {fixture.text("m_Path", "Rig/Gaze")})})});
    file.assets.push_back(mask);
    check(vrca::collect_animation_names(file).paths.at(vrca::unity_crc32("Rig/Gaze")) == "Rig/Gaze",
          "stored transform-mask paths remain available independently of hierarchy objects");
}

void test_animation_material_and_constraint_bindings() {
    Fixture fixture;
    auto clip = fixture.clip(false);
    auto& binding =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    member(binding, "typeID").bits = 23;
    member(binding, "customType").bits = 22;
    const auto encoded = (vrca::unity_crc32("_ProbeAmount") & 0x0fffffffU) | 0x80000000U;
    member(binding, "attribute").bits = encoded;
    vrca::Asset material;
    material.class_id = 21;
    material.value = fixture.object(
        "Base", {fixture.object(
                    "m_SavedProperties",
                    {fixture.array("m_Floats",
                                   {fixture.object("data", {fixture.text("first", "_ProbeAmount"),
                                                            fixture.real("second", 0.5f)})}),
                     fixture.array("m_TexEnvs",
                                   {fixture.object("data", {fixture.text("first", "_ProbeTexture"),
                                                            fixture.object("second", {})})})})});
    vrca::AssetFile file;
    file.assets = {clip, material};
    auto names = vrca::collect_animation_names(file);
    auto recovered = vrca::recover_animation(clip, names);
    check(recovered.issues.empty() && recovered.curves.size() == 1 &&
              recovered.curves[0].attribute == "material._ProbeAmount",
          "material binding uses the encoded property hash and a stored property name");
    const auto color = (vrca::unity_crc32("_ProbeAmount") & 0x0fffffffU) | 0x60000000U;
    const auto offset = (vrca::unity_crc32("_ProbeTexture_ST") & 0x0fffffffU) | 0x30000000U;
    member(binding, "attribute").bits = color;
    auto second = binding;
    member(second, "attribute").bits = offset;
    member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings")
        .children.push_back(second);
    file.assets[0] = clip;
    names = vrca::collect_animation_names(file);
    check(names.material_properties.at(color) == "material._ProbeAmount.b" &&
              names.material_properties.at(offset) == "material._ProbeTexture_ST.w" &&
              !names.material_properties.contains(encoded),
          "material components and texture transforms keep their packed domains");
    auto texture_clip = fixture.clip(false);
    auto& texture_binding =
        member(member(*texture_clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    member(texture_binding, "typeID").bits = 23;
    member(texture_binding, "customType").bits = 22;
    const auto texture_transform =
        (vrca::unity_crc32("_ProbeTexture2_ST") & 0x0fffffffU) | 0x30000000U;
    member(texture_binding, "attribute").bits = texture_transform;
    vrca::Asset texture_shader;
    texture_shader.class_id = 48;
    texture_shader.value = fixture.object(
        "Base",
        {fixture.object(
            "m_ParsedForm",
            {fixture.object(
                 "m_PropInfo",
                 {fixture.array("m_Props",
                                {fixture.object("data", {fixture.text("m_Name", "_ProbeTexture2"),
                                                         fixture.integer("m_Type", 4)})})}),
             fixture.array("m_SubShaders")})});
    file.assets = {texture_clip, texture_shader};
    names = vrca::collect_animation_names(file);
    check(names.material_properties.at(texture_transform) == "material._ProbeTexture2_ST.w",
          "texture transform names remain recoverable from shader texture properties alone");
    const auto uniform = (vrca::unity_crc32("_ProbeUniform") & 0x0fffffffU) | 0x10000000U;
    member(texture_binding, "attribute").bits = uniform;
    member(member(*texture_shader.value, "m_ParsedForm"), "m_SubShaders") = fixture.array(
        "m_SubShaders",
        {fixture.object(
            "data",
            {fixture.array(
                "m_Passes",
                {fixture.object(
                    "data", {fixture.array(
                                "m_NameIndices",
                                {fixture.object("data", {fixture.text("first", "_ProbeUniform"),
                                                         fixture.integer("second", 5)})})})})})});
    file.assets = {texture_clip, texture_shader};
    names = vrca::collect_animation_names(file);
    check(names.material_properties.at(uniform) == "material._ProbeUniform.y",
          "shader uniform names need no public material property declaration");

    clip = fixture.clip(false);
    auto& constraint =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    member(constraint, "typeID").bits = 1818360608;
    member(constraint, "customType").bits = 31;
    member(constraint, "attribute").bits = 0xfffffff3U;
    names.paths.emplace(0, "");
    recovered = vrca::recover_animation(clip, names);
    check(recovered.issues.empty() && recovered.curves[0].attribute == "m_Weight",
          "PositionConstraint signed weight selector is preserved");
    member(constraint, "attribute").bits = 28;
    recovered = vrca::recover_animation(clip, names);
    check(recovered.issues.empty() &&
              recovered.curves[0].attribute == "m_Sources.Array.data[1].weight",
          "constraint source selectors use four low property bits");
    member(constraint, "attribute").bits = 29;
    check(!vrca::recover_animation(clip, names).issues.empty(),
          "unimplemented constraint selectors remain explicit failures");
}

void test_animation_object_references() {
    Fixture fixture;
    auto clip = fixture.clip(true);
    auto& muscle = member(*clip.value, "m_MuscleClip");
    auto& data = member(member(muscle, "m_Clip"), "data");
    auto& stream = member(data, "m_StreamedClip");
    auto& count = member(stream, "curveCount");
    count.width = 2;
    count.bits = 0;
    auto discrete = fixture.integer("discreteCurveCount", 1);
    discrete.width = 2;
    stream.children.push_back(discrete);
    auto& words = member(stream, "data").children;
    words.clear();
    const auto word = [&](std::uint32_t bits) { words.push_back(fixture.integer("data", bits)); };
    word(std::bit_cast<std::uint32_t>(-std::numeric_limits<float>::max()));
    word(1);
    for (unsigned i = 0; i < 5; ++i) {
        word(0);
    }
    word(std::bit_cast<std::uint32_t>(std::numeric_limits<float>::infinity()));
    word(0);
    auto& binding_constant = member(*clip.value, "m_ClipBindingConstant");
    auto& binding = member(binding_constant, "genericBindings").children[0];
    member(binding, "typeID").bits = 23;
    member(binding, "customType").bits = 21;
    member(binding, "attribute").bits = 2;
    member(binding, "isPPtrCurve").bits = 1;
    binding_constant.children.push_back(
        fixture.array("pptrCurveMapping", {fixture.pointer("data", 7000421)}));
    vrca::AnimationNames names;
    names.paths.emplace(0, "");
    auto recovered = vrca::recover_animation(clip, names);
    check(recovered.issues.empty() && recovered.curves.size() == 1 &&
              recovered.curves[0].storage == vrca::AnimationStorage::object_reference &&
              recovered.curves[0].attribute == "m_Materials.Array.data[2]" &&
              recovered.curves[0].object_keys.size() == 1 &&
              recovered.curves[0].object_keys[0].time == 0 &&
              recovered.curves[0].object_keys[0].value.path_id == 7000421,
          "initial material reference survives a split discrete stream with no later key");
    std::ostringstream missing;
    reject([&] {
        vrca::write_animation_curves(missing, recovered, vrca::AnimationStorage::object_reference);
    });
    std::ostringstream yaml;
    vrca::write_animation_curves(
        yaml, recovered, vrca::AnimationStorage::object_reference,
        [](vrca::PPtr pointer) { return "{fileID: " + std::to_string(pointer.path_id) + "}"; });
    check(yaml.str().find("value: {fileID: 7000421}") != std::string::npos &&
              yaml.str().find("m_Materials.Array.data[2]") != std::string::npos,
          "object key YAML resolves the original material identity");
    words[6].bits = std::bit_cast<std::uint32_t>(0.5f);
    check(!vrca::recover_animation(clip, names).issues.empty(),
          "fractional object mapping indices cannot silently truncate");
    words[6].bits = std::bit_cast<std::uint32_t>(1.0f);
    check(!vrca::recover_animation(clip, names).issues.empty(),
          "out of range object mapping indices remain failures");
    words[6].bits = 0;
    member(stream, "curveCount").width = 4;
    reject([&] { (void)vrca::recover_animation(clip, names); });
}

void test_animation_nonfinite_segments() {
    Fixture fixture;
    auto clip = fixture.clip(true);
    auto& words =
        member(member(member(member(member(*clip.value, "m_MuscleClip"), "m_Clip"), "data"),
                      "m_StreamedClip"),
               "data")
            .children;
    for (const auto index : {3, 4, 5, 10, 11, 12}) {
        words[index].bits = 0;
    }
    words[6].bits = std::bit_cast<std::uint32_t>(0.125f);
    words[13].bits = 0xffc00000U;
    vrca::AnimationNames names;
    names.paths.emplace(0, "");
    names.properties.emplace(vrca::unity_crc32("Speed"), "Speed");
    const auto recovered = vrca::recover_animation(clip, names);
    const auto& keys = recovered.curves[0].channels[0];
    check(recovered.issues.empty() && keys.size() == 2 &&
              std::bit_cast<std::uint32_t>(keys[1].value) == 0xffc00000U &&
              std::isinf(keys[0].out_slope) && std::isinf(keys[1].in_slope),
          "NaNimation boundaries keep exact payloads and hold the previous constant segment");
    std::ostringstream yaml;
    vrca::write_animation_curves(yaml, recovered, vrca::AnimationStorage::floating);
    check(yaml.str().find("value: -NaN") != std::string::npos,
          "negative canonical NaN uses the verified native parser spelling");
    words[13].bits = 0xffc00001U;
    reject([&] { (void)vrca::recover_animation(clip, names); });
    words[13].bits = 0xffc00000U;
    words[3].bits = std::bit_cast<std::uint32_t>(1.0f);
    reject([&] { (void)vrca::recover_animation(clip, names); });
}

void test_animation() {
    Fixture fixture;
    vrca::AnimationNames names;
    names.paths.emplace(0, "");
    names.properties.emplace(vrca::unity_crc32("Speed"), "Speed");
    auto translation_clip = fixture.clip(false);
    auto& translation =
        member(member(*translation_clip.value, "m_ClipBindingConstant"), "genericBindings")
            .children[0];
    member(translation, "customType").bits = 8;
    for (const auto& [index, expected] :
         std::initializer_list<std::pair<std::uint32_t, std::string_view>>{
             {137, "SpineTDOF.x"},
             {151, "HeadTDOF.z"},
             {187, "LeftHandTDOF.z"},
             {199, "RightHandTDOF.z"}}) {
        member(translation, "attribute").bits = index;
        const auto translation_recovery = vrca::recover_animation(translation_clip, names);
        check(translation_recovery.issues.empty() &&
                  translation_recovery.curves[0].attribute == expected,
              "humanoid translation channels use the native 200-channel table");
    }
    member(translation, "attribute").bits = 200;
    check(!vrca::recover_animation(translation_clip, names).issues.empty(),
          "out of range humanoid channels are not given invented names");
    auto clip = fixture.clip(false);
    auto recovered = vrca::recover_animation(clip, names);
    check(recovered.issues.empty() && recovered.curves.size() == 1, "constant binding recovery");
    const auto& constants = recovered.curves.front().channels.front();
    check(constants.size() == 2 && constants[0].value == 0.75f && constants[1].time == 1,
          "constant channel value and extent");
    auto& empty_dense = member(
        member(member(member(*clip.value, "m_MuscleClip"), "m_Clip"), "data"), "m_DenseClip");
    member(empty_dense, "m_FrameCount").bits = 600000001;
    check(vrca::recover_animation(clip, names).curves.size() == 1,
          "large frame extent with zero dense channels does not allocate samples");
    clip = fixture.clip(true);
    recovered = vrca::recover_animation(clip, names);
    const auto& keys = recovered.curves.front().channels.front();
    check(keys.size() == 2 && keys[0].value == 4 && keys[0].out_slope == 3 && keys[1].value == 10 &&
              keys[1].in_slope == 10,
          "cubic polynomial tangent recovery");
    const auto midpoint = 0.5f * keys[0].value + 0.125f * keys[0].out_slope + 0.5f * keys[1].value -
                          0.125f * keys[1].in_slope;
    check(midpoint == 6.125f, "Hermite curve reproduces native polynomial sample");
    auto native_clip = fixture.clip(true);
    auto& native_words =
        member(member(member(member(member(*native_clip.value, "m_MuscleClip"), "m_Clip"), "data"),
                      "m_StreamedClip"),
               "data");
    native_words.children[0].bits = std::bit_cast<std::uint32_t>(1.0f);
    native_words.children[3].bits = 3334688761u;
    native_words.children[4].bits = 1172987898u;
    native_words.children[5].bits = 0;
    native_words.children[6].bits = 0;
    native_words.children[7].bits = std::bit_cast<std::uint32_t>(1.2f);
    native_words.children[13].bits = std::bit_cast<std::uint32_t>(100.0f);
    member(member(*native_clip.value, "m_MuscleClip"), "m_StopTime").bits =
        std::bit_cast<std::uint32_t>(2.0f);
    recovered = vrca::recover_animation(native_clip, names);
    check(std::bit_cast<std::uint32_t>(recovered.curves.front().channels.front()[1].in_slope) == 0,
          "native cache inversion preserves exact linked zero tangent");
    ++native_words.children[3].bits;
    recovered = vrca::recover_animation(native_clip, names);
    check(recovered.curves.front().channels.front()[1].in_slope != 0,
          "nearby unmatched polynomial does not acquire a guessed zero tangent");
    native_words.children[3].bits = 3300417529u;
    native_words.children[4].bits = 1138163706u;
    native_words.children[5].bits = std::bit_cast<std::uint32_t>(3.0f);
    native_words.children[6].bits = std::bit_cast<std::uint32_t>(4.0f);
    native_words.children[12].bits = std::bit_cast<std::uint32_t>(-2.0f);
    native_words.children[13].bits = std::bit_cast<std::uint32_t>(10.0f);
    recovered = vrca::recover_animation(native_clip, names);
    check(recovered.curves.front().channels.front()[1].in_slope == -2,
          "native cache inversion retains sequential coefficient scaling");
    auto& stream = member(member(member(member(*clip.value, "m_MuscleClip"), "m_Clip"), "data"),
                          "m_StreamedClip");
    member(stream, "data").children.pop_back();
    reject([&] { (void)vrca::recover_animation(clip, names); });
    clip = fixture.clip(true);
    auto& changed_stream = member(
        member(member(member(*clip.value, "m_MuscleClip"), "m_Clip"), "data"), "m_StreamedClip");
    member(changed_stream, "data").children[2].bits = 8;
    reject([&] { (void)vrca::recover_animation(clip, names); });
    clip = fixture.clip(false);
    member(member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children.front(),
           "isIntCurve")
        .bits = 1;
    auto& integer_constant =
        member(member(member(member(member(*clip.value, "m_MuscleClip"), "m_Clip"), "data"),
                      "m_ConstantClip"),
               "data")
            .children[0];
    integer_constant.bits = 3;
    recovered = vrca::recover_animation(clip, names);
    check(recovered.issues.empty() && recovered.curves[0].integer &&
              std::bit_cast<std::uint32_t>(recovered.curves[0].channels[0][0].value) == 3,
          "integer animation constants retain runtime value bits without a numeric cast");
    std::ostringstream integer_yaml;
    vrca::write_animation_curves(integer_yaml, recovered, vrca::AnimationStorage::floating);
    check(integer_yaml.str().find("value: 4.20389539e-45") != std::string::npos &&
              integer_yaml.str().find("flags: 1") != std::string::npos,
          "editable integer curves keep discrete flags and exact finite value bits");
    integer_constant.bits = 16777217;
    recovered = vrca::recover_animation(clip, names);
    check(std::bit_cast<std::uint32_t>(recovered.curves[0].channels[0][0].value) == 16777217,
          "integer payloads do not lose precision through a numeric float conversion");
    integer_constant.bits = 0xffffffffU;
    reject([&] { (void)vrca::recover_animation(clip, names); });
    clip = fixture.clip(false);
    member(member(*clip.value, "m_MuscleClip"), "m_StopTime").bits =
        std::bit_cast<std::uint32_t>(-1.0f);
    reject([&] { (void)vrca::recover_animation(clip, names); });
    names.properties.clear();
    recovered = vrca::recover_animation(fixture.clip(false), names);
    check(recovered.curves.empty() && recovered.issues.size() == 1,
          "unresolved binding remains explicit");
}
void test_controller_comparison() {
    Fixture fixture;
    auto controller = fixture.controller();
    member(*controller.value, "m_StateMachineBehaviours").children = {fixture.pointer("data", 1),
                                                                      fixture.pointer("data", 2)};
    auto& description = member(*controller.value, "m_StateMachineBehaviourVectorDescription");
    member(description, "m_StateMachineBehaviourRanges").children = {fixture.object(
        "data",
        {fixture.object("first", {fixture.integer("m_StateID", vrca::unity_crc32("Layer.Idle")),
                                  fixture.integer("m_LayerIndex", 0)}),
         fixture.object("second",
                        {fixture.integer("m_StartIndex", 0), fixture.integer("m_Count", 2)})})};
    member(description, "m_StateMachineBehaviourIndices").children = {fixture.integer("data", 0),
                                                                      fixture.integer("data", 1)};
    vrca::Asset first;
    first.class_id = 114;
    first.object.path_id = 1;
    first.name = "First";
    vrca::Asset second = first;
    second.object.path_id = 2;
    second.name = "Second";
    vrca::Inventory source;
    source.files.resize(1);
    source.files.front().assets = {controller, first, second};
    controller.object.path_id = 42;
    controller.container_paths = {
        "Assets/Recovered/AnimatorController/Controlled_9100000.controller"};
    member(*controller.value, "m_StateMachineBehaviours").children = {fixture.pointer("data", 20),
                                                                      fixture.pointer("data", 10)};
    auto& rebuilt_indices =
        member(member(*controller.value, "m_StateMachineBehaviourVectorDescription"),
               "m_StateMachineBehaviourIndices");
    rebuilt_indices.children = {fixture.integer("data", 1), fixture.integer("data", 0)};
    first.object.path_id = 10;
    first.container_paths = {"Assets/Recovered/MonoBehaviour/First_1.asset"};
    second.object.path_id = 20;
    second.container_paths = {"Assets/Recovered/MonoBehaviour/Second_2.asset"};
    std::vector<vrca::Inventory> rebuilt(1);
    rebuilt.front().files.resize(1);
    rebuilt.front().files.front().assets = {controller, first, second};
    std::ostringstream report;
    check(!vrca::compare_controller_bundles(report, source, rebuilt),
          "table reordering is reported as a field difference");
    check(report.str().find("\"behaviour_assignments_equal\":true") != std::string::npos,
          "reordered storage preserves the state's ordered behaviour references");
    auto& changed = *rebuilt.front().files.front().assets.front().value;
    member(member(changed, "m_StateMachineBehaviourVectorDescription"),
           "m_StateMachineBehaviourIndices")
        .children[1]
        .bits = 1;
    std::ostringstream negative;
    check(!vrca::compare_controller_bundles(negative, source, rebuilt),
          "changed behaviour must fail comparison");
    check(negative.str().find("\"behaviour_assignments_equal\":false") != std::string::npos,
          "changed behaviour assignment is detected");
    rebuilt.front().files.front().assets.front().container_paths.clear();
    reject([&] { (void)vrca::compare_controller_bundles(negative, source, rebuilt); });
}
void test_animation_comparison() {
    Fixture fixture;
    auto clip = fixture.clip(false);
    clip.object.path_id = -734019;
    clip.name = "Controlled Motion";
    clip.value->children.push_back(fixture.text("m_Name", clip.name));
    clip.value->children.push_back(fixture.real("m_SampleRate", 60));
    auto& source_script =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    member(source_script, "script") = fixture.pointer("script", 8195);
    vrca::Asset script;
    script.class_id = 115;
    script.object.path_id = 8195;
    vrca::Inventory source;
    source.source_hash = std::string(64, 'a');
    source.files.resize(1);
    source.files[0].assets = {clip, script};

    clip.object.path_id = 2791;
    clip.container_paths = {"Assets/Recovered/AnimationClip/Controlled Motion.anim"};
    auto& target_script =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    member(target_script, "script") = fixture.pointer("script", 9158);
    script.object.path_id = 9158;
    script.container_paths = {"Assets/Recovered/MonoScript/Controlled.cs"};
    std::vector<vrca::Inventory> rebuilt(1);
    rebuilt[0].source_hash = std::string(64, 'b');
    rebuilt[0].files.resize(1);
    rebuilt[0].files[0].assets = {clip, script};
    vrca::ProjectIdentities identities;
    identities.source_hash = source.source_hash;
    identities.manifest_hash = std::string(64, 'c');
    identities.paths.emplace("assets/recovered/animationclip/controlled motion.anim",
                             vrca::ProjectAssetIdentity{-734019, 74});
    identities.paths.emplace("assets/recovered/monoscript/controlled.cs",
                             vrca::ProjectAssetIdentity{8195, 115});
    const auto compare = [&](const std::vector<vrca::Inventory>& candidate) {
        std::ostringstream output;
        const bool equal = vrca::compare_animation_bundles(output, source, candidate, identities);
        return std::pair(equal, output.str());
    };
    auto [equal, report] = compare(rebuilt);
    check(equal && report.find("\"animation_fields_equal\":true") != report.npos &&
              report.find(identities.manifest_hash) != report.npos,
          "identical clip fields accept declared local reference relocation");
    auto alias_source = source;
    auto alias_rebuilt = rebuilt;
    auto source_rate = fixture.real("m_SampleRate", 60);
    fixture.nodes.back().type = "float";
    auto rebuilt_rate = fixture.real("m_SampleRate", 60);
    fixture.nodes.back().type = "float32";
    member(*alias_source.files[0].assets[0].value, "m_SampleRate") = source_rate;
    member(*alias_rebuilt[0].files[0].assets[0].value, "m_SampleRate") = rebuilt_rate;
    std::ostringstream alias_report;
    check(vrca::compare_animation_bundles(alias_report, alias_source, alias_rebuilt, identities),
          "scalar type aliases compare by decoded kind, width, signedness and bits");
    member(*alias_rebuilt[0].files[0].assets[0].value, "m_SampleRate").width = 8;
    check(!vrca::compare_animation_bundles(alias_report, alias_source, alias_rebuilt, identities),
          "scalar type aliases cannot hide a changed wire width");
    const auto changed_clip = [&](const std::function<void(Value&)>& change,
                                  std::string_view expected_path) {
        auto changed = rebuilt;
        change(*changed[0].files[0].assets[0].value);
        const auto result = compare(changed);
        check(!result.first && result.second.find(expected_path) != std::string::npos,
              "changed clip field must fail with its field path");
    };
    changed_clip([](Value& value) { member(value, "m_SampleRate").bits ^= 1; }, "m_SampleRate");
    changed_clip(
        [](Value& value) { member(member(value, "m_MuscleClip"), "m_StopTime").bits ^= 1; },
        "m_StopTime");
    changed_clip(
        [](Value& value) {
            auto& dense = member(member(member(member(value, "m_MuscleClip"), "m_Clip"), "data"),
                                 "m_DenseClip");
            member(dense, "m_FrameCount").bits = 1;
            member(dense, "m_SampleArray").children.push_back(member(dense, "m_BeginTime"));
        },
        "m_DenseClip/m_SampleArray");
    changed_clip(
        [](Value& value) {
            member(member(member(value, "m_ClipBindingConstant"), "genericBindings").children[0],
                   "attribute")
                .bits ^= 1;
        },
        "genericBindings/0/attribute");
    changed_clip(
        [](Value& value) {
            member(
                member(
                    member(member(value, "m_ClipBindingConstant"), "genericBindings").children[0],
                    "script"),
                "m_PathID")
                .bits = 0;
        },
        "genericBindings/0/script");
    changed_clip([](Value& value) { member(value, "m_Name").text += " Changed"; }, "m_Name");
    changed_clip(
        [&](Value& value) {
            value.children.insert(value.children.begin(), fixture.integer("newControlledField", 0));
            member(value, "m_SampleRate").bits ^= 1;
        },
        "m_SampleRate");
    changed_clip([](Value& value) { std::swap(value.children.front(), value.children.back()); },
                 "structure field names or ordering differ");
    changed_clip(
        [](Value& value) {
            member(member(value, "m_MuscleClip"), "m_StartTime").bits = 0x80000000U;
        },
        "m_StartTime");
    auto nan_source = source;
    auto nan_rebuilt = rebuilt;
    member(*nan_source.files[0].assets[0].value, "m_SampleRate").bits = 0x7fc00017;
    member(*nan_rebuilt[0].files[0].assets[0].value, "m_SampleRate").bits = 0x7fc00017;
    std::ostringstream nan_report;
    check(vrca::compare_animation_bundles(nan_report, nan_source, nan_rebuilt, identities),
          "identical serialized NaN payloads compare by bits");
    member(*nan_rebuilt[0].files[0].assets[0].value, "m_SampleRate").bits ^= 1;
    check(!vrca::compare_animation_bundles(nan_report, nan_source, nan_rebuilt, identities),
          "changed serialized NaN payload must fail comparison");

    const std::array<std::uint8_t, 3> first_bytes{0, 17, 255};
    const std::array<std::uint8_t, 3> second_bytes{0, 18, 255};
    auto byte_source = source;
    auto byte_rebuilt = rebuilt;
    auto raw = fixture.value("controlledPayload", ValueKind::bytes);
    raw.bytes = first_bytes;
    byte_source.files[0].assets[0].value->children.push_back(raw);
    byte_rebuilt[0].files[0].assets[0].value->children.push_back(raw);
    std::ostringstream byte_report;
    check(vrca::compare_animation_bundles(byte_report, byte_source, byte_rebuilt, identities),
          "identical byte fields pass comparison");
    auto& byte_field = member(*byte_rebuilt[0].files[0].assets[0].value, "controlledPayload");
    byte_field.bytes = second_bytes;
    check(!vrca::compare_animation_bundles(byte_report, byte_source, byte_rebuilt, identities),
          "changed byte fields must fail comparison");
    byte_field.bytes = vrca::ByteView(first_bytes).first(2);
    check(!vrca::compare_animation_bundles(byte_report, byte_source, byte_rebuilt, identities),
          "truncated byte fields must fail comparison");

    auto external_source = source;
    auto external_rebuilt = rebuilt;
    external_source.files[0].file.externals = {{std::string(32, 'e'), 3, "shared/controlled"}};
    external_rebuilt[0].files[0].file.externals = {{std::string(32, 'f'), 3, "shared/other"},
                                                   {std::string(32, 'e'), 3, "shared/controlled"}};
    const auto binding_script = [](Value& value) -> Value& {
        return member(member(member(value, "m_ClipBindingConstant"), "genericBindings").children[0],
                      "script");
    };
    auto& first_pointer = binding_script(*external_source.files[0].assets[0].value);
    member(first_pointer, "m_FileID").bits = 1;
    auto& second_pointer = binding_script(*external_rebuilt[0].files[0].assets[0].value);
    member(second_pointer, "m_FileID").bits = 2;
    member(second_pointer, "m_PathID").bits = 8195;
    std::ostringstream external_report;
    check(vrca::compare_animation_bundles(external_report, external_source, external_rebuilt,
                                          identities),
          "external file table reordering preserves declared reference identity");
    member(second_pointer, "m_FileID").bits = 1;
    check(!vrca::compare_animation_bundles(external_report, external_source, external_rebuilt,
                                           identities),
          "changed external reference must fail comparison");
    member(second_pointer, "m_FileID").bits = 3;
    reject([&] {
        (void)vrca::compare_animation_bundles(external_report, external_source, external_rebuilt,
                                              identities);
    });

    auto missing = rebuilt;
    missing[0].files[0].assets.erase(missing[0].files[0].assets.begin());
    const auto missing_result = compare(missing);
    check(!missing_result.first && missing_result.second.find("clip is missing") != report.npos,
          "missing clips cannot pass comparison");
    auto extra = rebuilt;
    extra[0].files[0].assets.push_back(clip);
    extra[0].files[0].assets.back().object.path_id = 2792;
    extra[0].files[0].assets.back().container_paths.clear();
    check(!compare(extra).first, "additional undeclared clips cannot pass comparison");
    extra[0].files[0].assets.back().container_paths = clip.container_paths;
    reject([&] { (void)compare(extra); });
    auto dangling = rebuilt;
    dangling[0].files[0].assets.pop_back();
    reject([&] { (void)compare(dangling); });
    auto undeclared = rebuilt;
    undeclared[0].files[0].assets[1].container_paths.clear();
    const auto unresolved_result = compare(undeclared);
    check(!unresolved_result.first &&
              unresolved_result.second.find("reference has no declared source identity") !=
                  std::string::npos,
          "unresolved reference identity fails comparison while retaining the clip report");
    identities.source_hash = std::string(64, 'd');
    reject([&] { (void)compare(rebuilt); });
    identities.source_hash = source.source_hash;
    auto incomplete = rebuilt;
    incomplete[0].failed_objects = 1;
    reject([&] { (void)compare(incomplete); });
    reject([&] { (void)compare({}); });
}
struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory() {
        std::random_device random;
        for (unsigned i = 0; i < 100; ++i) {
            path = std::filesystem::temp_directory_path() /
                   ("vrca-publication-test-" + std::to_string(random()));
            if (std::filesystem::create_directory(path)) {
                return;
            }
        }
        throw vrca::Error("cannot create test directory");
    }
    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};
void test_mesh_cache_manifest() {
    Fixture fixture;
    TemporaryDirectory directory;
    vrca::Asset mesh;
    mesh.object.path_id = 42;
    mesh.class_id = 43;
    mesh.value = fixture.object(
        "Mesh",
        {fixture.array(
            "m_BonesAABB",
            {fixture.object(
                "data",
                {fixture.object("m_Min", {fixture.real("x", -0.0f), fixture.real("y", -1.0f),
                                          fixture.real("z", -2.0f)}),
                 fixture.object("m_Max", {fixture.real("x", 1.0f), fixture.real("y", 2.0f),
                                          fixture.real("z", 3.0f)})})})});
    vrca::Inventory inventory;
    inventory.source_hash = std::string(64, 'a');
    inventory.files.emplace_back();
    inventory.files.back().assets.push_back(mesh);
    const auto relative = "Assets/Recovered/Mesh/Controlled.asset";
    std::filesystem::create_directories(directory.path / "Assets/Recovered/Mesh");
    std::ofstream(directory.path / relative) << "controlled mesh source\n";
    const std::vector<vrca::MeshCacheLocation> locations{{42, relative, std::string(32, 'b')}};
    vrca::export_mesh_cache_support(inventory, directory.path, locations);
    const auto bytes = vrca::read_file(directory.path / "Recovery/mesh-caches.json");
    const std::string manifest(bytes.begin(), bytes.end());
    check(manifest.find(
              "\"bits\":[2147483648,3212836864,3221225472,1065353216,1073741824,1077936128]") !=
                  std::string::npos &&
              manifest.find(vrca::sha256(vrca::read_file(directory.path / relative))) !=
                  std::string::npos,
          "mesh cache manifest preserves every original float bit and binds the exported source");
    auto invalid = inventory;
    invalid.files[0].assets[0].value->children[0].children[0].children[0].children[0].width = 8;
    reject([&] { vrca::export_mesh_cache_support(invalid, directory.path, locations); });
    auto duplicate = locations;
    duplicate.push_back(locations[0]);
    reject([&] { vrca::export_mesh_cache_support(inventory, directory.path, duplicate); });
}
void test_animation_cache_manifest() {
    Fixture fixture;
    TemporaryDirectory directory;
    auto clip = fixture.clip(false);
    clip.object.path_id = -3918047;
    member(*clip.value, "m_MuscleClipSize").bits = 8192;
    auto& muscle = member(*clip.value, "m_MuscleClip");
    const auto transform = [&](std::string name, float translation) {
        return fixture.object(
            std::move(name),
            {fixture.object("t", {fixture.real("x", translation), fixture.real("y", -0.0f),
                                  fixture.real("z", 0.3125f)}),
             fixture.object("q", {fixture.real("x", 0.125f), fixture.real("y", -0.25f),
                                  fixture.real("z", 0.375f), fixture.real("w", 0.875f)}),
             fixture.object("s",
                            {fixture.real("x", 1), fixture.real("y", 1), fixture.real("z", 1)})});
    };
    muscle.children.push_back(transform("m_StartX", -1.75f));
    muscle.children.push_back(transform("m_StopX", 2.625f));
    vrca::Inventory inventory;
    inventory.source_hash = std::string(64, '4');
    inventory.files.resize(1);
    inventory.files[0].assets.push_back(clip);
    const std::string path = "Assets/Recovered/AnimationClip/Controlled Cache.anim";
    std::filesystem::create_directories((directory.path / path).parent_path());
    std::ofstream(directory.path / path) << "controlled editable animation\n";
    std::ofstream(directory.path / (path + ".meta")) << "controlled metadata\n";
    const std::vector<vrca::CacheAssetLocation> locations{
        {clip.object.path_id, path, std::string(32, '5')}};
    vrca::export_animation_cache_support(inventory, directory.path, locations);
    reject([&] { vrca::export_animation_cache_support(inventory, directory.path, {}); });
    const auto bytes = vrca::read_file(directory.path / "Recovery/animation-caches.json");
    const std::string manifest(bytes.begin(), bytes.end());
    check(manifest.find("\"range_bits\":[0,1065353216]") != manifest.npos &&
              manifest.find("\"transform_bits\":[3219128320,2147483648,1050673152,") !=
                  manifest.npos &&
              manifest.find(vrca::sha256(vrca::read_file(directory.path / path))) !=
                  manifest.npos &&
              manifest.find(vrca::sha256(vrca::read_file(directory.path / (path + ".meta")))) !=
                  manifest.npos,
          "animation caches preserve signed zero and bind both editable asset and metadata");
    auto changed = inventory;
    member(*changed.files[0].assets[0].value, "m_MuscleClipSize").bits = 0;
    vrca::export_animation_cache_support(changed, directory.path, locations);
    const auto empty_bytes = vrca::read_file(directory.path / "Recovery/animation-caches.json");
    const std::string empty(empty_bytes.begin(), empty_bytes.end());
    check(empty.find("\"uncached_or_legacy_clips\":1,\"clips\":[]") != empty.npos,
          "clips with no original runtime cache remain explicitly counted");
    changed = inventory;
    member(member(member(*changed.files[0].assets[0].value, "m_MuscleClip"), "m_StartX"), "q")
        .children[0]
        .width = 8;
    reject([&] { vrca::export_animation_cache_support(changed, directory.path, locations); });
    auto invalid_locations = locations;
    invalid_locations.push_back(locations[0]);
    reject([&] {
        vrca::export_animation_cache_support(inventory, directory.path, invalid_locations);
    });
    for (const auto invalid_path : {"../outside.anim", "/tmp/outside.anim",
                                    "Assets/Recovered/AnimationClip/../outside.anim"}) {
        invalid_locations = locations;
        invalid_locations[0].path = invalid_path;
        reject([&] {
            vrca::export_animation_cache_support(inventory, directory.path, invalid_locations);
        });
    }
    invalid_locations = locations;
    invalid_locations[0].guid = std::string(32, '0');
    reject([&] {
        vrca::export_animation_cache_support(inventory, directory.path, invalid_locations);
    });
    changed = inventory;
    changed.files.push_back(changed.files[0]);
    reject([&] { vrca::export_animation_cache_support(changed, directory.path, locations); });
    std::filesystem::remove(directory.path / (path + ".meta"));
    reject([&] { vrca::export_animation_cache_support(inventory, directory.path, locations); });
}
void test_prefab_root_names() {
    for (int scenario = 0; scenario < 3; ++scenario) {
        TemporaryDirectory directory;
        Fixture fixture;
        const auto source_path = directory.path / "source.bin";
        std::ofstream(source_path, std::ios::binary) << "controlled prefab source";
        vrca::Bundle bundle;
        vrca::Inventory inventory;
        inventory.source_hash = vrca::sha256(vrca::read_file(source_path));
        vrca::AssetFile file;
        file.member_path = "CAB-controlled";
        file.file.schemas.resize(1);
        const std::array<std::string, 2> names =
            scenario == 0   ? std::array<std::string, 2>{"Original Avatar", "WorldOrigin"}
            : scenario == 1 ? std::array<std::string, 2>{"Shared Root", "Shared Root"}
                            : std::array<std::string, 2>{"../unsafe", "WorldOrigin"};
        for (int index = 0; index < 2; ++index) {
            vrca::Asset asset;
            asset.class_id = 1;
            asset.class_name = "GameObject";
            asset.name = names[index];
            asset.object.path_id = 10 + index;
            asset.root_game_object = asset.object.path_id;
            asset.object.type_index = 0;
            if (index == 0) {
                asset.container_paths.push_back("assets/avatar.prefab");
            }
            asset.value = fixture.object("Base", {fixture.text("m_Name", asset.name),
                                                  fixture.integer("m_Tag", 0),
                                                  fixture.integer("m_IsActive", 1)});
            file.assets.push_back(std::move(asset));
        }
        inventory.files.push_back(std::move(file));
        const auto project = directory.path / "project";
        vrca::export_project(bundle, inventory, project, {}, {}, source_path);
        std::vector<std::filesystem::path> prefabs;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(project)) {
            if (entry.path().extension() == ".prefab") {
                prefabs.push_back(entry.path());
            }
        }
        check(prefabs.size() == 2 && prefabs[0].parent_path() != prefabs[1].parent_path(),
              "separate root identities cannot collide when their names match");
        if (scenario < 2) {
            std::multiset<std::string> filenames;
            for (const auto& path : prefabs) {
                filenames.insert(path.stem().string());
            }
            check(filenames == std::multiset<std::string>(names.begin(), names.end()),
                  "prefab filenames preserve container and auxiliary root names");
        }
        const auto report_bytes = vrca::read_file(project / "Recovery/conversion.json");
        const std::string report(report_bytes.begin(), report_bytes.end());
        check(report.find("\"prefabs\":[") != std::string::npos &&
                  report.find("\"source_id\":10") != std::string::npos &&
                  report.find("\"source_id\":11") != std::string::npos,
              "conversion reports both source identities and generated prefab paths");
        check((report.find("\"name_matches_filename\":false") != std::string::npos) ==
                  (scenario == 2),
              "nonportable root spelling is reported instead of claiming name preservation");
        if (scenario == 1) {
            const auto preserved = directory.path / "preserved";
            vrca::export_project(bundle, inventory, preserved, {}, {}, source_path, {}, {true});
            check(std::filesystem::exists(preserved /
                                          "Assets/Recovered/Prefabs/10/Shared Root.prefab") &&
                      std::filesystem::exists(preserved /
                                              "Assets/Recovered/Prefabs/11/Shared Root.prefab"),
                  "preserve-name-ids retains distinct original ID folders and root names");
        }
    }
}

void test_project_audio_resources() {
    TemporaryDirectory directory;
    Fixture fixture;
    const auto source_path = directory.path / "source.bin";
    std::ofstream(source_path, std::ios::binary) << "controlled audio source";
    vrca::Bundle bundle;
    bundle.payload = {9, 1, 2, 3, 8};
    bundle.members.push_back({"controlled.resource", 0, 5, 0});
    vrca::Inventory inventory;
    inventory.source_hash = vrca::sha256(vrca::read_file(source_path));
    vrca::AssetFile file;
    file.member_path = "CAB-controlled";
    file.file.engine_version = "2022.3.22f1";
    file.file.schemas.resize(1);
    for (std::int64_t id = 44; id < 46; ++id) {
        vrca::Asset clip;
        clip.class_id = 83;
        clip.class_name = "AudioClip";
        clip.name = "ControlledTone" + std::to_string(id);
        clip.object.path_id = id;
        clip.value = fixture.object(
            "Base", {fixture.text("m_Name", clip.name), fixture.integer("m_CompressionFormat", 1),
                     fixture.object(
                         "m_Resource",
                         {fixture.text("m_Source", "archive:/CAB-controlled/controlled.resource"),
                          fixture.integer("m_Offset", 1), fixture.integer("m_Size", 3)})});
        file.assets.push_back(std::move(clip));
    }
    inventory.files.push_back(std::move(file));
    const auto project = directory.path / "project";
    vrca::export_project(bundle, inventory, project, {}, {}, source_path);
    const vrca::Bytes expected{1, 2, 3};
    const auto path = "Assets/Recovered/AudioData/" + vrca::sha256(expected) + ".resource";
    check(vrca::read_file(project / path) == expected &&
              bundle.payload == vrca::Bytes({9, 1, 2, 3, 8}),
          "audio export preserves exact encoded bytes and the source bundle");
    check(std::distance(std::filesystem::directory_iterator(project / "Assets/Recovered/AudioData"),
                        std::filesystem::directory_iterator{}) == 2,
          "identical audio ranges share one resource and one metadata file");
    const auto yaml_bytes =
        vrca::read_file(project / "Assets/Recovered/AudioClip/ControlledTone44.asset");
    const std::string yaml(yaml_bytes.begin(), yaml_bytes.end());
    check(yaml.find(path) != yaml.npos && yaml.find("m_Offset: 0") != yaml.npos &&
              yaml.find("m_Size: 3") != yaml.npos &&
              yaml.find("m_CompressionFormat: 1") != yaml.npos &&
              yaml.find("archive:/") == yaml.npos,
          "AudioClip retains its format and references its copied resource from offset zero");
    const auto receipt_bytes = vrca::read_file(project / "Recovery/audio.json");
    const std::string receipt(receipt_bytes.begin(), receipt_bytes.end());
    check(receipt.find("\"offset\":1") != receipt.npos && receipt.find(path) != receipt.npos &&
              receipt.find("\"path_id\":45") != receipt.npos,
          "audio evidence records both original ranges and their exported identity");
    member(member(*inventory.files[0].assets[0].value, "m_Resource"), "m_Size").bits = 9;
    const auto invalid = directory.path / "invalid";
    reject([&] { vrca::export_project(bundle, inventory, invalid, {}, {}, source_path); });
    check(!std::filesystem::exists(invalid), "invalid audio range prevents project publication");
}

void test_name_reference_inputs() {
    TemporaryDirectory directory;
    const std::string source =
        "%YAML 1.1\n--- !u!1107 &58\nAnimatorStateMachine:\n  m_Name: \"Vacant \\\"Room\\\"\"\n"
        "--- !u!1102 &59\nAnimatorState:\n  m_Name: NotAMachine\n"
        "--- !u!1107 &60\nAnimatorStateMachine:\n  m_Name: 'Pilot''s Room'\n";
    const std::string shader = "float4 _ControlledVector_ST; float _UnusedAmount;\n";
    std::ofstream(directory.path / "Controlled.controller") << source;
    std::ofstream(directory.path / "Controlled.hlsl") << shader;
    std::ofstream(directory.path / "Controlled.shader")
        << "Shader \"Controlled/Reference\" { Properties { "
           "_ControlledTexture (\"Texture\", 2D) = \"white\" {} } SubShader {} }\n";
    const auto references = vrca::read_name_references({directory.path});
    check(references.files.size() == 3 && references.controller_names.contains("Vacant \"Room\"") &&
              references.controller_names.contains("Pilot's Room") &&
              !references.controller_names.contains("NotAMachine"),
          "controller references retain scalar spelling and distinguish machine documents");
    check(references.files[0].sha256 == vrca::sha256(vrca::Bytes(source.begin(), source.end())) &&
              references.files[0].input_sha256.size() == 64 &&
              references.shader_identifiers.at("_ControlledVector_ST").contains(1),
          "reference candidates bind to exact source files and snapshot hashes");
    check(references.texture_transforms.at("_ControlledTexture_ST").contains(2) &&
              !references.shader_identifiers.contains("_ControlledTexture_ST"),
          "implicit texture transforms have distinct declaration-based provenance");
    Fixture fixture;
    auto clip = fixture.clip(false);
    auto& binding =
        member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children[0];
    const auto hash = vrca::unity_crc32("_ControlledVector_ST");
    const auto attribute = (hash & 0x0fffffffU) | 0x20000000U;
    member(binding, "customType").bits = 22;
    member(binding, "typeID").bits = 23;
    member(binding, "attribute").bits = attribute;
    vrca::AssetFile file;
    file.assets.push_back(clip);
    check(vrca::collect_animation_names(file).material_properties.empty(),
          "absent material names remain unresolved without source references");
    const auto names = vrca::collect_animation_names(file, &references);
    check(names.material_properties.at(attribute) == "material._ControlledVector_ST.z" &&
              names.referenced_material_properties.at(attribute) ==
                  "material._ControlledVector_ST.z" &&
              names.material_properties.size() == 1,
          "source identifiers resolve only requested packed material hashes and retain provenance");
    auto ambiguous = references;
    ambiguous.shader_identifiers.emplace(vrca::unity_crc32_alias(hash), std::set<std::size_t>{1});
    reject([&] { (void)vrca::collect_animation_names(file, &ambiguous); });
    for (const auto invalid : {"\"bad\\u0041\"", "\"unterminated", "|"}) {
        std::ofstream(directory.path / "Controlled.controller")
            << "--- !u!1107 &58\nAnimatorStateMachine:\n  m_Name: " << invalid << '\n';
        reject([&] { (void)vrca::read_name_references({directory.path}); });
    }
    std::ofstream(directory.path / "Controlled.controller")
        << "--- !u!1107 &58\nAnimatorStateMachine:\n  m_Name: " << std::string(4097, 'a') << '\n';
    reject([&] { (void)vrca::read_name_references({directory.path}); });
}

void test_project_names() {
    const std::string suffix = "$7b6373a1-efa1-4676-b58a-a915c7af125e";
    for (const auto& [source, target] : std::vector<std::pair<std::string, std::string>>{
             {"AccessoryAnchor" + suffix, "AccessoryAnchor"},
             {"Generated accessory mesh_5289819407948723294", "Generated accessory mesh"},
             {"Mesh_-892074322861", "Mesh"},
             {"FT_9523f51ec68370890df4a0c8824ffc8b", "FT"},
             {"prefab-id-v1_avtr_6f89d135-96be-4e5a-bb53-6b57751c38e1_5423601179",
              "Recovered Avatar"},
             {"Joint.008", "Joint.008"},
             {"Surface1", "Surface1"},
             {"Feature2Weight_True_2", "Feature2Weight_True_2"},
             {"Root$7b6373a1-efa1-4676-b58a-a915c7af125z",
              "Root$7b6373a1-efa1-4676-b58a-a915c7af125z"}}) {
        check(vrca::clean_object_name(source) == target, "presentation suffix cleanup");
    }
    check(vrca::project_file_stem("CON.txt") == "_CON.txt", "Windows reserved file name");
    check(vrca::project_file_stem("../unsafe/") == ".._unsafe_", "nonportable file characters");
    check(vrca::project_file_stem(std::string(79, 'a') + "»").size() == 79,
          "UTF-8 sequence is never split at filename length limit");
    reject([&] { (void)vrca::project_file_stem(std::string("bad\xff", 4)); });

    Fixture fixture;
    vrca::AssetFile file;
    const auto object = [&](int id, std::string name, std::string path) {
        vrca::Asset asset;
        asset.class_id = 1;
        asset.object.path_id = id;
        asset.name = std::move(name);
        asset.hierarchy_path = std::move(path);
        asset.value = fixture.object("Base", {fixture.text("m_Name", asset.name)});
        return asset;
    };
    file.assets.push_back(object(1, "Root", "Root"));
    file.assets.push_back(object(2, "AccessoryAnchor" + suffix, "Root/AccessoryAnchor" + suffix));
    file.assets.push_back(object(3, "AccessoryAnchor", "Root/AccessoryAnchor"));
    file.assets.push_back(object(4, "Tip", "Root/AccessoryAnchor" + suffix + "/Tip"));
    auto clip = fixture.clip(false);
    clip.object.path_id = 5;
    clip.name = "Clip_123456789";
    clip.value->children.push_back(fixture.object(
        "binding", {fixture.integer("path", vrca::unity_crc32("AccessoryAnchor" + suffix)),
                    fixture.text("name", "Feature91/FunctionalParameter"),
                    fixture.text("path", "AccessoryAnchor" + suffix + "/Tip")}));
    file.assets.push_back(clip);
    vrca::Asset avatar;
    avatar.class_id = 90;
    avatar.object.path_id = 6;
    avatar.name = "Avatar";
    const auto old_path_hash = vrca::unity_crc32("AccessoryAnchor" + suffix);
    avatar.value = fixture.object(
        "Base",
        {fixture.array("m_TOS", {fixture.object(
                                    "data", {fixture.integer("first", old_path_hash),
                                             fixture.text("second", "AccessoryAnchor" + suffix)})}),
         fixture.array("m_ID", {fixture.integer("data", old_path_hash)}),
         fixture.array("m_SkeletonNameIDArray", {fixture.integer("data", old_path_hash)}),
         fixture.object("m_HumanDescription",
                        {fixture.text("m_BoneName", "AccessoryAnchor" + suffix)})});
    file.assets.push_back(avatar);
    vrca::Asset mesh;
    mesh.class_id = 43;
    mesh.object.path_id = 7;
    mesh.name = "Mesh";
    mesh.value = fixture.object(
        "Base", {fixture.array("m_BoneNameHashes", {fixture.integer("data", old_path_hash)}),
                 fixture.integer("m_RootBoneNameHash", old_path_hash),
                 fixture.text("blendShapeName", "AccessoryAnchor" + suffix)});
    file.assets.push_back(mesh);
    const auto names = vrca::plan_project_names(file, {});
    check(names.objects.at(2) == "AccessoryAnchor (2)" && names.objects.at(3) == "AccessoryAnchor",
          "cleanup-created sibling collisions preserve existing sibling names");
    check(names.paths.at("AccessoryAnchor" + suffix + "/Tip") == "AccessoryAnchor (2)/Tip",
          "descendant paths follow renamed parents");
    const auto renamed = vrca::apply_project_names(clip, names);
    const auto* binding = renamed.value->find("binding");
    check(
        renamed.name == "Clip" &&
            binding->children[0].bits == vrca::unity_crc32("AccessoryAnchor (2)") &&
            binding->children[1].text == "Feature91/FunctionalParameter" &&
            binding->children[2].text == "AccessoryAnchor (2)/Tip",
        "serialized clip path hashes and string paths change together without touching parameters");
    check(clip.name == "Clip_123456789" &&
              clip.value->find("binding")->children[2].text == "AccessoryAnchor" + suffix + "/Tip",
          "name planning and application preserve original inventory evidence");
    const auto renamed_avatar = vrca::apply_project_names(avatar, names);
    const auto renamed_mesh = vrca::apply_project_names(mesh, names);
    const auto new_hash = vrca::unity_crc32("AccessoryAnchor (2)");
    check(
        renamed_avatar.value->find("m_TOS")->children[0].children[0].bits == new_hash &&
            renamed_avatar.value->find("m_TOS")->children[0].children[1].text ==
                "AccessoryAnchor (2)" &&
            renamed_avatar.value->find("m_ID")->children[0].bits == new_hash &&
            renamed_avatar.value->find("m_SkeletonNameIDArray")->children[0].bits == new_hash &&
            renamed_avatar.value->find("m_HumanDescription")->find("m_BoneName")->text ==
                "AccessoryAnchor (2)" &&
            renamed_mesh.value->find("m_BoneNameHashes")->children[0].bits == new_hash &&
            renamed_mesh.value->find("m_RootBoneNameHash")->bits == new_hash &&
            renamed_mesh.value->find("blendShapeName")->text == "AccessoryAnchor" + suffix,
        "Avatar path and name hashes follow hierarchy cleanup while shape identifiers stay intact");
    const auto intact = vrca::plan_project_names(file, {true});
    check(intact.objects.at(2) == file.assets[1].name &&
              intact.paths.at("AccessoryAnchor" + suffix) == "AccessoryAnchor" + suffix &&
              vrca::apply_project_names(clip, intact).name == clip.name,
          "preserve-name-ids keeps original names and bindings");
}

void test_nested_animator_paths() {
    Fixture fixture;
    vrca::AssetFile file;
    const std::string suffix = "_4938591076";
    const auto object = [&](std::int64_t id, std::string name, std::string path) {
        vrca::Asset asset;
        asset.class_id = 1;
        asset.object.path_id = id;
        asset.root_game_object = 531;
        asset.name = std::move(name);
        asset.hierarchy_path = std::move(path);
        asset.value = fixture.object("Base", {fixture.text("m_Name", asset.name)});
        return asset;
    };
    const auto animator = [&](std::uint32_t id, std::uint32_t owner) {
        vrca::Asset asset;
        asset.class_id = 95;
        asset.object.path_id = id;
        asset.value = fixture.object("Base", {fixture.pointer("m_GameObject", owner)});
        return asset;
    };
    file.assets.push_back(object(531, "Origin", "Origin"));
    file.assets.push_back(object(697, "Satellite" + suffix, "Origin/Satellite" + suffix));
    file.assets.push_back(
        object(811, "Probe" + suffix, "Origin/Satellite" + suffix + "/Probe" + suffix));
    file.assets.push_back(object(812, "Probe", "Origin/Satellite_Shadow/Probe"));
    file.assets.push_back(animator(902, 697));
    file.assets.push_back(animator(903, 697));
    const auto paths = vrca::animator_relative_paths(file);
    check(paths.size() == 1 && paths[0].relative_path == "Probe" + suffix,
          "nested Animator scopes use descendant boundaries and deduplicate hosts");
    const auto names = vrca::collect_animation_names(file);
    const auto source_hash = vrca::unity_crc32("Probe" + suffix);
    check(names.paths.at(source_hash) == "Probe" + suffix &&
              !names.paths.contains(vrca::unity_crc32("Probe")),
          "animation input names include actual Animator-relative paths");
    // This sibling only exercises the host-prefix boundary and needs its own parent
    // before name planning, which validates the complete exported hierarchy.
    file.assets.push_back(object(813, "Satellite_Shadow", "Origin/Satellite_Shadow"));
    const auto planned = vrca::plan_project_names(file, {});
    check(planned.paths.at("Probe" + suffix) == "Probe" &&
              planned.path_hashes.at(source_hash) == vrca::unity_crc32("Probe") &&
              planned.paths.at("Satellite" + suffix + "/Probe" + suffix) == "Satellite/Probe",
          "nested and prefab-root animation paths follow identical object renames");
    auto clip = fixture.clip(false);
    clip.object.path_id = 982;
    member(member(member(*clip.value, "m_ClipBindingConstant"), "genericBindings").children[0],
           "path")
        .bits = source_hash;
    file.assets.push_back(clip);
    auto renamed = vrca::apply_project_names(clip, vrca::plan_project_names(file, {}));
    check(
        member(
            member(member(*renamed.value, "m_ClipBindingConstant"), "genericBindings").children[0],
            "path")
                .bits == vrca::unity_crc32("Probe"),
        "nested clip CRC32 follows the exported relative hierarchy");
    const auto intact = vrca::plan_project_names(file, {true});
    check(intact.paths.at("Probe" + suffix) == "Probe" + suffix &&
              intact.path_hashes.at(source_hash) == source_hash,
          "preserve-name-ids retains nested Animator binding identities");
    auto broken = file;
    member(member(*broken.assets[4].value, "m_GameObject"), "m_FileID").bits = 1;
    reject([&] { (void)vrca::collect_animation_names(broken); });
    reject([&] { (void)vrca::plan_project_names(broken, {}); });
    file.assets.push_back(object(711, "Second", "Origin/Second"));
    file.assets.push_back(object(712, "Probe" + suffix, "Origin/Second/Probe" + suffix));
    file.assets.push_back(object(713, "Probe", "Origin/Second/Probe"));
    file.assets.push_back(animator(914, 711));
    reject([&] { (void)vrca::plan_project_names(file, {}); });
    check(vrca::plan_project_names(file, {true}).paths.at("Probe" + suffix) == "Probe" + suffix,
          "ambiguous scoped renames reject while intact source paths remain representable");
}

void test_project_identities() {
    TemporaryDirectory directory;
    const auto manifest = directory.path / "identities.tsv";
    const auto hash = std::string(64, 'a');
    const auto header = "vrca.asset-identities\t1\nsource_sha256\t" + hash + '\n';
    const auto write = [&](const std::string& text) {
        std::ofstream(manifest, std::ios::binary) << text;
    };
    write(header + "-42\t48\tAssets/Recovered/Shader/Readable.shader\n");
    const auto identities = vrca::read_project_identities(manifest, hash);
    vrca::Asset asset;
    asset.class_id = 48;
    asset.container_paths = {"assets/recovered/shader/readable.shader"};
    check(vrca::project_asset_identity(asset, identities) == -42 &&
              identities.manifest_hash == vrca::sha256(vrca::read_file(manifest)),
          "explicit identity manifest resolves lowercased readable bundle paths");
    asset.class_id = 21;
    reject([&] { (void)vrca::project_asset_identity(asset, identities); });
    reject([&] { (void)vrca::read_project_identities(manifest, std::string(64, 'b')); });
    for (const auto& invalid :
         {"-42\t48\tAssets/../escape.shader\n", "-42\t48\t/absolute.shader\n",
          "0\t48\tAssets/Null.shader\n", "-42\t48\tAssets/A.shader\n-42\t48\tAssets/B.shader\n",
          "-42\t48\tAssets/A.shader\n-43\t48\tAssets/a.shader\n",
          "-42\t48\tAssets/A.shader\textra\n"}) {
        write(header + invalid);
        reject([&] { (void)vrca::read_project_identities(manifest, hash); });
    }
    write(header);
    reject([&] { (void)vrca::read_project_identities(manifest, hash); });
}

void test_project_shader_policy() {
    TemporaryDirectory directory;
    Fixture fixture;
    const vrca::Bytes payload{0, 255, 10, 13, 34, 92, 66};
    vrca::AssetFile file;
    file.member_path = "CAB-controlled";
    file.file.bytes = payload;
    file.file.schemas.resize(1);
    auto property = fixture.object(
        "data", {fixture.text("m_Name", "_Amount"), fixture.text("m_Description", "Amount"),
                 fixture.integer("m_Type", 3), fixture.integer("m_Flags", 16),
                 fixture.array("m_Attributes", {fixture.text("data", "CustomDrawer(7)")}),
                 fixture.real("m_DefValue[0]", -0.0f), fixture.real("m_DefValue[1]", -1.0f),
                 fixture.real("m_DefValue[2]", 1.0f), fixture.real("m_DefValue[3]", 0.0f)});
    vrca::Asset shader;
    shader.class_id = 48;
    shader.class_name = "Shader";
    shader.object.path_id = -42;
    shader.object.size = payload.size();
    auto keyword_flags = fixture.value("m_KeywordFlags", ValueKind::bytes);
    shader.value = fixture.object(
        "Base",
        {fixture.object("m_ParsedForm",
                        {fixture.text("m_Name", "Controlled/Original"),
                         fixture.object("m_PropInfo", {fixture.array("m_Props", {property})}),
                         fixture.array("m_SubShaders"), fixture.array("m_KeywordNames"),
                         keyword_flags, fixture.text("m_CustomEditorName", "Original.Editor"),
                         fixture.text("m_FallbackName", "Original/Fallback"),
                         fixture.text("hostile", "*/\nShader \"Injected\" {}\\")})});
    const auto hash = vrca::sha256(payload);
    check(vrca::compare_shader_properties(shader, shader).empty(),
          "unchanged shader property metadata is exact");
    auto changed_property = shader;
    auto& changed_default = member(
        member(member(member(*changed_property.value, "m_ParsedForm"), "m_PropInfo"), "m_Props")
            .children.front(),
        "m_DefValue[0]");
    changed_default.bits = 0;
    check(vrca::compare_shader_properties(shader, changed_property).size() == 1,
          "shader property comparison detects a negative-zero bit change");
    const std::string supplied =
        "// licensed source\nShader \"Controlled/Original\" { Properties { "
        "_Wrong (\"Wrong\", Float) = 7 }\nSubShader { Pass {\n"
        "HLSLPROGRAM\nfloat4 unchanged() { return 1; }\nENDHLSL\n} } }";
    const auto restored_properties = vrca::restore_shader_properties(supplied, shader);
    check(restored_properties.find(
              "[HDR] [CustomDrawer(7)] _Amount (\"Amount\", Range(-1,1)) = -0") !=
                  std::string::npos &&
              restored_properties.substr(restored_properties.find("\nSubShader")) ==
                  supplied.substr(supplied.find("\nSubShader")) &&
              restored_properties.starts_with("// licensed source\n"),
          "property reconstruction preserves attributes, defaults, licensed prefix and shader "
          "programs");
    const auto identity_source = vrca::restore_shader_identity(
        "// license\nShader \"Old/Quoted\\\"Name\" { Properties {}\nSubShader { Pass {} } }",
        shader);
    const auto identity = vrca::inspect_shader_source(identity_source);
    check(identity && identity->name == "Controlled/Original" &&
              identity_source.ends_with("\nSubShader { Pass {} } }") &&
              identity_source.starts_with("// license\n"),
          "identity restoration replaces the quoted token while preserving programs");
    auto hostile_attribute = shader;
    member(member(member(member(*hostile_attribute.value, "m_ParsedForm"), "m_PropInfo"), "m_Props")
               .children.front(),
           "m_Attributes")
        .children.front()
        .text = "Drawer] HLSLPROGRAM";
    reject([&] { (void)vrca::restore_shader_properties(supplied, hostile_attribute); });
    auto result = vrca::recover_project_shader(file, shader, hash);
    check(!result.byte_exact &&
              result.source.find("Shader \"Controlled/Original\" {") != std::string::npos,
          "unverified shaders are named dummies");
    check(result.source.find("[HDR] _Amount (\"Amount\", Range(-1,1)) = -0") != std::string::npos,
          "dummy properties preserve flags, limits and negative zero defaults");
    check(result.source.find("CustomDrawer(7)") != std::string::npos &&
              result.source.find("Original.Editor") != std::string::npos &&
              result.source.find("Original/Fallback") != std::string::npos &&
              result.source.find("float32 bits=2147483648") != std::string::npos,
          "dummy metadata retains custom settings and exact float bits");
    check(result.source.find("\n// 00ff0a0d225c42\n") != std::string::npos &&
              result.source.find("\nShader \"Injected\"") == std::string::npos,
          "all original bytes survive while hostile comments cannot emit declarations");
    auto small_limits = shader;
    auto& small_property =
        member(member(member(*small_limits.value, "m_ParsedForm"), "m_PropInfo"), "m_Props")
            .children.front();
    member(small_property, "m_DefValue[1]").bits = std::bit_cast<std::uint32_t>(0.0001f);
    result = vrca::recover_project_shader(file, small_limits, hash);
    check(result.source.find("Range(0.0001,1)") != std::string::npos,
          "small ShaderLab range limits never use rejected exponent notation");
    member(small_property, "m_DefValue[0]").bits = 1;
    result = vrca::recover_project_shader(file, small_limits, hash);
    const auto start =
        result.source.find("Range(0.0001,1)) = ") + std::string_view("Range(0.0001,1)) = ").size();
    const auto end = result.source.find('\n', start);
    const auto tiny = result.source.substr(start, end - start);
    check(tiny.find_first_of("eE") == std::string::npos &&
              std::bit_cast<std::uint32_t>(std::strtof(tiny.c_str(), nullptr)) == 1,
          "fixed property notation preserves subnormal float bits");
    auto multiline = shader;
    auto& multiline_property =
        member(member(member(*multiline.value, "m_ParsedForm"), "m_PropInfo"), "m_Props")
            .children.front();
    member(multiline_property, "m_Description").text = "First\r\n\tSecond";
    const std::string generated =
        "Shader \"Control\" {\n    Properties\n    {\n        _Amount "
        "(\"First\\r\\n\\tSecond\", Float) = 0\n    }\n    SubShader { Pass { HLSLPROGRAM\n"
        "float4 unchanged() { return 1; }\nENDHLSL } }\n}";
    const auto restored = vrca::restore_shaderlab_descriptions(generated, multiline);
    check(restored.find("_Amount (\"First\r\n\tSecond\", Float)") != std::string::npos &&
              restored.substr(restored.find("    SubShader")) ==
                  generated.substr(generated.find("    SubShader")),
          "description recovery preserves literal line endings and leaves HLSL unchanged");
    result = vrca::recover_project_shader(file, multiline, hash);
    check(result.source.find("_Amount (\"First\r\n\tSecond\", Range") != std::string::npos,
          "dummy descriptions preserve literal line endings too");
    check(vrca::shaderlab_string("a\"b\\c") == "\"a\\\"b\\\\c\"",
          "quoted ShaderLab strings cannot escape their delimiters");
    reject([&] { (void)vrca::shaderlab_string(std::string(1, '\0')); });
    reject(
        [&] { (void)vrca::restore_shaderlab_descriptions("missing property block", multiline); });
    auto invalid = shader;
    invalid.object.offset = payload.size();
    reject([&] { (void)vrca::recover_project_shader(file, invalid, hash); });
    auto hostile_property = shader;
    auto& original_property =
        member(member(member(*hostile_property.value, "m_ParsedForm"), "m_PropInfo"), "m_Props")
            .children.front();
    member(original_property, "m_Name").text = "_Bad) {} Shader \"Injected\"";
    result = vrca::recover_project_shader(file, hostile_property, hash);
    check(result.source.find("property name cannot be expressed") != std::string::npos &&
              result.source.find("\n        _Bad") == std::string::npos,
          "unsupported property identifiers stay in metadata");
    vrca::ShaderBuildEvidence evidence;
    result = vrca::recover_project_shader(file, shader, hash, &evidence);
    check(!result.byte_exact && result.diagnostic.find("absent") != std::string::npos,
          "incomplete compiler ledgers cannot promote any shader");

    const auto source_path = directory.path / "source.bin";
    std::ofstream source(source_path, std::ios::binary);
    source.write(reinterpret_cast<const char*>(payload.data()), std::streamsize(payload.size()));
    source.close();
    vrca::Inventory inventory;
    inventory.source_hash = hash;
    file.assets.push_back(shader);
    inventory.files.push_back(file);
    const auto project = directory.path / "project";
    vrca::export_project({}, inventory, project, {}, {}, source_path);
    const auto empty_editing_bytes = vrca::read_file(project / "Recovery/shader-editing.json");
    const std::string empty_editing(empty_editing_bytes.begin(), empty_editing_bytes.end());
    check(empty_editing.find("\"shaders\":[]") != std::string::npos &&
              std::filesystem::is_regular_file(project / "Assets/Editor/VrcaShaderEditing.cs"),
          "unverified shader sources cannot establish editing metadata templates");
    const auto library_path = directory.path / "source-library";
    std::filesystem::create_directory(library_path);
    std::ofstream(library_path / "Main.shader")
        << "Shader \"Controlled/Original\" { Properties {} SubShader {} }\n";
    std::ofstream(library_path / "Main.shader.meta")
        << "fileFormatVersion: 2\nguid: " << std::string(32, 'c') << '\n';
    const auto migration = library_path / "Assets/lilToon/Editor/lilStartup.cs";
    std::filesystem::create_directories(migration.parent_path());
    std::ofstream(migration) << "internal static void MigrateMaterial(Material material)\r\n"
                                "{\r\n    OriginalMigration(material);\r\n}\r\n";
    const auto source_before = vrca::read_shader_input(library_path).source_hash;
    const auto selected = vrca::install_shader_inputs(inventory, {library_path}, project);
    check(selected.selections.size() == 1 && selected.selections[0].path_id == -42 &&
              selected.selections[0].name == "Controlled/Original" &&
              !selected.selections[0].requires_lock &&
              selected.selections[0].asset_path == "Assets/ShaderInputs/Library0/Main.shader" &&
              std::filesystem::exists(project / selected.selections[0].asset_path) &&
              vrca::read_shader_input(library_path).source_hash == source_before &&
              selected.provenance_json.find(source_before) != std::string::npos,
          "source selection installs immutable candidates with content provenance");
    const auto adapted_bytes = vrca::read_file(project / "Assets/lilToon/Editor/lilStartup.cs");
    const std::string adapted(adapted_bytes.begin(), adapted_bytes.end());
    check(
        adapted.find("StartsWith(\"Assets/Recovered/\", System.StringComparison.Ordinal)") !=
                std::string::npos &&
            adapted.find("OriginalMigration(material);") != std::string::npos &&
            selected.provenance_json.find(vrca::sha256(adapted_bytes)) != std::string::npos,
        "known Editor migration preserves recovered materials without deleting normal migrations");
    const auto adapted_library = directory.path / "adapted-library";
    std::filesystem::create_directories(adapted_library / "Assets/lilToon/Editor");
    std::filesystem::copy_file(library_path / "Main.shader", adapted_library / "Main.shader");
    std::filesystem::copy_file(project / "Assets/lilToon/Editor/lilStartup.cs",
                               adapted_library / "Assets/lilToon/Editor/lilStartup.cs");
    const auto second_project = directory.path / "adapted-project";
    (void)vrca::install_shader_inputs(inventory, {adapted_library}, second_project);
    check(vrca::read_file(second_project / "Assets/lilToon/Editor/lilStartup.cs") == adapted_bytes,
          "Editor migration adaptation is idempotent and preserves line endings");
    std::ofstream(adapted_library / "Assets/lilToon/Editor/lilStartup.cs") << "UnknownMigration();";
    reject([&] {
        (void)vrca::install_shader_inputs(inventory, {adapted_library},
                                          directory.path / "unknown-migration");
    });
    std::ofstream(library_path / "Ambiguous.shader")
        << "Shader \"Controlled/Original\" { Properties {} SubShader {} }\n";
    reject([&] {
        (void)vrca::install_shader_inputs(inventory, {library_path},
                                          directory.path / "ambiguous-project");
    });
    const auto shader_path = project / "Assets/Recovered/Shader/unnamed.shader";
    check(std::filesystem::exists(shader_path),
          "project exports dummies through the ShaderImporter");
    const auto preserved_project = directory.path / "preserved-shader-project";
    vrca::export_project({}, inventory, preserved_project, {}, {}, source_path, {}, {true});
    check(std::filesystem::exists(preserved_project / "Assets/Recovered/Shader/unnamed_-42.shader"),
          "preserve-name-ids retains legacy asset filename identities");
    const auto meta_bytes = vrca::read_file(shader_path.string() + ".meta");
    const auto report_bytes = vrca::read_file(project / "Recovery/shaders.json");
    const std::string meta(meta_bytes.begin(), meta_bytes.end());
    const std::string report(report_bytes.begin(), report_bytes.end());
    check(meta.find("ShaderImporter:") != std::string::npos &&
              meta.find(vrca::source_asset_guid(hash, file.member_path, -42)) !=
                  std::string::npos &&
              report.find("\"mode\":\"dummy\",\"byte_exact\":false") != std::string::npos &&
              report.find("\"file_id\":4800000") != std::string::npos,
          "dummy reports and imported shader identity retain provenance");
    const auto emitted_bytes = vrca::read_file(shader_path);
    check(report.find(vrca::sha256(emitted_bytes)) != std::string::npos &&
              report.find("\"evidence_directory\":null") != std::string::npos &&
              !std::filesystem::exists(project / "Recovery/ShaderEvidence"),
          "unverified dummy exports report source hashes without inventing compiler evidence");

    const auto replacement_library = directory.path / "replacement-library";
    const auto replacement = replacement_library / "Assets/Recovered/Shader/unnamed.shader";
    std::filesystem::create_directories(replacement.parent_path());
    std::ofstream(replacement) << "Shader \"Controlled/Original\" { Properties {} SubShader {} }\n";
    std::ofstream(replacement.string() + ".meta")
        << "fileFormatVersion: 2\nguid: " << std::string(32, 'd') << '\n';
    const auto replaced = vrca::install_shader_inputs(inventory, {replacement_library}, project);
    check(replaced.selections.size() == 1 &&
              replaced.selections[0].asset_path == "Assets/Recovered/Shader/unnamed.shader" &&
              vrca::read_file(shader_path) == vrca::read_file(replacement) &&
              vrca::read_file(shader_path.string() + ".meta") ==
                  vrca::read_file(replacement.string() + ".meta"),
          "supplied actual shader and metadata can replace an isolated generated dummy");
    std::ofstream(replacement) << "Shader \"Controlled/Changed\" {}\n";
    reject([&] { (void)vrca::install_shader_inputs(inventory, {replacement_library}, project); });

    const auto ledger = directory.path / "recovery-evidence.tsv";
    const auto write_ledger = [&](std::string_view text) { std::ofstream(ledger) << text; };
    write_ledger("unrecognized\t1\n");
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, hash); });
    const auto header = "vrca.shader-build-evidence\t1\nsource_sha256\t" + hash +
                        "\nbundle_sha256\t" + hash + "\nshader\t" + std::string(32, 'a') + '\t' +
                        hash + '\n';
    const auto snapshot = directory.path / "Sources/Assets/Controlled";
    std::filesystem::create_directories(snapshot);
    const auto root_source = "Shader \"Controlled/Root\" { Properties {} SubShader {} }\n";
    const auto root_meta = "fileFormatVersion: 2\nguid: " + std::string(32, 'c') + '\n';
    const auto include = "float4 controlled;\n";
    const auto text_hash = [](std::string_view text) {
        return vrca::sha256(
            vrca::ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    };
    std::ofstream(snapshot / "Root.shader") << root_source;
    std::ofstream(snapshot / "Root.shader.meta") << root_meta;
    std::ofstream(snapshot / "Common.hlsl") << include;
    const auto external_header =
        "vrca.shader-build-evidence\t2\nsource_sha256\t" + hash + "\nbundle_sha256\t" + hash +
        "\ncompiler\tcontrolled fixture\nshader\t" + std::string(32, 'a') + '\t' +
        text_hash(root_source) + "\nexternal\t" + std::string(32, 'a') +
        "\tAssets/Controlled/Root.shader\t" + std::string(32, 'c') +
        "\nfile\tAssets/Controlled/Root.shader\t" + text_hash(root_source) +
        "\nfile\tAssets/Controlled/Root.shader.meta\t" + text_hash(root_meta) +
        "\nfile\tAssets/Controlled/Common.hlsl\t" + text_hash(include) + '\n';
    write_ledger(external_header);
    std::ofstream(snapshot / "Common.hlsl", std::ios::app) << "changed include";
    try {
        (void)vrca::read_shader_build_evidence(directory.path, hash);
        check(false, "modified include accepted");
    } catch (const vrca::Error& error) {
        check(std::string_view(error.what()).find("source snapshot changed") !=
                  std::string_view::npos,
              "include changes invalidate source-bound evidence before bundle access");
    }
    std::ofstream(snapshot / "Common.hlsl") << include;
    write_ledger(external_header + "file\t../outside.hlsl\t" + hash + '\n');
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, hash); });
    write_ledger(external_header + "file\tAssets/Controlled/Common.hlsl\t" + text_hash(include) +
                 '\n');
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, hash); });
    std::ofstream(snapshot / "Extra.hlsl") << "unrecorded include";
    write_ledger(external_header);
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, hash); });
    write_ledger(header + "shader\t" + std::string(32, 'a') + '\t' + hash + '\n');
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, hash); });
    write_ledger(header);
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, std::string(64, 'b')); });
    std::ofstream(directory.path / "shaders") << "changed bundle";
    reject([&] { (void)vrca::read_shader_build_evidence(directory.path, hash); });
    reject([&] {
        vrca::export_project({}, inventory, directory.path / "invalid", {}, {}, source_path,
                             directory.path);
    });
    check(!std::filesystem::exists(directory.path / "invalid") &&
              !std::filesystem::exists(directory.path / "invalid.staging"),
          "stale compilation evidence cannot publish a project");
}

void test_publication() {
    TemporaryDirectory directory;
    const auto staging = directory.path / "staging";
    const auto destination = directory.path / "destination";
    std::filesystem::create_directory(staging);
    std::ofstream(staging / "sentinel") << "original";
    std::filesystem::create_directory(destination);
    reject([&] { vrca::publish_directory(staging, destination); });
    check(std::filesystem::exists(staging / "sentinel") && std::filesystem::is_empty(destination),
          "existing empty destination must be preserved");
    std::filesystem::remove(destination);
    std::filesystem::create_directory_symlink(directory.path / "missing", destination);
    reject([&] { vrca::publish_directory(staging, destination); });
    check(std::filesystem::is_symlink(destination),
          "dangling destination symlink must be preserved");
    std::filesystem::remove(destination);
    vrca::publish_directory(staging, destination);
    check(!std::filesystem::exists(staging) && std::filesystem::exists(destination / "sentinel"),
          "successful publication must preserve contents");
    reject([&] { vrca::publish_directory(destination, directory.path / "nested/output"); });
    const auto abandoned = directory.path / "abandoned";
    {
        vrca::StagedDirectory pending(abandoned);
        std::ofstream(pending.path() / "partial") << "incomplete";
        check(std::filesystem::exists(pending.path()), "staged output exists before publication");
    }
    check(!std::filesystem::exists(abandoned) &&
              !std::filesystem::exists(abandoned.string() + ".staging"),
          "abandoned output is cleaned without publishing");
    const auto collision = directory.path / "collision.staging";
    std::filesystem::create_directory(collision);
    std::ofstream(collision / "user-file") << "preserve";
    reject([&] { vrca::StagedDirectory pending(directory.path / "collision"); });
    check(std::filesystem::exists(collision / "user-file"),
          "preexisting staging data must be preserved");
}
void test_typeless_yaml() {
    const vrca::Bytes payload{0, 255, 66};
    std::ostringstream text;
    vrca::write_unity_typeless(text, payload, 4);
    check(text.str() == " 3\n    _typelessdata: 00ff42\n",
          "TypelessData matches the native Unity count and sibling payload fields");
    std::ostringstream empty;
    vrca::write_unity_typeless(empty, {}, 2);
    check(empty.str() == " 0\n  _typelessdata: \n", "empty native TypelessData is explicit");
}
void test_shader_variant_metadata() {
    Fixture fixture;
    static constexpr std::array<std::uint8_t, 2> flags{1, 2};
    static constexpr std::array<std::uint8_t, 1> platforms{4};
    auto keyword_flags = fixture.value("m_KeywordFlags", ValueKind::bytes);
    keyword_flags.bytes = flags;
    auto plane = fixture.value("m_Platforms", ValueKind::bytes);
    plane.bytes = platforms;
    auto requirements = fixture.integer("m_ShaderRequirements", 7);
    requirements.width = 8;
    requirements.bits |= std::uint64_t(1) << 44;
    const auto variant =
        fixture.object("data", {fixture.integer("m_BlobIndex", 3),
                                fixture.integer("m_GpuProgramType", 17), requirements,
                                fixture.array("m_KeywordIndices", {fixture.integer("data", 0),
                                                                   fixture.integer("data", 1)})});
    const auto program = [&](std::string name, bool populated) {
        return fixture.object(
            std::move(name),
            {fixture.array("m_PlayerSubPrograms",
                           {fixture.array("data"), fixture.array("data"), fixture.array("data"),
                            fixture.array("data", populated ? std::vector<Value>{variant, variant}
                                                            : std::vector<Value>{})}),
             fixture.array(
                 "m_ParameterBlobIndices",
                 {fixture.array("data"), fixture.array("data"), fixture.array("data"),
                  fixture.array("data", populated ? std::vector<Value>{fixture.integer("data", 4),
                                                                       fixture.integer("data", 4)}
                                                  : std::vector<Value>{})})});
    };
    vrca::Asset asset;
    asset.class_id = 48;
    asset.object.path_id = -42;
    asset.value = fixture.object(
        "Base",
        {fixture.object(
            "m_ParsedForm",
            {fixture.text("m_Name", "Controlled/Shader"),
             fixture.array("m_KeywordNames",
                           {fixture.text("data", "Z"), fixture.text("data", "A")}),
             keyword_flags,
             fixture.array(
                 "m_SubShaders",
                 {fixture.object(
                     "data",
                     {fixture.array(
                         "m_Passes",
                         {fixture.object("data",
                                         {plane, program("progVertex", true),
                                          program("progFragment", false),
                                          program("progGeometry", false),
                                          program("progHull", false), program("progDomain", false),
                                          program("progRayTracing", false)})})})})})});
    const auto rows = vrca::shader_variant_metadata(asset);
    check(rows.size() == 2 && rows[1].ordinal == 1 && rows[0].dxbc.empty(),
          "variant rules retain duplicate original rows without claiming byte verification");
    check(rows[0].key.keywords == std::vector<std::string>{"A", "Z"} &&
              rows[0].keyword_flags == std::vector<std::uint8_t>{2, 1} &&
              rows[0].requirements == requirements.bits && rows[0].parameter_blob_index == 4,
          "keyword sorting preserves scope flags and full requirement bits");
    vrca::Inventory inventory;
    inventory.source_hash = std::string(64, 'a');
    inventory.files.emplace_back();
    inventory.files.back().member_path = "CAB-controlled";
    inventory.files.back().assets.push_back(asset);
    std::ostringstream output;
    vrca::write_shader_variant_rules(output, inventory);
    const auto guid = vrca::source_asset_guid(inventory.source_hash, "CAB-controlled", -42);
    check(output.str().find(guid) != std::string::npos &&
              output.str().find("\"ordinal\":1") != std::string::npos,
          "filter rules use the actual exported asset GUID and preserve original row "
          "ordinals");
    auto invalid = asset;
    auto& form = member(*invalid.value, "m_ParsedForm");
    member(form, "m_KeywordFlags").bytes = {};
    reject([&] { (void)vrca::shader_variant_metadata(invalid); });
    inventory.files[0].assets[0] = invalid;
    std::ostringstream strict_rules;
    reject([&] { vrca::write_shader_variant_rules(strict_rules, inventory); });
    std::ostringstream dummy_rules;
    vrca::write_shader_variant_rules(dummy_rules, inventory, {}, {-42});
    check(dummy_rules.str().find("\"complete\":false") != std::string::npos &&
              dummy_rules.str().find("\"shaders\":[]") != std::string::npos &&
              dummy_rules.str().find("\"unresolved_shaders\":[{\"path_id\":-42") !=
                  std::string::npos &&
              dummy_rules.str().find("shader keyword flags do not match") != std::string::npos,
          "unverified dummies retain metadata failures without manufacturing an empty variant "
          "domain");
    invalid = asset;
    member(member(*invalid.value, "m_ParsedForm"), "m_KeywordNames").children[1].text = "Z";
    reject([&] { (void)vrca::shader_variant_metadata(invalid); });
    invalid = asset;
    auto& subshader = member(member(*invalid.value, "m_ParsedForm"), "m_SubShaders").children[0];
    auto& pass = member(subshader, "m_Passes").children[0];
    member(member(pass, "progVertex"), "m_ParameterBlobIndices").children[3].children.pop_back();
    reject([&] { (void)vrca::shader_variant_metadata(invalid); });

    auto with_use_pass = asset;
    auto& passes =
        member(member(member(*with_use_pass.value, "m_ParsedForm"), "m_SubShaders").children[0],
               "m_Passes");
    auto empty_plane = plane;
    empty_plane.bytes = {};
    auto use_pass =
        fixture.object("data", {empty_plane, fixture.integer("m_Type", 1),
                                fixture.text("m_UseName", "Controlled/PassLibrary/MAIN"),
                                program("progVertex", false), program("progFragment", false),
                                program("progGeometry", false), program("progHull", false),
                                program("progDomain", false), program("progRayTracing", false)});
    passes.children.insert(passes.children.begin(), use_pass);
    const auto retained = vrca::shader_variant_metadata(with_use_pass);
    check(retained.size() == 2 && retained[0].key.pass == 1 && retained[1].ordinal == 1,
          "programless UsePass preserves following pass and variant identities");
    member(passes.children[0], "progVertex") = program("progVertex", true);
    reject([&] { (void)vrca::shader_variant_metadata(with_use_pass); });
    passes.children[0] = use_pass;
    member(passes.children[0], "m_Type").bits = 2;
    const auto grab_rows = vrca::shader_variant_metadata(with_use_pass);
    check(grab_rows.size() == 2 && grab_rows[0].key.pass == 1 && grab_rows[1].ordinal == 1,
          "programless GrabPass preserves following pass and variant identities");
    member(passes.children[0], "progFragment") = program("progFragment", true);
    reject([&] { (void)vrca::shader_variant_metadata(with_use_pass); });
    passes.children[0] = use_pass;
    member(passes.children[0], "m_Type").bits = 3;
    reject([&] { (void)vrca::shader_variant_metadata(with_use_pass); });
    member(passes.children[0], "m_Type").bits = 0;
    reject([&] { (void)vrca::shader_variant_metadata(with_use_pass); });
}

void test_shader_byte_comparison() {
    const vrca::Bytes bytes_a{0x44, 0x58, 0x42, 0x43, 0x01};
    const vrca::Bytes bytes_b{0x44, 0x58, 0x42, 0x43, 0x02};
    auto variant = [&](bool enabled) {
        vrca::ShaderVariant row;
        row.key.tier = 3;
        row.blob_index = enabled ? 11 : 10;
        row.parameter_blob_index = 7;
        row.program_type = 15;
        row.requirements = 0x8000000000000001ULL;
        row.dxbc = enabled ? vrca::ByteView(bytes_b) : vrca::ByteView(bytes_a);
        if (enabled) {
            row.key.keywords = {"CUSTOM"};
            row.keyword_flags = {6};
        }
        return row;
    };
    auto source = std::vector{variant(false), variant(true), variant(false)};
    source.back().ordinal = 2;
    auto rebuilt = std::vector{variant(true), variant(false)};
    auto report = vrca::compare_shader_rows(source, rebuilt);
    check(report.equal() && report.rows.size() == 3, "every original shader row is counted");
    check(report.rows[0].rebuilt_index == 1 && report.rows[1].rebuilt_index == 0,
          "shader keys survive rebuilt row reordering");
    check(report.rows[2].source_alias_of == 0 && report.rows[2].reused_rebuilt_row &&
              report.rows[2].rebuilt_index == 1,
          "identical payload aliases retain explicit source row correspondence");
    auto changed_source = source;
    changed_source.back().parameter_blob_index = 8;
    report = vrca::compare_shader_rows(changed_source, rebuilt);
    check(!report.equal() && !report.rows[2].rebuilt_index,
          "different parameter payloads cannot share a compiled shader row");
    changed_source = source;
    changed_source.back().dxbc = bytes_b;
    report = vrca::compare_shader_rows(changed_source, rebuilt);
    check(!report.equal() && !report.rows[2].source_alias_of,
          "a claimed source blob identity cannot hide different bytes");
    auto changed_rebuilt = rebuilt;
    changed_rebuilt.front().requirements ^= 0x8000000000000000ULL;
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(!report.equal() && report.rows[1].bytes_equal && !report.rows[1].metadata_equal,
          "all 64 requirement bits participate in shader comparison");
    changed_rebuilt = rebuilt;
    changed_rebuilt.front().keyword_flags[0] = 0;
    check(!vrca::compare_shader_rows(source, changed_rebuilt).equal(),
          "changed keyword scope fails shader metadata comparison");
    changed_rebuilt = rebuilt;
    changed_rebuilt.front().program_type = 16;
    check(!vrca::compare_shader_rows(source, changed_rebuilt).equal(),
          "changed GPU program type fails shader metadata comparison");
    auto changed_bytes = bytes_a;
    changed_bytes[0] ^= 1;
    changed_rebuilt = rebuilt;
    changed_rebuilt.back().dxbc = changed_bytes;
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(!report.equal() && report.rows[0].first_difference == 0 &&
              report.rows[2].first_difference == 0,
          "a changed byte fails every corresponding source alias");
    changed_bytes = bytes_a;
    changed_bytes.push_back(0);
    changed_rebuilt.back().dxbc = changed_bytes;
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(!report.equal() && report.rows[0].first_difference == bytes_a.size(),
          "complete shader container lengths must agree");
    report = vrca::compare_shader_rows(source, std::span(rebuilt).subspan(1));
    check(!report.equal() && report.rows.size() == 3 && !report.rows[1].rebuilt_index,
          "missing shader states remain in the comparison denominator");
    changed_rebuilt = rebuilt;
    changed_rebuilt.push_back(rebuilt.front());
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(!report.equal() && report.extra_rebuilt_rows == std::vector<std::size_t>{2},
          "extra rebuilt shader rows cannot disappear through deduplication");
    changed_rebuilt = rebuilt;
    changed_rebuilt.front().key.stage = 1;
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(!report.equal() && !report.rows[1].rebuilt_index &&
              report.extra_rebuilt_rows == std::vector<std::size_t>{0},
          "stage identity prevents unrelated shader byte matches");
    changed_rebuilt = rebuilt;
    changed_rebuilt.front().key.keywords = {"CUSTOM", "CUSTOM"};
    changed_rebuilt.front().keyword_flags = {6, 6};
    reject([&] { (void)vrca::compare_shader_rows(source, changed_rebuilt); });

    for (auto& row : source) {
        row.parameters = bytes_a;
        row.source_map = 0x80000001;
        row.input_bindings = {{1, 2}, {3, 4}};
    }
    for (auto& row : rebuilt) {
        row.parameters = bytes_a;
        row.source_map = 0x80000001;
        row.input_bindings = {{1, 2}, {3, 4}};
    }
    report = vrca::compare_shader_rows(source, rebuilt);
    check(report.equal() && report.rows[0].parameter_bindings_equal &&
              report.rows[2].parameter_bindings_equal,
          "full parameter and input binding equality follows every source alias");
    changed_rebuilt = rebuilt;
    changed_rebuilt.back().parameters = bytes_b;
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(report.equal() && !report.rows[0].parameter_bindings_equal &&
              !report.rows[2].parameter_bindings_equal,
          "parameter differences remain independent of bytecode equality");
    changed_rebuilt = rebuilt;
    changed_rebuilt.back().source_map = 1;
    check(!vrca::compare_shader_rows(source, changed_rebuilt).rows[0].parameter_bindings_equal,
          "all source-map bits participate in binding comparison");
    changed_rebuilt = rebuilt;
    std::swap(changed_rebuilt.back().input_bindings[0], changed_rebuilt.back().input_bindings[1]);
    check(!vrca::compare_shader_rows(source, changed_rebuilt).rows[0].parameter_bindings_equal,
          "ordered input channels cannot be treated as a set");
    changed_rebuilt = rebuilt;
    changed_rebuilt.back().input_bindings[1][1] ^= 1;
    check(!vrca::compare_shader_rows(source, changed_rebuilt).rows[0].parameter_bindings_equal,
          "input components participate in binding comparison");
    changed_rebuilt = rebuilt;
    changed_rebuilt.back().source_map.reset();
    check(!vrca::compare_shader_rows(source, changed_rebuilt).rows[0].parameter_bindings_equal,
          "unread input bindings do not establish equality");
    changed_rebuilt = rebuilt;
    changed_rebuilt.back().binding_error = "unsupported parameter layout";
    report = vrca::compare_shader_rows(source, changed_rebuilt);
    check(report.equal() && report.rows.size() == 3 && !report.rows[0].parameter_bindings_equal,
          "unverified bindings retain every independent bytecode comparison result");
    changed_source = source;
    changed_source.back().parameters = bytes_b;
    report = vrca::compare_shader_rows(changed_source, rebuilt);
    check(!report.rows[2].source_alias_of && !report.rows[2].rebuilt_index,
          "a source parameter reference cannot conceal changed payload bytes");
    changed_source = source;
    changed_source.back().input_bindings[1][0] ^= 1;
    check(!vrca::compare_shader_rows(changed_source, rebuilt).rows[2].source_alias_of,
          "claimed source aliases require actual input-binding equality");
}

void test_shader_metadata_comparison() {
    Fixture fixture;
    std::vector<Value> state;
    for (const auto name :
         {"m_Name",        "rtBlend0",        "rtBlend1",         "rtBlend2",   "rtBlend3",
          "rtBlend4",      "rtBlend5",        "rtBlend6",         "rtBlend7",   "rtSeparateBlend",
          "zClip",         "zTest",           "zWrite",           "culling",    "conservative",
          "offsetFactor",  "offsetUnits",     "alphaToMask",      "stencilOp",  "stencilOpFront",
          "stencilOpBack", "stencilReadMask", "stencilWriteMask", "stencilRef", "fogStart",
          "fogEnd",        "fogDensity",      "fogColor",         "fogMode",    "gpuProgramID",
          "m_Tags",        "m_LOD",           "lighting"}) {
        if (std::string_view(name) == "zWrite") {
            state.push_back(fixture.object(
                name, {fixture.real("val", -0.0f), fixture.text("name", "_WriteDepth")}));
        } else {
            state.push_back(fixture.integer(name, 0));
        }
    }
    const auto common = fixture.object(
        "m_CommonParameters",
        {fixture.array("m_VectorParams"), fixture.array("m_MatrixParams"),
         fixture.array("m_TextureParams"), fixture.array("m_BufferParams"),
         fixture.array(
             "m_ConstantBuffers",
             {fixture.object(
                 "data",
                 {fixture.integer("m_NameIndex", 0), fixture.integer("m_Size", 16),
                  fixture.array("m_VectorParams",
                                {fixture.object("data", {fixture.integer("m_NameIndex", 1),
                                                         fixture.integer("m_Index", 0),
                                                         fixture.integer("m_Dim", 4)})})})}),
         fixture.array("m_ConstantBufferBindings"), fixture.array("m_UAVParams"),
         fixture.array("m_Samplers")});
    auto pass = fixture.object(
        "data",
        {fixture.object("m_State", state),
         fixture.array("m_NameIndices", {fixture.object("data", {fixture.text("first", "Constants"),
                                                                 fixture.integer("second", 0)}),
                                         fixture.object("data", {fixture.text("first", "Tint"),
                                                                 fixture.integer("second", 1)})}),
         fixture.integer("m_Type", 0), fixture.integer("m_ProgramMask", 6),
         fixture.integer("m_HasInstancingVariant", 1),
         fixture.integer("m_HasProceduralInstancingVariant", 0), fixture.text("m_UseName", ""),
         fixture.text("m_Name", ""), fixture.text("m_TextureName", ""), fixture.array("m_Tags")});
    for (const auto stage : {"progVertex", "progFragment", "progGeometry", "progHull", "progDomain",
                             "progRayTracing"}) {
        pass.children.push_back(fixture.object(stage, {common}));
    }
    vrca::Asset source;
    source.class_id = 48;
    source.value = fixture.object(
        "Base",
        {fixture.object("m_ParsedForm",
                        {fixture.array("m_SubShaders",
                                       {fixture.object("data", {fixture.array("m_Passes", {pass}),
                                                                fixture.array("m_Tags"),
                                                                fixture.integer("m_LOD", 0)})})})});
    const auto pass_value = [&](vrca::Asset& asset) -> Value& {
        auto& subs = member(member(*asset.value, "m_ParsedForm"), "m_SubShaders");
        return member(subs.children[0], "m_Passes").children[0];
    };
    auto rebuilt = source;
    auto report = vrca::compare_shader_metadata(source, rebuilt);
    check(report.compared_passes == 1 && report.compared_common_tables == 6 &&
              report.render_state_differences.empty() &&
              report.common_parameter_differences.empty(),
          "all common stage tables and pass state are independently compared");
    auto& candidate = pass_value(rebuilt);
    member(member(candidate, "m_State"), "gpuProgramID").bits = 123;
    auto& name_rows = member(candidate, "m_NameIndices").children;
    member(name_rows[0], "second").bits = 10;
    member(name_rows[1], "second").bits = 11;
    std::swap(name_rows[0], name_rows[1]);
    const auto rebase = [&](auto&& self, Value& value) -> void {
        if (value.node->name == "m_NameIndex") {
            value.bits += 10;
        }
        for (auto& child : value.children) {
            self(self, child);
        }
    };
    for (auto& child : candidate.children) {
        if (child.node->name.starts_with("prog")) {
            rebase(rebase, child);
        }
    }
    report = vrca::compare_shader_metadata(source, rebuilt);
    check(report.render_state_differences.empty() && report.common_parameter_differences.empty() &&
              report.generated_program_id_differences.size() == 1 &&
              report.generated_program_id_differences[0].rebuilt == 123,
          "independent name-table relocation is resolved and generated IDs remain visible");
    member(member(member(candidate, "m_State"), "zWrite"), "val").bits = 0;
    report = vrca::compare_shader_metadata(source, rebuilt);
    check(report.render_state_differences.size() == 1 &&
              report.common_parameter_differences.empty(),
          "negative-zero render-state bits cannot be normalized away");
    auto changed = source;
    member(member(member(pass_value(changed), "m_State"), "zWrite"), "name").text = "_OtherDepth";
    check(!vrca::compare_shader_metadata(source, changed).render_state_differences.empty(),
          "material property bindings are part of render state");
    changed = source;
    auto& table = member(member(pass_value(changed), "progGeometry"), "m_CommonParameters");
    member(member(table, "m_ConstantBuffers").children[0], "m_Size").bits = 32;
    check(vrca::compare_shader_metadata(source, changed).common_parameter_differences.size() == 1,
          "inactive stage parameter layouts remain in the comparison");
    changed = source;
    auto& common_changed = member(member(pass_value(changed), "progVertex"), "m_CommonParameters");
    member(member(common_changed, "m_ConstantBuffers").children[0], "m_NameIndex").bits = 999;
    reject([&] { (void)vrca::compare_shader_metadata(source, changed); });
    changed = source;
    auto& duplicate = member(pass_value(changed), "m_NameIndices").children;
    member(duplicate[1], "second").bits = 0;
    reject([&] { (void)vrca::compare_shader_metadata(source, changed); });
    changed = source;
    member(member(pass_value(changed), "m_State"), "gpuProgramID").width = 8;
    reject([&] { (void)vrca::compare_shader_metadata(source, changed); });
    changed = source;
    member(pass_value(changed), "m_State").children.pop_back();
    reject([&] { (void)vrca::compare_shader_metadata(source, changed); });
    auto nested_source = source;
    member(member(pass_value(nested_source), "m_State"), "zWrite")
        .children.push_back(fixture.integer("gpuProgramID", 5));
    changed = nested_source;
    member(member(member(pass_value(changed), "m_State"), "zWrite"), "gpuProgramID").bits = 6;
    check(vrca::compare_shader_metadata(nested_source, changed).render_state_differences.size() ==
              1,
          "generated-ID exclusion cannot conceal a nested same-name state field");
    changed = source;
    auto& changed_names = member(pass_value(changed), "m_NameIndices").children;
    member(changed_names[1], "first").text = "Constants";
    reject([&] { (void)vrca::compare_shader_metadata(source, changed); });
    changed = source;
    auto& changed_common = member(member(pass_value(changed), "progVertex"), "m_CommonParameters");
    changed_common.children.pop_back();
    reject([&] { (void)vrca::compare_shader_metadata(source, changed); });
    changed = source;
    auto& subs = member(member(*changed.value, "m_ParsedForm"), "m_SubShaders");
    member(subs.children[0], "m_Passes").children.clear();
    report = vrca::compare_shader_metadata(source, changed);
    check(!report.render_state_differences.empty() && !report.common_parameter_differences.empty(),
          "missing passes fail both state and common-parameter coverage");
}
void test_locked_material_identity() {
    Fixture fixture;
    const std::string guid(32, 'b');
    vrca::Asset shader;
    shader.class_id = 48;
    shader.object.path_id = 7;
    shader.value = fixture.object(
        "Base", {fixture.object("m_ParsedForm",
                                {fixture.text("m_Name", "Hidden/Locked/Controlled/" + guid)})});
    vrca::Asset material;
    material.class_id = 21;
    material.object.path_id = 8;
    material.value = fixture.object(
        "Base", {fixture.pointer("m_Shader", 7),
                 fixture.array("stringTagMap",
                               {fixture.object("data", {fixture.text("first", "AllLockedGUIDS"),
                                                        fixture.text("second", guid)})})});
    vrca::Inventory inventory;
    vrca::AssetFile file;
    file.member_path = "controlled";
    file.assets = {shader, material};
    inventory.files.push_back(file);
    const auto recovered = vrca::recover_locked_material_guids(inventory);
    check(recovered.size() == 1 && recovered.at({"controlled", 8}) == guid,
          "corroborated material GUID preserves official relock identity");
    auto changed = inventory;
    changed.files[0].assets.push_back(material);
    changed.files[0].assets.back().object.path_id = 9;
    check(vrca::recover_locked_material_guids(changed).empty(),
          "shared locked shaders cannot identify individual material GUIDs");
    changed = inventory;
    member(member(*changed.files[0].assets[1].value, "stringTagMap").children[0], "second").text =
        guid + ',' + guid;
    check(vrca::recover_locked_material_guids(changed).empty(),
          "multiple optimizer owners remain unresolved");
    changed = inventory;
    auto& duplicate_tags = member(*changed.files[0].assets[1].value, "stringTagMap").children;
    duplicate_tags.push_back(duplicate_tags.front());
    check(vrca::recover_locked_material_guids(changed).empty(),
          "duplicate identity tags cannot establish provenance");
    changed = inventory;
    member(member(*changed.files[0].assets[1].value, "stringTagMap").children[0], "second").text =
        std::string(32, '0');
    member(member(*changed.files[0].assets[0].value, "m_ParsedForm"), "m_Name").text =
        "Hidden/Locked/Controlled/" + std::string(32, '0');
    check(vrca::recover_locked_material_guids(changed).empty(),
          "the null GUID cannot become an asset identity");
    changed = inventory;
    member(member(*changed.files[0].assets[0].value, "m_ParsedForm"), "m_Name").text =
        "Hidden/Locked/Controlled/" + std::string(32, 'c');
    check(vrca::recover_locked_material_guids(changed).empty(),
          "stored tag and shader name must corroborate identity");
    changed = inventory;
    changed.files.push_back(file);
    changed.files.back().member_path = "second";
    check(vrca::recover_locked_material_guids(changed).empty(),
          "cross-member material identity collisions remain unresolved");
    changed = inventory;
    changed.files.emplace_back();
    auto& external_file = changed.files.back();
    external_file.member_path = "second";
    external_file.file.externals.emplace_back();
    external_file.file.externals.back().path = "archive:/controlled";
    external_file.assets.push_back(material);
    member(member(*external_file.assets[0].value, "m_Shader"), "m_FileID").bits = 1;
    check(vrca::recover_locked_material_guids(changed).empty(),
          "an external material reference also makes locked shader ownership ambiguous");
}
} // namespace
int main() {
    try {
        test_controller();
        test_controller_transition_names();
        test_controller_transform_masks();
        test_float_preservation();
        test_typeless_yaml();
        test_unity_maps();
        test_animation();
        test_animation_profiles_and_scripts();
        test_animation_input_names();
        test_animation_material_and_constraint_bindings();
        test_animation_object_references();
        test_animation_nonfinite_segments();
        test_animation_aliases();
        test_builtin_references();
        test_controller_comparison();
        test_animation_comparison();
        test_prefab_root_names();
        test_project_names();
        test_nested_animator_paths();
        test_project_audio_resources();
        test_name_reference_inputs();
        test_project_identities();
        test_mesh_cache_manifest();
        test_animation_cache_manifest();
        test_project_shader_policy();
        test_locked_material_identity();
        test_publication();
        test_shader_byte_comparison();
        test_shader_variant_metadata();
        test_shader_metadata_comparison();
        std::cout << "Recovery tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
