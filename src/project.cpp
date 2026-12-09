// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/project.hpp"
#include "vrca/animation.hpp"
#include "vrca/animation_cache.hpp"
#include "vrca/controller.hpp"
#include "vrca/mesh_cache.hpp"
#include "vrca/name_references.hpp"
#include "vrca/publication.hpp"
#include "vrca/shader_catalog.hpp"
#include "vrca/shader_compare.hpp"
#include "vrca/shader_export.hpp"
#include "vrca/unity_yaml.hpp"
#include "vrca_editor_resources.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>

namespace vrca {
struct AssetLocation {
    std::filesystem::path path;
    std::string guid;
    std::int64_t file_id = 0;
    int reference_type = 2;
};
using AssetKey = std::pair<std::string, std::int64_t>;
struct ShaderExport {
    bool byte_exact = false;
    std::string diagnostic;
    std::string name;
    std::string source_hash;
};
struct ExportContext {
    ExportContext(const Bundle& source_bundle, const Inventory& source_inventory,
                  ProjectOptions project_options)
        : bundle(source_bundle), inventory(source_inventory), options(project_options) {}
    const Bundle& bundle;
    const Inventory& inventory;
    std::map<AssetKey, AssetLocation> locations;
    std::vector<std::string> unresolved_scripts;
    std::map<AssetKey, AnimationRecovery> animations;
    std::map<AssetKey, ControllerRecovery> controllers;
    std::map<AssetKey, ShaderExport> shaders;
    std::map<AssetKey, std::pair<std::string, std::size_t>> audio_resources;
    std::map<AssetKey, std::string> material_guids;
    std::map<std::string, ProjectNames> names;
    std::map<std::string, AnimationNames> binding_names;
    ProjectOptions options;
};
static std::string pointer_member(const AssetFile& file, const PPtr& pointer) {
    if (pointer.file_id == 0) {
        return file.member_path;
    }
    if (pointer.file_id < 1 || std::size_t(pointer.file_id) > file.file.externals.size()) {
        throw Error("invalid external PPtr file index");
    }
    return std::filesystem::path(file.file.externals[std::size_t(pointer.file_id - 1)].path)
        .filename()
        .string();
}
std::map<AssetKey, std::string> recover_locked_material_guids(const Inventory& inventory) {
    std::map<AssetKey, std::string> candidates;
    std::map<std::string, std::size_t> owners;
    std::map<AssetKey, std::size_t> shader_users;
    for (const auto& file : inventory.files) {
        for (const auto& material : file.assets) {
            if (material.class_id != 21 || !material.value) {
                continue;
            }
            const auto* shader = material.value->find("m_Shader");
            const auto pointer = shader ? as_pptr(*shader) : std::nullopt;
            if (pointer) {
                ++shader_users[{pointer_member(file, *pointer), pointer->path_id}];
            }
        }
    }
    for (const auto& file : inventory.files) {
        for (const auto& material : file.assets) {
            if (material.class_id != 21 || !material.value) {
                continue;
            }
            const auto* reference = material.value->find("m_Shader");
            const auto pointer = reference ? as_pptr(*reference) : std::nullopt;
            const auto* tags = material.value->find("stringTagMap");
            const auto* entries = tags ? tags->array() : nullptr;
            if (!pointer || pointer->file_id != 0 ||
                shader_users[{file.member_path, pointer->path_id}] != 1 || !entries ||
                entries->kind != ValueKind::array) {
                continue;
            }
            std::string guid;
            std::size_t matches = 0;
            for (const auto& entry : entries->children) {
                const auto* key = entry.find("first");
                const auto* value = entry.find("second");
                if (key && value && key->string() == "AllLockedGUIDS") {
                    guid = value->string();
                    ++matches;
                }
            }
            if (matches != 1 || guid.size() != 32 ||
                guid.find_first_not_of("0123456789abcdef") != guid.npos ||
                guid.find_first_not_of('0') == guid.npos) {
                continue;
            }
            const auto shader =
                std::find_if(file.assets.begin(), file.assets.end(), [&](const Asset& asset) {
                    return asset.class_id == 48 && asset.object.path_id == pointer->path_id;
                });
            const auto* form = shader != file.assets.end() && shader->value
                                   ? shader->value->find("m_ParsedForm")
                                   : nullptr;
            const auto* name = form ? form->find("m_Name") : nullptr;
            if (!name || !name->string().starts_with("Hidden/Locked/") ||
                !name->string().ends_with('/' + guid)) {
                continue;
            }
            candidates.emplace(AssetKey(file.member_path, material.object.path_id), guid);
            ++owners[guid];
        }
    }
    std::erase_if(candidates, [&](const auto& entry) { return owners.at(entry.second) != 1; });
    return candidates;
}
static std::ofstream output_file(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    return output;
}
static std::string stable_guid(std::string_view text) {
    return sha256(ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()))
        .substr(0, 32);
}
std::string source_asset_guid(std::string_view source_hash, std::string_view member,
                              std::int64_t path_id) {
    return stable_guid(std::string(source_hash) + std::string(member) + std::to_string(path_id));
}
static bool is_component(const Asset& asset) {
    if (asset.class_id == 1) {
        return true;
    }
    const auto* game_object = asset.value ? asset.value->find("m_GameObject") : nullptr;
    const auto pointer = game_object ? as_pptr(*game_object) : std::nullopt;
    return pointer && pointer->path_id != 0;
}
ScriptMap read_script_map(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw Error("cannot read script map: " + path.string());
    }
    ScriptMap result;
    std::string line;
    while (std::getline(input, line)) {
        std::istringstream fields(line);
        std::string name;
        ScriptReference reference;
        std::string id;
        if (!std::getline(fields, name, '\t') || !std::getline(fields, reference.guid, '\t') ||
            !std::getline(fields, id, '\t')) {
            throw Error("invalid script map row");
        }
        const auto [end, error] =
            std::from_chars(id.data(), id.data() + id.size(), reference.file_id);
        if (reference.guid.size() != 32 ||
            reference.guid.find_first_not_of("0123456789abcdef") != std::string::npos ||
            error != std::errc() || end != id.data() + id.size() ||
            !result.emplace(name, reference).second) {
            throw Error("invalid or duplicate script mapping: " + name);
        }
    }
    return result;
}
static std::filesystem::path extension_for(const Asset& asset) {
    if (asset.class_id == 21) {
        return ".mat";
    }
    if (asset.class_id == 74) {
        return ".anim";
    }
    if (asset.class_id == 91) {
        return ".controller";
    }
    if (asset.class_id == 319) {
        return ".mask";
    }
    return ".asset";
}
static void plan_locations(ExportContext& context, const ScriptMap& scripts) {
    std::set<std::string> used_paths;
    const auto unique_path = [&](const std::filesystem::path& path) {
        auto result = path;
        for (std::size_t index = 2;; ++index) {
            auto key = result.generic_string();
            for (auto& c : key) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c - 'A' + 'a');
                }
            }
            if (used_paths.insert(key).second) {
                return result;
            }
            result = path.parent_path() / (path.stem().string() + " (" + std::to_string(index) +
                                           ')' + path.extension().string());
        }
    };
    for (const auto& file : context.inventory.files) {
        const auto& names = context.names.at(file.member_path);
        std::map<std::int64_t, std::filesystem::path> prefab_paths;
        for (const auto& asset : file.assets) {
            if (asset.class_id != 1 || asset.root_game_object != asset.object.path_id) {
                continue;
            }
            const auto stem = project_file_stem(names.objects.at(asset.object.path_id));
            const auto directory =
                context.options.preserve_name_ids ? std::to_string(asset.object.path_id) : stem;
            // Duplicate root display names stay intact; their folders distinguish them.
            const auto folder =
                unique_path(std::filesystem::path("Assets/Recovered/Prefabs") / directory);
            prefab_paths.emplace(asset.object.path_id, folder / (stem + ".prefab"));
        }
        const auto prefab_guid =
            stable_guid(context.inventory.source_hash + file.member_path + "prefab");
        for (const auto& asset : file.assets) {
            const auto id = asset.object.path_id;
            if (asset.class_id == 142) {
                continue;
            }
            AssetLocation location;
            location.file_id = id;
            if (asset.class_id == 115 && asset.value) {
                location.reference_type = 3;
                const auto* class_name = asset.value->find("m_ClassName");
                const auto* space = asset.value->find("m_Namespace");
                if (!class_name || !space) {
                    throw Error("MonoScript has no type name");
                }
                const auto name =
                    space->text.empty() ? class_name->text : space->text + '.' + class_name->text;
                if (const auto found = scripts.find(name); found != scripts.end()) {
                    location.guid = found->second.guid;
                    location.file_id = found->second.file_id;
                } else {
                    context.unresolved_scripts.push_back(name);
                    location.guid =
                        source_asset_guid(context.inventory.source_hash, file.member_path, id);
                }
            } else if (is_component(asset)) {
                location.reference_type = 3;
                const auto root = std::find_if(
                    file.assets.begin(), file.assets.end(), [&](const Asset& candidate) {
                        return candidate.object.path_id == asset.root_game_object;
                    });
                if (root == file.assets.end()) {
                    throw Error("missing hierarchy root");
                }
                // Unity derives the imported root name from the prefab filename.
                // Isolate identities in parent folders so duplicate names stay intact.
                location.path = prefab_paths.at(root->object.path_id);
                location.guid = stable_guid(prefab_guid + std::to_string(root->object.path_id));
            } else {
                const auto suffix =
                    context.options.preserve_name_ids ? "_" + std::to_string(id) : "";
                location.path =
                    unique_path(std::filesystem::path("Assets/Recovered") / asset.class_name /
                                (project_file_stem(names.objects.at(id)) + suffix +
                                 extension_for(asset).string()));
                location.guid =
                    source_asset_guid(context.inventory.source_hash, file.member_path, id);
            }
            context.locations.emplace(AssetKey(file.member_path, id), std::move(location));
        }
    }
    const auto candidates = recover_locked_material_guids(context.inventory);
    std::set<std::string> reserved;
    for (const auto& [key, location] : context.locations) {
        (void)key;
        reserved.insert(location.guid);
    }
    for (const auto& [key, guid] : candidates) {
        if (reserved.insert(guid).second) {
            context.locations.at(key).guid = guid;
            context.material_guids.emplace(key, guid);
        }
    }
}
static void write_pointer(std::ostream& output, const ExportContext& context, const AssetFile& file,
                          const AssetLocation& current, const PPtr& pointer) {
    if (pointer.path_id == 0) {
        output << "{fileID: 0}";
        return;
    }
    const auto member = pointer_member(file, pointer);
    if (pointer.file_id > 0) {
        if (const auto builtin = unity_builtin_reference(
                file.file.externals[std::size_t(pointer.file_id - 1)], pointer.path_id)) {
            output << *builtin;
            return;
        }
    }
    const auto found = context.locations.find({member, pointer.path_id});
    if (found == context.locations.end()) {
        throw Error("unresolved object reference: " + member + ":" +
                    std::to_string(pointer.path_id));
    }
    const auto& target = found->second;
    output << "{fileID: " << target.file_id;
    if (target.guid != current.guid) {
        output << ", guid: " << target.guid << ", type: " << target.reference_type;
    }
    output << '}';
}
static const Value& unwrap(const Value& value) {
    const auto* array = value.array();
    return array ? *array : value;
}
static void write_yaml_value(std::ostream& output, const Value& original, std::size_t indent,
                             const ExportContext& context, const AssetFile& file,
                             const AssetLocation& current, std::span<const Node> schema);
