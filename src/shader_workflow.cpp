// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_workflow.hpp"
#include "unity_common_bridge.h"
#include "vrca/publication.hpp"
#include "vrca/shader_catalog.hpp"
#include "vrca/shader_export.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

namespace vrca {
namespace {
std::ofstream create_file(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    return output;
}
std::int64_t integer(std::string_view text) {
    std::int64_t result = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (error != std::errc() || end != text.data() + text.size()) {
        throw Error("invalid shader workflow object ID");
    }
    return result;
}
std::vector<std::string> columns(const std::string& line, std::size_t count) {
    std::vector<std::string> result;
    std::size_t at = 0;
    while (true) {
        const auto end = line.find('\t', at);
        result.push_back(line.substr(at, end == line.npos ? end : end - at));
        if (end == line.npos) {
            break;
        }
        at = end + 1;
    }
    if (result.size() != count || line.size() > 8192) {
        throw Error("invalid shader workflow table row");
    }
    return result;
}
struct AssetPath {
    std::int64_t file_id;
    std::string path;
};
std::map<std::int64_t, AssetPath> asset_paths(const std::filesystem::path& project) {
    const auto bytes = read_file(project / "Recovery/asset-paths.tsv");
    if (bytes.size() > 16 * 1024 * 1024) {
        throw Error("asset path report exceeds the byte budget");
    }
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    std::string line;
    if (!std::getline(input, line) || line != "vrca.asset-paths\t1") {
        throw Error("asset path report is missing");
    }
    std::map<std::int64_t, AssetPath> result;
    while (std::getline(input, line)) {
        const auto fields = columns(line, 4);
        const auto path = shader_input_path(fields[3]);
        if (!path.starts_with("Assets/") ||
            !result.emplace(integer(fields[0]), AssetPath{integer(fields[1]), path}).second) {
            throw Error("duplicate or invalid exported asset path");
        }
    }
    return result;
}
void run_editor(const std::filesystem::path& editor, const std::filesystem::path& project,
                std::string method, const std::filesystem::path& log) {
    const std::vector<std::string> arguments = {std::filesystem::absolute(editor).string(),
                                                "-batchmode",
                                                "-nographics",
                                                "-quit",
                                                "-projectPath",
                                                project.string(),
                                                "-buildTarget",
                                                "Win64",
                                                "-executeMethod",
                                                std::move(method),
                                                "-logFile",
                                                log.string()};
    std::vector<const char*> pointers;
    for (const auto& argument : arguments) {
        pointers.push_back(argument.c_str());
    }
    pointers.push_back(nullptr);
    int exit_code = -1;
    const auto status = vrca_process_run(pointers.data(), 1800000, &exit_code);
    if (status != 0 || exit_code != 0) {
        if (std::filesystem::is_regular_file(log)) {
            std::ifstream input(log, std::ios::binary | std::ios::ate);
            const auto length = input.tellg();
            input.seekg(length > 65536 ? length - std::streamoff(65536) : std::streampos(0));
            std::cerr << input.rdbuf();
        }
        throw Error(
            "Unity shader workflow failed: " + std::string(vrca_process_status_name(status)) +
            ", exit=" + std::to_string(exit_code));
    }
}
void write_plan(const Inventory& inventory, const std::filesystem::path& project,
                const ShaderInputPlan& plan) {
    const auto assets = asset_paths(project);
    auto output = create_file(project / "Recovery/shader-input-plan.json");
    output << "{\"source_sha256\":" << json_string(inventory.source_hash) << ",\"roots\":[";
    for (std::size_t index = 0; index < plan.selections.size(); ++index) {
        const auto& root = plan.selections[index];
        if (index) {
            output << ',';
        }
        std::string material_path;
        if (root.requires_lock) {
            const auto found = assets.find(root.material_id);
            if (found == assets.end()) {
                throw Error("locked shader material was not exported");
            }
            material_path = "Assets/ShaderInputMaterials/" + std::to_string(root.path_id) + ".mat";
            const auto bytes = read_file(project / found->second.path);
            auto material = create_file(project / material_path);
            material.write(reinterpret_cast<const char*>(bytes.data()),
                           std::streamsize(bytes.size()));
            material.close();
            auto meta = create_file(project / (material_path + ".meta"));
            meta << "fileFormatVersion: 2\nguid: " << root.material_guid
                 << "\nNativeFormatImporter:\n  externalObjects: {}\n  mainObjectFileID: "
                 << found->second.file_id
                 << "\n  userData: \n  assetBundleName: \n  assetBundleVariant: \n";
        }
        output << "{\"path_id\":" << root.path_id
               << ",\"target_guid\":" << json_string(root.target_guid)
               << ",\"name\":" << json_string(root.name)
               << ",\"asset_path\":" << json_string(root.asset_path)
               << ",\"material_path\":" << json_string(material_path)
               << ",\"keywords\":" << json_string(root.keywords)
               << ",\"material_guid\":" << json_string(root.material_guid)
               << ",\"requires_lock\":" << (root.requires_lock ? "true" : "false") << '}';
    }
    output << "]}\n";
}
void bind_sources(const Inventory& inventory, const std::filesystem::path& project,
                  const ShaderInputPlan& plan) {
    const auto bytes = read_file(project / "Recovery/shader-selected.tsv");
    if (bytes.size() > 16 * 1024 * 1024) {
        throw Error("shader selection report exceeds the byte budget");
    }
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    std::string line;
    if (!std::getline(input, line) || line != "vrca.shader-selected\t1") {
        throw Error("shader selection report is missing");
    }
    std::map<std::int64_t, std::string> selected;
    while (std::getline(input, line)) {
        const auto fields = columns(line, 2);
        const auto path = shader_input_path(fields[1]);
        if (!path.starts_with("Assets/") || !path.ends_with(".shader") ||
            !selected.emplace(integer(fields[0]), path).second) {
            throw Error("invalid or repeated selected shader");
        }
    }
    if (selected.size() != plan.selections.size()) {
        throw Error("shader preparation did not select every requested target");
    }
    std::vector<std::string> support;
    for (const auto& path : plan.installed_paths) {
        if (std::filesystem::exists(project / path)) {
            support.push_back(path);
        } else if (!path.ends_with(".meta") ||
                   std::filesystem::exists(project / path.substr(0, path.size() - 5))) {
            throw Error("Unity preparation removed a supplied shader source or dependency: " +
                        path);
        }
        // Unity deletes orphaned metadata when an input snapshot has no matching
        // non-source asset. Such metas cannot participate in shader compilation.
    }
    auto request = create_file(project / "Recovery/shader-source-request.json");
    constexpr std::string_view profile_path = "Assets/Editor/shader-editing-profiles.tsv";
    std::ofstream profiles;
    if (std::any_of(plan.selections.begin(), plan.selections.end(),
                    [](const auto& root) { return root.requires_lock; })) {
        if (std::filesystem::exists(project / profile_path)) {
            throw Error("generated shader editing profile collides with a supplied file");
        }
        profiles = create_file(project / profile_path);
        profiles << "vrca.shader-editing-profiles\t1\n";
        support.emplace_back(profile_path);
    }
    request << "{\"source_sha256\":" << json_string(inventory.source_hash) << ",\"source_roots\":[";
    bool first = true;
    for (const auto& root : plan.selections) {
        auto path = selected.at(root.path_id);
        if (root.requires_lock) {
            // A lock optimizer may reuse one generated shader for equal materials.
            // Give each original shader identity an isolated source/include copy.
            const auto parent = std::filesystem::path(path).parent_path();
            const auto snapshot = read_shader_input(project / parent);
            const auto destination = "Assets/ShaderInputGenerated/" + std::to_string(root.path_id);
            for (const auto& file : snapshot.files) {
                if (file.path.ends_with(".meta")) {
                    continue;
                }
                auto output = create_file(project / destination / file.path);
                output.write(reinterpret_cast<const char*>(file.bytes.data()),
                             std::streamsize(file.bytes.size()));
                support.push_back(destination + '/' + file.path);
            }
            path = destination + '/' + std::filesystem::path(path).filename().generic_string();
            const auto identity =
                inventory.source_hash + ":shader-input:" + std::to_string(root.path_id);
            const auto guid =
                sha256(ByteView(reinterpret_cast<const std::uint8_t*>(identity.data()),
                                identity.size()))
                    .substr(0, 32);
            auto meta = create_file(project / (path + ".meta"));
            meta << "fileFormatVersion: 2\nguid: " << guid
                 << "\nShaderImporter:\n  externalObjects: {}\n  defaultTextures: []\n  "
                    "nonModifiableTextures: []\n  userData: \n  assetBundleName: \n  "
                    "assetBundleVariant: \n";
            support.push_back(path + ".meta");
        }
        const Asset* original = nullptr;
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.object.path_id == root.path_id && asset.class_id == 48) {
                    original = &asset;
                }
            }
        }
        if (!original) {
            throw Error("selected shader has no original object");
        }
        const auto source = read_file(project / path);
        if (root.requires_lock) {
            const std::string text(source.begin(), source.end());
            const auto parsed = inspect_shader_source(text);
            if (!parsed || !parsed->property_content) {
                throw Error("optimized shader has no Properties block");
            }
            const auto [begin, length] = *parsed->property_content;
            profiles << root.path_id << '\t' << sha256(ByteView(source).subspan(begin, length))
                     << '\n';
        }
        const auto restored =
            restore_shader_identity(std::string(source.begin(), source.end()), *original);
        auto output = create_file(project / path);
        output << restored;
        output.close();
        if (!first) {
            request << ',';
        }
        first = false;
        request << "{\"path_id\":" << root.path_id
                << ",\"target_guid\":" << json_string(root.target_guid)
                << ",\"name\":" << json_string(root.name) << ",\"asset_path\":" << json_string(path)
                << '}';
    }
    request << "],\"library_roots\":[";
    if (profiles.is_open()) {
        profiles.close();
    }
    for (std::size_t index = 0; index < support.size(); ++index) {
        if (index) {
            request << ',';
        }
        request << json_string(support[index]);
    }
    request << "]}\n";
}
} // namespace
void export_with_shader_inputs(const Bundle& bundle, const Inventory& inventory,
                               const std::filesystem::path& output, const ScriptMap& scripts,
                               const std::filesystem::path& sdk_root,
                               const std::filesystem::path& source_path,
                               const std::vector<std::filesystem::path>& shader_inputs,
                               const std::filesystem::path& unity_editor, ProjectOptions options) {
    if (sdk_root.empty() || !std::filesystem::is_regular_file(unity_editor)) {
        throw Error("supplied shader compilation requires --sdk-root and an existing "
                    "--unity-editor executable");
    }
    for (const auto& input : shader_inputs) {
        if (!std::filesystem::is_directory(input)) {
            continue;
        }
        const auto relative = std::filesystem::weakly_canonical(output).lexically_relative(
            std::filesystem::canonical(input));
        if (!relative.empty() && *relative.begin() != "..") {
            throw Error("output cannot be inside an immutable shader input folder");
        }
    }
    StagedDirectory staged(output);
    for (const auto& input : shader_inputs) {
        if (std::find(options.reference_inputs.begin(), options.reference_inputs.end(), input) ==
            options.reference_inputs.end()) {
            options.reference_inputs.push_back(input);
        }
    }
    const auto project = staged.path() / "ShaderValidationProject";
    std::cerr << "Preparing an isolated supplied-shader validation project\n";
    export_project(bundle, inventory, project, scripts, sdk_root, source_path, {}, options);
    const auto plan = install_shader_inputs(inventory, shader_inputs, project);
    write_plan(inventory, project, plan);
    std::cerr << "Reconstructing supplied shader locks\n";
    run_editor(unity_editor, project, "VrcaShaderInputValidation.Prepare",
               staged.path() / "shader-prepare.log");
    bind_sources(inventory, project, plan);
    std::cerr << "Compiling supplied sources for complete byte comparison\n";
    run_editor(unity_editor, project, "VrcaShaderInputValidation.Build",
               staged.path() / "shader-compile.log");
    const auto recovered = staged.path() / "RecoveredProject";
    export_project(bundle, inventory, recovered, scripts, sdk_root, source_path,
                   project / "ShaderInputBundles", options);
    {
        auto provenance = create_file(recovered / "Recovery/ShaderInputs/inputs.json");
        provenance << plan.provenance_json;
    }
    std::filesystem::remove_all(project);
    std::vector<std::filesystem::path> entries;
    for (const auto& entry : std::filesystem::directory_iterator(recovered)) {
        entries.push_back(entry.path());
    }
    for (const auto& entry : entries) {
        std::filesystem::rename(entry, staged.path() / entry.filename());
    }
    std::filesystem::remove(recovered);
    std::filesystem::remove(staged.path() / "shader-prepare.log");
    std::filesystem::remove(staged.path() / "shader-compile.log");
    staged.publish();
}
} // namespace vrca