static void write_yaml_fields(std::ostream& output, const Value& value, std::size_t indent,
                              const ExportContext& context, const AssetFile& file,
                              const AssetLocation& current, std::span<const Node> schema) {
    const std::string padding(indent, ' ');
    if (value.node->version > 1) {
        output << padding << "serializedVersion: " << value.node->version << '\n';
    }
    for (const auto& child : value.children) {
        output << padding << child.node->name << ':';
        write_yaml_value(output, child, indent, context, file, current, schema);
    }
}
static void write_yaml_value(std::ostream& output, const Value& original, std::size_t indent,
                             const ExportContext& context, const AssetFile& file,
                             const AssetLocation& current, std::span<const Node> schema) {
    if (original.node->type == "map") {
        write_unity_map(output, original, schema, indent,
                        [&](std::ostream& nested, const Value& mapped, std::size_t depth) {
                            write_yaml_value(nested, mapped, depth, context, file, current, schema);
                        });
        return;
    }
    const auto& value = unwrap(original);
    if (const auto pointer = as_pptr(value)) {
        output << ' ';
        write_pointer(output, context, file, current, *pointer);
        output << '\n';
        return;
    }
    switch (value.kind) {
    case ValueKind::structure:
        if (value.children.empty()) {
            output << " {}\n";
        } else {
            output << '\n';
            write_yaml_fields(output, value, indent + 2, context, file, current, schema);
        }
        break;
    case ValueKind::array:
        if (value.children.empty()) {
            output << " []\n";
        } else {
            output << '\n';
            for (const auto& element : value.children) {
                const auto& unwrapped = unwrap(element);
                if (unwrapped.kind == ValueKind::array && !unwrapped.children.empty()) {
                    std::ostringstream nested;
                    write_yaml_value(nested, element, indent + 2, context, file, current, schema);
                    output << std::string(indent, ' ') << "- " << nested.str().substr(indent + 3);
                } else if (element.kind == ValueKind::structure && !as_pptr(element) &&
                           !element.array() && !element.children.empty()) {
                    std::ostringstream fields;
                    write_yaml_fields(fields, element, indent + 2, context, file, current, schema);
                    output << std::string(indent, ' ') << "- " << fields.str().substr(indent + 2);
                } else {
                    output << std::string(indent, ' ') << '-';
                    write_yaml_value(output, element, indent, context, file, current, schema);
                }
            }
        }
        break;
    case ValueKind::bytes:
        if (value.node->type == "TypelessData") {
            write_unity_typeless(output, value.bytes, indent);
        } else {
            output << ' ' << (value.bytes.empty() ? "" : hex(value.bytes)) << '\n';
        }
        break;
    case ValueKind::string:
        output << ' ' << json_string(value.text) << '\n';
        break;
    case ValueKind::integer:
        if (value.unsigned_integer) {
            output << ' ' << value.bits << '\n';
        } else {
            output << ' ' << value.integer() << '\n';
        }
        break;
    case ValueKind::floating:
        output << ' ' << unity_float(value.bits, value.width) << '\n';
        break;
    }
}
static ByteView texture_data(const Bundle& bundle, const Value& stream) {
    const auto* path = stream.find("path");
    const auto* offset = stream.find("offset");
    const auto* size = stream.find("size");
    if (!path || !offset || !size || offset->integer() < 0 || size->integer() < 0) {
        throw Error("invalid streamed texture descriptor");
    }
    return streamed_resource(bundle, path->string(), std::uint64_t(offset->integer()),
                             std::uint64_t(size->integer()));
}
static void write_asset(std::ostream& output, const Asset& asset, const ExportContext& context,
                        const AssetFile& file, const AssetLocation& location) {
    if (!asset.value) {
        throw Error("cannot export undecoded object " + std::to_string(asset.object.path_id));
    }
    if (asset.class_id == 91) {
        output << context.controllers.at({file.member_path, asset.object.path_id}).yaml;
        return;
    }
    output << "--- !u!" << asset.class_id << " &" << asset.object.path_id << '\n'
           << asset.class_name << ":\n"
           << "  m_ObjectHideFlags: 0\n  m_CorrespondingSourceObject: {fileID: 0}\n"
           << "  m_PrefabInstance: {fileID: 0}\n  m_PrefabAsset: {fileID: 0}\n";
    const auto& root = *asset.value;
    const auto& schema = file.file.schemas.at(asset.object.type_index).nodes;
    const AnimationRecovery* animation = nullptr;
    if (asset.class_id == 74) {
        animation = &context.animations.at({file.member_path, asset.object.path_id});
    }
    if (root.node->version > 1) {
        output << "  serializedVersion: " << root.node->version << '\n';
    }
    ByteView streamed_image;
    if (asset.class_id == 28 || asset.class_id == 89) {
        if (const auto* stream = root.find("m_StreamData")) {
            const auto* size = stream->find("size");
            if (size && size->integer() != 0) {
                streamed_image = texture_data(context.bundle, *stream);
            }
        }
    }
    for (const auto& field : root.children) {
        if (animation &&
            (field.node->name == "m_MuscleClip" || field.node->name == "m_MuscleClipSize")) {
            continue;
        }
        if (animation) {
            const std::pair<std::string_view, AnimationStorage> curve_fields[] = {
                {"m_FloatCurves", AnimationStorage::floating},
                {"m_PPtrCurves", AnimationStorage::object_reference},
                {"m_PositionCurves", AnimationStorage::position},
                {"m_RotationCurves", AnimationStorage::rotation},
                {"m_ScaleCurves", AnimationStorage::scale},
                {"m_EulerCurves", AnimationStorage::euler}};
            bool written = false;
            for (const auto& [name, storage] : curve_fields) {
                if (field.node->name == name) {
                    output << "  " << name << ':';
                    write_animation_curves(output, *animation, storage, [&](PPtr pointer) {
                        std::ostringstream reference;
                        write_pointer(reference, context, file, location, pointer);
                        return reference.str();
                    });
                    written = true;
                    break;
                }
            }
            if (written) {
                continue;
            }
        }
        if (asset.class_id == 1 && field.node->name == "m_Tag") {
            constexpr std::string_view tags[] = {"Untagged",      "Respawn",    "Finish",
                                                 "EditorOnly",    "MainCamera", "Player",
                                                 "GameController"};
            const auto index = field.integer();
            if (index < 0 || std::size_t(index) >= std::size(tags)) {
                throw Error("unresolved custom GameObject tag");
            }
            output << "  m_TagString: " << tags[index] << '\n';
            continue;
        }
        output << "  " << field.node->name << ':';
        const auto audio = context.audio_resources.find({file.member_path, asset.object.path_id});
        if (audio != context.audio_resources.end() && field.node->name == "m_Resource") {
            output << "\n    m_Source: " << json_string(audio->second.first)
                   << "\n    m_Offset: 0\n    m_Size: " << audio->second.second << '\n';
        } else if (!streamed_image.empty() && field.node->name == "image data") {
            write_unity_typeless(output, streamed_image, 2);
        } else if (!streamed_image.empty() && field.node->name == "m_StreamData") {
            output << "\n    offset: 0\n    size: 0\n    path: \"\"\n";
        } else {
            write_yaml_value(output, field, 2, context, file, location, schema);
        }
    }
    if (animation) {
        const auto* muscle = root.find("m_MuscleClip");
        output
            << "  m_AnimationClipSettings:\n    serializedVersion: 2\n"
            << "    m_AdditiveReferencePoseClip: {fileID: 0}\n    m_AdditiveReferencePoseTime: 0\n"
            << "    m_HasAdditiveReferencePose: 0\n";
        for (const auto name :
             {"m_StartTime", "m_StopTime", "m_OrientationOffsetY", "m_Level", "m_CycleOffset",
              "m_LoopTime", "m_LoopBlend", "m_LoopBlendOrientation", "m_LoopBlendPositionY",
              "m_LoopBlendPositionXZ", "m_KeepOriginalOrientation", "m_KeepOriginalPositionY",
              "m_KeepOriginalPositionXZ", "m_HeightFromFeet", "m_Mirror"}) {
            if (const auto* value = muscle->find(name)) {
                output << "    " << name << ':';
                write_yaml_value(output, *value, 4, context, file, location, schema);
            }
        }
    }
}
static void write_meta(const std::filesystem::path& path, const AssetLocation& location,
                       bool prefab) {
    auto output = output_file(path.string() + ".meta");
    output << "fileFormatVersion: 2\nguid: " << location.guid << '\n';
    if (path.extension() == ".shader") {
        output << "ShaderImporter:\n  externalObjects: {}\n  defaultTextures: []\n"
                  "  nonModifiableTextures: []\n  userData: \n  assetBundleName: \n"
                  "  assetBundleVariant: \n";
    } else if (prefab) {
        output << "PrefabImporter:\n  externalObjects: {}\n  userData: \n  assetBundleName: \n  "
                  "assetBundleVariant: \n";
    } else {
        output << "NativeFormatImporter:\n  externalObjects: {}\n  mainObjectFileID: "
               << location.file_id
               << "\n  userData: \n  assetBundleName: \n  assetBundleVariant: \n";
    }
}
static void export_audio_resources(ExportContext& context, const std::filesystem::path& staging) {
    auto report = output_file(staging / "Recovery/audio.json");
    report << "{\"schema\":\"vrca.audio-resources\",\"version\":1,\"source_sha256\":"
           << json_string(context.inventory.source_hash) << ",\"clips\":[";
    bool first = true;
    std::set<std::string> emitted;
    for (const auto& file : context.inventory.files) {
        for (const auto& asset : file.assets) {
            if (asset.class_id != 83 || !asset.value) {
                continue;
            }
            const auto* resource = asset.value->find("m_Resource");
            const auto* source = resource ? resource->find("m_Source") : nullptr;
            const auto* offset = resource ? resource->find("m_Offset") : nullptr;
            const auto* size = resource ? resource->find("m_Size") : nullptr;
            if (!source || !offset || !size || resource->children.size() != 3 ||
                source->kind != ValueKind::string || offset->kind != ValueKind::integer ||
                size->kind != ValueKind::integer || offset->integer() < 0 || size->integer() < 0) {
                throw Error("invalid streamed AudioClip resource descriptor");
            }
            if (size->integer() == 0) {
                continue;
            }
            const auto bytes =
                streamed_resource(context.bundle, source->string(), offset->bits, size->bits);
            const auto hash = sha256(bytes);
            const auto path = "Assets/Recovered/AudioData/" + hash + ".resource";
            if (emitted.insert(hash).second) {
                auto output = output_file(staging / path);
                output.write(reinterpret_cast<const char*>(bytes.data()),
                             static_cast<std::streamsize>(bytes.size()));
                auto meta = output_file(staging / (path + ".meta"));
                meta << "fileFormatVersion: 2\nguid: " << stable_guid("audio-resource:" + hash)
                     << "\nDefaultImporter:\n  externalObjects: {}\n  userData: \n"
                        "  assetBundleName: \n  assetBundleVariant: \n";
            }
            context.audio_resources.emplace(AssetKey(file.member_path, asset.object.path_id),
                                            std::pair(path, bytes.size()));
            if (!first) {
                report << ',';
            }
            first = false;
            report << "{\"member\":" << json_string(file.member_path)
                   << ",\"path_id\":" << asset.object.path_id
                   << ",\"source\":" << json_string(source->string())
                   << ",\"offset\":" << offset->bits << ",\"size\":" << size->bits
                   << ",\"resource_sha256\":" << json_string(hash)
                   << ",\"exported_path\":" << json_string(path) << '}';
        }
    }
    report << "]}\n";
}
void export_project(const Bundle& bundle, const Inventory& inventory,
                    const std::filesystem::path& output, const ScriptMap& scripts,
                    const std::filesystem::path& sdk_root, const std::filesystem::path& source_path,
                    const std::filesystem::path& shader_evidence, ProjectOptions options) {
    if (inventory.failed_objects != 0) {
        throw Error("conversion requires complete decoded inventory");
    }
    const auto destination = std::filesystem::absolute(output).lexically_normal();
    if (inventory.files.size() != 1) {
        throw Error("project export currently requires one serialized member");
    }
    if (sha256(read_file(source_path)) != inventory.source_hash) {
        throw Error("source file changed before conversion");
    }
    const auto evidence = shader_evidence.empty()
                              ? nullptr
                              : read_shader_build_evidence(shader_evidence, inventory.source_hash);
    const auto references = read_name_references(options.reference_inputs);
    ExportContext context(bundle, inventory, options);
    for (const auto& file : inventory.files) {
        context.names.emplace(file.member_path, plan_project_names(file, options));
        context.binding_names.emplace(file.member_path, collect_animation_names(file, &references));
    }
    plan_locations(context, scripts);
    for (const auto& file : inventory.files) {
        const auto& names = context.binding_names.at(file.member_path);
        for (const auto& asset : file.assets) {
            if (asset.class_id == 74) {
                auto animation = recover_animation(asset, names);
                for (auto& curve : animation.curves) {
                    const auto& paths = context.names.at(file.member_path).paths;
                    if (const auto found = paths.find(curve.path); found != paths.end()) {
                        curve.path = found->second;
                    }
                }
                context.animations.emplace(AssetKey(file.member_path, asset.object.path_id),
                                           std::move(animation));
            }
        }
    }
    if (!sdk_root.empty()) {
        for (const auto name :
             {"com.vrchat.base/package.json", "com.vrchat.avatars/package.json", "manifest.json"}) {
            if (!std::filesystem::is_regular_file(sdk_root / name)) {
                throw Error("SDK root is not prepared: " + std::string(name));
            }
        }
        const auto relative = std::filesystem::weakly_canonical(destination)
                                  .lexically_relative(std::filesystem::canonical(sdk_root));
        if (!relative.empty() && *relative.begin() != "..") {
            throw Error("output cannot be inside SDK root");
        }
    }
    StagedDirectory staged(destination);
    const auto& staging = staged.path();
    {
        auto version = output_file(staging / "ProjectSettings/ProjectVersion.txt");
        version << "m_EditorVersion: 2022.3.22f1\nm_EditorVersionWithRevision: 2022.3.22f1 "
                   "(887be4894c44)\n";
        version.close();
        auto manifest = output_file(staging / "Packages/manifest.json");
        manifest << "{\"dependencies\":{\"com.unity.modules.animation\":\"1.0.0\",\"com.unity."
                    "modules.audio\":\"1.0.0\",\"com.unity."
                    "modules.assetbundle\":\"1.0.0\",\"com.unity."
                    "modules.physics\":\"1.0.0\",\"com.unity.modules.imgui\":\"1.0.0\",\"com.unity."
                    "modules.imageconversion\":\"1.0.0\",\"com.unity.modules.jsonserialize\":\"1.0."
                    "0\"}}\n";
        manifest.close();
        if (!sdk_root.empty()) {
            for (const auto name : {"com.vrchat.base", "com.vrchat.avatars"}) {
                std::filesystem::copy(sdk_root / name, staging / "Packages" / name,
                                      std::filesystem::copy_options::recursive);
            }
            std::filesystem::copy_file(sdk_root / "manifest.json",
                                       staging / "Packages/manifest.json",
                                       std::filesystem::copy_options::overwrite_existing);
        }
        for (const auto& [name, source] :
             {std::pair("VrcaValidation.cs", editor_resources::validation),
              std::pair("VrcaShaderValidation.cs", editor_resources::shader_validation),
              std::pair("VrcaShaderInputValidation.cs", editor_resources::shader_input_validation),
              std::pair("VrcaShaderEditing.cs", editor_resources::shader_editing),
              std::pair("VrcaMeshCache.cs", editor_resources::mesh_cache),
              std::pair("VrcaAnimationCache.cs", editor_resources::animation_cache),
              std::pair("VrcaShaderVariantFilter.cs", editor_resources::shader_filter)}) {
            auto editor = output_file(staging / "Assets/Editor" / name);
            editor << source;
        }
        std::set<std::string> external_shader_paths;
        std::vector<std::string> emitted_support_paths;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.class_id != 48) {
                    continue;
                }
                const auto recovered =
                    recover_project_shader(file, asset, inventory.source_hash, evidence.get());
                const auto key = AssetKey(file.member_path, asset.object.path_id);
                const auto source_bytes =
                    ByteView(reinterpret_cast<const std::uint8_t*>(recovered.source.data()),
                             recovered.source.size());
                context.shaders.emplace(
                    key,
                    ShaderExport{
                        recovered.byte_exact, recovered.diagnostic,
                        std::string(asset.value->find("m_ParsedForm")->find("m_Name")->string()),
                        sha256(source_bytes)});
                auto& location = context.locations.at(key);
                if (recovered.external_source) {
                    const auto& source = *recovered.external_source;
                    for (const auto& [other_key, other] : context.locations) {
                        if (other_key != key &&
                            (other.path == source.path || other.guid == source.asset_guid)) {
                            throw Error("compiled shader source collides with a recovered asset");
                        }
                    }
                    location.path = source.path;
                    location.guid = source.asset_guid;
                    external_shader_paths.insert(source.path);
                } else {
                    location.path.replace_extension(".shader");
                }
                location.file_id = 4800000;
                location.reference_type = 3;
                auto shader = output_file(staging / location.path);
                shader << recovered.source;
            }
        }
        if (!external_shader_paths.empty()) {
            std::set<std::string> withheld;
            for (const auto& [guid, source] : evidence->external_sources) {
                (void)guid;
                if (!external_shader_paths.contains(source.path)) {
                    withheld.insert(source.path);
                    withheld.insert(source.path + ".meta");
                }
            }
            for (const auto& [path, bytes] : evidence->source_files) {
                if (withheld.contains(path)) {
                    continue;
                }
                const auto destination = staging / path;
                if (std::filesystem::exists(destination)) {
                    if (read_file(destination) != bytes) {
                        throw Error("shader support file collides with a project file: " + path);
                    }
                    continue;
                }
                auto source = output_file(destination);
                source.write(reinterpret_cast<const char*>(bytes.data()),
                             std::streamsize(bytes.size()));
                emitted_support_paths.push_back(path);
            }
        }
        // Shader importer references must be fixed before serializing any dependent asset.
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.class_id == 91) {
                    const auto& location =
                        context.locations.at({file.member_path, asset.object.path_id});
                    const auto named =
                        apply_project_names(asset, context.names.at(file.member_path));
                    auto controller = recover_controller(
                        named,
                        [&](PPtr pointer) {
                            std::ostringstream reference;
                            write_pointer(reference, context, file, location, pointer);
                            return reference.str();
                        },
                        [&](std::uint32_t hash) {
                            const auto& paths = context.binding_names.at(file.member_path).paths;
                            const auto found = paths.find(hash);
                            if (found == paths.end()) {
                                throw Error("unresolved transform mask path hash " +
                                            std::to_string(hash));
                            }
                            ControllerTransformPath path{hash, found->second, found->second};
                            const auto& renamed = context.names.at(file.member_path).paths;
                            if (const auto target = renamed.find(path.source_path);
                                target != renamed.end()) {
                                path.exported_path = target->second;
                            }
                            return path;
                        },
                        &references);
                    context.controllers.emplace(AssetKey(file.member_path, asset.object.path_id),
                                                std::move(controller));
                }
            }
        }
        export_audio_resources(context, staging);
        if (!references.files.empty()) {
            auto names = output_file(staging / "Recovery/name-references.json");
            names << "{\"schema\":\"vrca.name-references\",\"version\":1,\"source_sha256\":"
                  << json_string(inventory.source_hash)
                  << ",\"runtime_parity\":\"unverified\",\"files\":[";
            for (std::size_t i = 0; i < references.files.size(); ++i) {
                const auto& source = references.files[i];
                if (i) {
                    names << ',';
                }
                names << "{\"input_sha256\":" << json_string(source.input_sha256)
                      << ",\"path\":" << json_string(source.path)
                      << ",\"sha256\":" << json_string(source.sha256) << '}';
            }
            const auto origins = [&](const std::set<std::size_t>& files) {
                names << ",\"file_indices\":[";
                bool first = true;
                for (const auto index : files) {
                    if (!first) {
                        names << ',';
                    }
                    first = false;
                    names << index;
                }
                names << "]}";
            };
            names << "],\"controller_machines\":[";
            bool first = true;
            for (const auto& [key, controller] : context.controllers) {
                for (const auto& reference : controller.name_references) {
                    if (!first) {
                        names << ',';
                    }
                    first = false;
                    names << "{\"member\":" << json_string(key.first)
                          << ",\"controller\":" << key.second
                          << ",\"source_hash\":" << reference.source_hash
                          << ",\"full_path\":" << json_string(reference.full_path)
                          << ",\"candidate_name\":" << json_string(reference.reference_name);
                    origins(references.controller_names.at(reference.reference_name));
                }
            }
            names << "],\"material_bindings\":[";
            first = true;
            for (const auto& [member, bindings] : context.binding_names) {
                for (const auto& [hash, property] : bindings.referenced_material_properties) {
                    auto identifier = property.substr(std::string_view("material.").size());
                    if (const auto component = identifier.find('.'); component != identifier.npos) {
                        identifier.resize(component);
                    }
                    if (!first) {
                        names << ',';
                    }
                    first = false;
                    names << "{\"member\":" << json_string(member)
                          << ",\"packed_attribute\":" << hash
                          << ",\"binding\":" << json_string(property)
                          << ",\"candidate_identifier\":" << json_string(identifier);
                    if (const auto direct = references.shader_identifiers.find(identifier);
                        direct != references.shader_identifiers.end()) {
                        names << ",\"origin_kind\":\"shader_identifier\"";
                        origins(direct->second);
                    } else {
                        names << ",\"origin_kind\":\"implicit_texture_transform\"";
                        origins(references.texture_transforms.at(identifier));
                    }
                }
            }
            names << "]}\n";
        }
        std::map<std::filesystem::path, std::vector<const Asset*>> grouped;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                const auto location =
                    context.locations.find({file.member_path, asset.object.path_id});
                if (location == context.locations.end() || location->second.path.empty()) {
                    continue;
                }
                grouped[location->second.path].push_back(&asset);
            }
            for (const auto& [path, assets] : grouped) {
                const auto& location =
                    context.locations.at({file.member_path, assets.front()->object.path_id});
                if (path.extension() != ".shader") {
                    auto asset_output = output_file(staging / path);
                    asset_output << "%YAML 1.1\n%TAG !u! tag:unity3d.com,2011:\n";
                    for (const auto* asset : assets) {
                        write_asset(asset_output,
                                    apply_project_names(*asset, context.names.at(file.member_path)),
                                    context, file, location);
                    }
                    asset_output.close();
                }
                if (!external_shader_paths.contains(path.generic_string())) {
                    write_meta(staging / path, location, path.extension() == ".prefab");
                }
            }
        }
        std::vector<MeshCacheLocation> mesh_caches;
        std::vector<CacheAssetLocation> animation_caches;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.class_id == 43 || asset.class_id == 74) {
                    const auto& location =
                        context.locations.at({file.member_path, asset.object.path_id});
                    auto& caches = asset.class_id == 43 ? mesh_caches : animation_caches;
                    caches.push_back(
                        {asset.object.path_id, location.path.generic_string(), location.guid});
                }
            }
        }
        export_mesh_cache_support(inventory, staging, mesh_caches);
        export_animation_cache_support(inventory, staging, animation_caches);
        for (std::size_t i = 0; i < bundle.members.size(); ++i) {
            auto raw =
                output_file(staging / "Recovery/RuntimeSources" / (std::to_string(i) + ".bin"));
            const auto bytes = bundle.view(bundle.members[i]);
            raw.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        }
        auto animations = output_file(staging / "Recovery/animations.json");
        animations << "{\"schema\":\"vrca.animation-recovery\",\"version\":1,\"clips\":[";
        bool first_animation = true;
        for (const auto& [key, recovered] : context.animations) {
            if (!first_animation) {
                animations << ',';
            }
            first_animation = false;
            animations << "{\"path_id\":" << key.second
                       << ",\"curve_count\":" << recovered.curves.size() << ",\"issues\":[";
            for (std::size_t i = 0; i < recovered.issues.size(); ++i) {
                if (i) {
                    animations << ',';
                }
                animations << json_string(recovered.issues[i]);
            }
            animations << "],\"generated_aliases\":[";
            for (std::size_t i = 0; i < recovered.aliases.size(); ++i) {
                if (i) {
                    animations << ',';
                }
                const auto& alias = recovered.aliases[i];
                animations
                    << "{\"kind\":"
                    << json_string(alias.kind == AnimationAliasKind::transform_path
                                       ? "transform_path"
                                       : "blend_shape")
                    << ",\"source_hash\":" << alias.source_hash
                    << ",\"generated_name\":" << json_string(alias.generated_name)
                    << ",\"original_name_available\":false,\"runtime_parity\":\"unverified\"}";
            }
            animations << "]}";
        }
        animations << "]}\n";
        animations.close();
        auto controllers = output_file(staging / "Recovery/controllers.json");
        controllers << "{\"schema\":\"vrca.controller-recovery\",\"version\":2,\"runtime_parity\":"
                       "\"unverified\",\"controllers\":[";
        bool first_controller = true;
        for (const auto& [key, recovered] : context.controllers) {
            if (!first_controller) {
                controllers << ',';
            }
            first_controller = false;
            controllers << "{\"path_id\":" << key.second << ",\"layers\":" << recovered.layers
                        << ",\"states\":" << recovered.states
                        << ",\"blend_trees\":" << recovered.blend_trees << ",\"exported_sha256\":"
                        << json_string(sha256(read_file(staging / context.locations.at(key).path)))
                        << ",\"mask_paths\":[";
            for (std::size_t i = 0; i < recovered.mask_paths.size(); ++i) {
                const auto& path = recovered.mask_paths[i];
                if (i) {
                    controllers << ',';
                }
                controllers << "{\"source_hash\":" << path.source_hash
                            << ",\"source_path\":" << json_string(path.source_path)
                            << ",\"exported_path\":" << json_string(path.exported_path) << '}';
            }
            controllers << "],\"issues\":[]}";
        }
        controllers << "]}\n";
        controllers.close();
        if (evidence) {
            const auto compiled_bytes = read_file(shader_evidence / "shaders");
            if (sha256(compiled_bytes) != evidence->inventory.source_hash) {
                throw Error("shader compilation evidence changed during conversion");
            }
            auto compiled = output_file(staging / "Recovery/ShaderEvidence/shaders");
            compiled.write(reinterpret_cast<const char*>(compiled_bytes.data()),
                           std::streamsize(compiled_bytes.size()));
            compiled.close();
            auto ledger = output_file(staging / "Recovery/ShaderEvidence/recovery-evidence.tsv");
            ledger << "vrca.shader-build-evidence\t" << (evidence->external_sources.empty() ? 1 : 2)
                   << "\nsource_sha256\t" << inventory.source_hash << "\nbundle_sha256\t"
                   << evidence->inventory.source_hash << '\n';
            for (const auto& [guid, hash] : evidence->source_hashes) {
                ledger << "shader\t" << guid << '\t' << hash << '\n';
            }
            if (!evidence->external_sources.empty()) {
                ledger << "compiler\t" << evidence->compiler_identity << '\n';
                for (const auto& [guid, source] : evidence->external_sources) {
                    ledger << "external\t" << guid << '\t' << source.path << '\t'
                           << source.asset_guid << '\n';
                }
                for (const auto& [path, bytes] : evidence->source_files) {
                    ledger << "file\t" << path << '\t' << sha256(bytes) << '\n';
                    auto snapshot = output_file(staging / "Recovery/ShaderEvidence/Sources" / path);
                    snapshot.write(reinterpret_cast<const char*>(bytes.data()),
                                   std::streamsize(bytes.size()));
                }
            }
            ledger.close();
        }
        auto shaders = output_file(staging / "Recovery/shaders.json");
        const bool all_shaders_exact =
            !context.shaders.empty() &&
            std::all_of(context.shaders.begin(), context.shaders.end(),
                        [](const auto& entry) { return entry.second.byte_exact; });
        shaders << "{\"schema\":\"vrca.project-shaders\",\"version\":2,\"source_sha256\":"
                << json_string(inventory.source_hash)
                << ",\"byte_exact\":" << (all_shaders_exact ? "true" : "false")
                << ",\"evidence_directory\":"
                << (evidence ? json_string("Recovery/ShaderEvidence") : "null")
                << ",\"evidence_bundle_sha256\":"
                << (evidence ? json_string(evidence->inventory.source_hash) : "null") << ','
                << "\"shaders\":[";
        bool first_shader = true;
        for (const auto& [key, shader] : context.shaders) {
            if (!first_shader) {
                shaders << ',';
            }
            first_shader = false;
            const auto& location = context.locations.at(key);
            shaders << "{\"member\":" << json_string(key.first) << ",\"path_id\":" << key.second
                    << ",\"name\":" << json_string(shader.name)
                    << ",\"source_emitted\":true,\"mode\":"
                    << json_string(shader.byte_exact ? "verified" : "dummy")
                    << ",\"byte_exact\":" << (shader.byte_exact ? "true" : "false")
                    << ",\"emitted_source_sha256\":" << json_string(shader.source_hash)
                    << ",\"asset_path\":" << json_string(location.path.generic_string())
                    << ",\"source_guid\":"
                    << json_string(source_asset_guid(inventory.source_hash, key.first, key.second))
                    << ",\"file_id\":" << location.file_id
                    << ",\"diagnostic\":" << json_string(shader.diagnostic) << '}';
        }
        shaders << "]}\n";
        shaders.close();
        auto editing = output_file(staging / "Recovery/shader-editing.json");
        editing << "{\"schema\":\"vrca.shader-editing\",\"version\":1,\"shaders\":[";
        bool first_editing = true;
        for (const auto& [key, shader] : context.shaders) {
            if (!shader.byte_exact || !shader.name.starts_with("Hidden/Locked/")) {
                continue;
            }
            const auto bytes = read_file(staging / context.locations.at(key).path);
            const std::string source(bytes.begin(), bytes.end());
            const auto parsed = inspect_shader_source(source);
            if (!parsed || !parsed->property_content) {
                throw Error("verified locked shader has no editable Properties block");
            }
            const auto [begin, length] = *parsed->property_content;
            const auto suffix = ByteView(bytes).subspan(begin + length + 1);
            if (!first_editing) {
                editing << ',';
            }
            first_editing = false;
            editing << "{\"path_id\":" << key.second << ",\"name\":" << json_string(shader.name)
                    << ",\"body_sha256\":" << json_string(sha256(suffix))
                    << ",\"properties\":" << json_string(source.substr(begin, length)) << '}';
        }
        editing << "]}\n";
        editing.close();
        if (!external_shader_paths.empty()) {
            auto request = output_file(staging / "Recovery/shader-source-request.json");
            request << "{\"source_sha256\":" << json_string(inventory.source_hash)
                    << ",\"library_roots\":[";
            for (std::size_t i = 0; i < emitted_support_paths.size(); ++i) {
                if (i) {
                    request << ',';
                }
                request << json_string(emitted_support_paths[i]);
            }
            request << "],\"source_roots\":[";
            bool first = true;
            for (const auto& [key, shader] : context.shaders) {
                if (!shader.byte_exact) {
                    continue;
                }
                if (!first) {
                    request << ',';
                }
                first = false;
                request << "{\"target_guid\":"
                        << json_string(
                               source_asset_guid(inventory.source_hash, key.first, key.second))
                        << ",\"path_id\":" << key.second << ",\"name\":" << json_string(shader.name)
                        << ",\"asset_path\":"
                        << json_string(context.locations.at(key).path.generic_string()) << '}';
            }
            request << "]}\n";
        }
        auto rules = output_file(staging / "Recovery/shader-variants.json");
        std::map<std::int64_t, std::string> shader_guids;
        std::set<std::int64_t> dummy_shaders;
        for (const auto& [key, shader] : context.shaders) {
            shader_guids.emplace(key.second, context.locations.at(key).guid);
            if (!shader.byte_exact) {
                dummy_shaders.insert(key.second);
            }
        }
        write_shader_variant_rules(rules, inventory, shader_guids, dummy_shaders);
        rules.close();
        auto report = output_file(staging / "Recovery/conversion.json");
        report << "{\"schema\":\"vrca.conversion\",\"version\":1,\"source_sha256\":"
               << json_string(inventory.source_hash)
               << ",\"complete\":false,\"exported_files\":" << grouped.size()
               << ",\"unity_import\":\"unverified\",\"shader_recompilation\":\"unverified\","
               << "\"animation_reconstruction\":\"partial-unverified\",\"controller_"
                  "reconstruction\":\"editable-unverified\",\"source_unchanged\":true,\"unresolved_"
                  "scripts\":[";
        for (std::size_t i = 0; i < context.unresolved_scripts.size(); ++i) {
            if (i != 0) {
                report << ',';
            }
            report << json_string(context.unresolved_scripts[i]);
        }
        report << "],\"prefabs\":[";
        bool first_prefab = true;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.class_id != 1 || asset.root_game_object != asset.object.path_id) {
                    continue;
                }
                if (!first_prefab) {
                    report << ',';
                }
                first_prefab = false;
                const auto& location =
                    context.locations.at({file.member_path, asset.object.path_id});
                report << "{\"source_id\":" << asset.object.path_id
                       << ",\"name\":" << json_string(asset.name) << ",\"exported_name\":"
                       << json_string(
                              context.names.at(file.member_path).objects.at(asset.object.path_id))
                       << ",\"asset_path\":" << json_string(location.path.generic_string())
                       << ",\"guid\":" << json_string(location.guid)
                       << ",\"name_matches_filename\":"
                       << (asset.name == location.path.stem().string() ? "true" : "false") << '}';
            }
        }
        report << "]}\n";
        report.close();
        auto paths = output_file(staging / "Recovery/asset-paths.tsv");
        paths << "vrca.asset-paths\t1\n";
        for (const auto& [key, location] : context.locations) {
            if (!location.path.empty()) {
                paths << key.second << '\t' << location.file_id << '\t' << location.guid << '\t'
                      << location.path.generic_string() << '\n';
            }
        }
        paths.close();
        auto asset_identities = output_file(staging / "Recovery/asset-identities.tsv");
        asset_identities << "vrca.asset-identities\t1\nsource_sha256\t" << inventory.source_hash
                         << '\n';
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                const auto location =
                    context.locations.find({file.member_path, asset.object.path_id});
                if (location == context.locations.end() || location->second.path.empty() ||
                    (is_component(asset) &&
                     (asset.class_id != 1 || asset.object.path_id != asset.root_game_object))) {
                    continue;
                }
                asset_identities << asset.object.path_id << '\t' << asset.class_id << '\t'
                                 << location->second.path.generic_string() << '\n';
            }
        }
        asset_identities.close();
        auto name_report = output_file(staging / "Recovery/names.json");
        name_report << "{\"schema\":\"vrca.project-names\",\"version\":1,\"source_sha256\":"
                    << json_string(inventory.source_hash)
                    << ",\"preserve_name_ids\":" << (options.preserve_name_ids ? "true" : "false")
                    << ",\"name_provenance\":\"presentation cleanup; original names retained in "
                       "inventory\",\"objects\":[";
        bool first_name = true;
        for (const auto& file : inventory.files) {
            const auto& names = context.names.at(file.member_path);
            for (const auto& asset : file.assets) {
                const auto& name = names.objects.at(asset.object.path_id);
                if (name == asset.name) {
                    continue;
                }
                if (!first_name) {
                    name_report << ',';
                }
                first_name = false;
                name_report << "{\"member\":" << json_string(file.member_path)
                            << ",\"path_id\":" << asset.object.path_id
                            << ",\"original\":" << json_string(asset.name)
                            << ",\"exported\":" << json_string(name) << '}';
            }
        }
        name_report << "],\"hierarchy_paths\":[";
        bool first_path = true;
        for (const auto& file : inventory.files) {
            for (const auto& [source, target] : context.names.at(file.member_path).paths) {
                if (source == target) {
                    continue;
                }
                if (!first_path) {
                    name_report << ',';
                }
                first_path = false;
                name_report << "{\"member\":" << json_string(file.member_path)
                            << ",\"original\":" << json_string(source)
                            << ",\"exported\":" << json_string(target)
                            << ",\"original_crc32\":" << unity_crc32(source)
                            << ",\"exported_crc32\":" << unity_crc32(target) << '}';
            }
        }
        name_report << "]}\n";
        name_report.close();
        auto identities = output_file(staging / "Recovery/material-identities.json");
        identities << "{\"schema\":\"vrca.material-identities\",\"version\":1,"
                      "\"provenance\":\"singleton AllLockedGUIDS, matching locked shader suffix "
                      "and unique material reference\",\"materials\":[";
        bool first_identity = true;
        for (const auto& [key, guid] : context.material_guids) {
            if (!first_identity) {
                identities << ',';
            }
            first_identity = false;
            identities << "{\"member\":" << json_string(key.first) << ",\"path_id\":" << key.second
                       << ",\"guid\":" << json_string(guid) << '}';
        }
        identities << "]}\n";
        identities.close();
        auto inventory_output = output_file(staging / "Recovery/inventory.json");
        write_inventory_json(inventory_output, bundle, inventory);
        inventory_output.close();
        if (sha256(read_file(source_path)) != inventory.source_hash) {
            throw Error("source file changed during conversion");
        }
        staged.publish();
    }
}
} // namespace vrca
