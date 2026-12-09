// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/animation.hpp"
#include "vrca/animation_compare.hpp"
#include "vrca/controller_compare.hpp"
#include "vrca/inventory.hpp"
#include "vrca/project.hpp"
#include "vrca/publication.hpp"
#include "vrca/shader_catalog.hpp"
#include "vrca/shader_compare.hpp"
#include "vrca/shader_workflow.hpp"
#include "vrca/shaders.hpp"
#include <charconv>
#include <fstream>
#include <iostream>
#include <set>

static int run(int argc, char** argv) {
    if (argc < 2 || std::string_view(argv[1]) == "--help") {
        std::cout
            << "Usage:\n"
               "  vrca inspect BUNDLE [--match TEXT]\n"
               "  vrca object BUNDLE --id PATH_ID [--member MEMBER]\n"
               "  vrca animations BUNDLE\n"
               "  vrca dump BUNDLE --out NEW_DIRECTORY\n"
               "  vrca shaders BUNDLE --out NEW_DIRECTORY\n"
               "  vrca shader-inputs BUNDLE --input FOLDER_OR_ARCHIVE [--input PATH ...] "
               "--out NEW_DIRECTORY\n"
               "  vrca convert BUNDLE --out NEW_PROJECT [--sdk-root DIRECTORY] [--script-map "
               "FILE] [--shader-evidence DIRECTORY] [--shader-input PATH ... --unity-editor "
               "EXECUTABLE] [--reference-input FOLDER_OR_ARCHIVE ...] [--preserve-name-ids]\n"
               "  vrca compare-controllers SOURCE --rebuilt BUNDLE [--rebuilt BUNDLE ...] "
               "[--project DIRECTORY]\n"
               "  vrca compare-animations SOURCE --rebuilt BUNDLE [--rebuilt BUNDLE ...] "
               "--project DIRECTORY\n"
               "  vrca compare-shaders SOURCE --rebuilt BUNDLE [--rebuilt BUNDLE ...] [--project "
               "DIRECTORY]\n\n"
               "Inspection reports stored member/container paths and hierarchy paths separately.\n"
               "Exit codes: 0 checked successfully; 1 error; 2 usage; 3 incomplete or "
               "mismatched.\n";
        return argc < 2 ? 2 : 0;
    }
    if (argc < 3) {
        throw vrca::Error("missing bundle path");
    }
    const std::string_view command = argv[1];
    if (command == "compare-controllers" || command == "compare-shaders" ||
        command == "compare-animations") {
        std::vector<vrca::Bundle> rebuilt_bundles;
        std::vector<vrca::Inventory> rebuilt;
        std::filesystem::path project;
        for (int i = 3; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--project" && i + 1 < argc && project.empty()) {
                project = argv[++i];
                continue;
            }
            if (std::string_view(argv[i]) != "--rebuilt" || i + 1 >= argc) {
                throw vrca::Error(std::string(command) + " requires --rebuilt BUNDLE options");
            }
            const auto bytes = vrca::read_file(argv[++i]);
            rebuilt_bundles.push_back(vrca::read_bundle(bytes));
            rebuilt.push_back(vrca::inspect_bundle(rebuilt_bundles.back(), vrca::sha256(bytes)));
        }
        if (rebuilt.empty()) {
            throw vrca::Error(std::string(command) + " requires --rebuilt BUNDLE");
        }
        if (command == "compare-animations" && project.empty()) {
            throw vrca::Error("compare-animations requires --project DIRECTORY");
        }
        const auto bytes = vrca::read_file(argv[2]);
        const auto bundle = vrca::read_bundle(bytes);
        const auto source = vrca::inspect_bundle(bundle, vrca::sha256(bytes));
        const auto identities =
            project.empty() ? std::optional<vrca::ProjectIdentities>{}
                            : vrca::read_project_identities(
                                  project / "Recovery/asset-identities.tsv", source.source_hash);
        bool equal = false;
        if (command == "compare-animations") {
            equal = vrca::compare_animation_bundles(std::cout, source, rebuilt, *identities);
        } else if (command == "compare-shaders") {
            equal = vrca::compare_shader_bundles(std::cout, source, rebuilt,
                                                 identities ? &*identities : nullptr);
        } else {
            equal = vrca::compare_controller_bundles(std::cout, source, rebuilt,
                                                     identities ? &*identities : nullptr);
        }
        return equal ? 0 : 3;
    }
    if (command != "inspect" && command != "object" && command != "convert" &&
        command != "shaders" && command != "shader-inputs" && command != "dump" &&
        command != "animations") {
        throw vrca::Error("unknown command");
    }
    std::string_view match;
    std::filesystem::path output;
    std::filesystem::path script_map;
    std::filesystem::path sdk_root;
    std::filesystem::path shader_evidence;
    std::filesystem::path unity_editor;
    std::vector<std::filesystem::path> shader_inputs;
    std::optional<std::int64_t> path_id;
    vrca::ProjectOptions project_options;
    std::string_view member;
    std::set<std::string_view> seen_options;
    for (int i = 3; i < argc; ++i) {
        const std::string_view option = argv[i];
        const bool allowed =
            (command == "inspect" && option == "--match") ||
            (command == "object" && (option == "--id" || option == "--member")) ||
            ((command == "convert" || command == "shaders" || command == "dump" ||
              command == "shader-inputs") &&
             option == "--out") ||
            (command == "shader-inputs" && option == "--input") ||
            (command == "convert" &&
             (option == "--script-map" || option == "--sdk-root" || option == "--shader-evidence" ||
              option == "--preserve-name-ids" || option == "--reference-input"));
        const bool shader_option =
            command == "convert" && (option == "--shader-input" || option == "--unity-editor");
        if ((!allowed && !shader_option) ||
            (option != "--input" && option != "--shader-input" && option != "--reference-input" &&
             !seen_options.insert(option).second)) {
            throw vrca::Error("unsupported or duplicate option for " + std::string(command) + ": " +
                              std::string(option));
        }
        if (option == "--preserve-name-ids") {
            project_options.preserve_name_ids = true;
        } else if ((option == "--match" || option == "--id" || option == "--out" ||
                    option == "--script-map" || option == "--sdk-root" || option == "--member" ||
                    option == "--shader-evidence" || option == "--input" ||
                    option == "--shader-input" || option == "--unity-editor" ||
                    option == "--reference-input") &&
                   i + 1 < argc) {
            const std::string_view argument = argv[++i];
            if (option == "--match") {
                match = argument;
            } else if (option == "--member") {
                member = argument;
            } else if (option == "--out") {
                output = argument;
            } else if (option == "--sdk-root") {
                sdk_root = argument;
            } else if (option == "--script-map") {
                script_map = argument;
            } else if (option == "--shader-evidence") {
                shader_evidence = argument;
            } else if (option == "--input" || option == "--shader-input") {
                shader_inputs.emplace_back(argument);
            } else if (option == "--unity-editor") {
                unity_editor = argument;
            } else if (option == "--reference-input") {
                project_options.reference_inputs.emplace_back(argument);
            } else {
                std::int64_t value;
                const auto [end, error] =
                    std::from_chars(argument.data(), argument.data() + argument.size(), value);
                if (error != std::errc() || end != argument.data() + argument.size()) {
                    throw vrca::Error("invalid signed 64-bit PathID");
                }
                path_id = value;
            }
        } else {
            throw vrca::Error("unknown or incomplete option: " + std::string(option));
        }
    }
    const auto bytes = vrca::read_file(argv[2]);
    const auto bundle = vrca::read_bundle(bytes);
    const auto inventory = vrca::inspect_bundle(bundle, vrca::sha256(bytes));
    if (command == "shader-inputs") {
        if (output.empty() || shader_inputs.empty()) {
            throw vrca::Error("shader-inputs requires --input and a new --out directory");
        }
        vrca::export_shader_input_catalog(inventory, shader_inputs, output);
        std::cout << "Shader sources catalogued. Byte equality requires compilation.\n";
        return 0;
    }
    if (command == "animations") {
        std::cout << "{\"schema\":\"vrca.animation-recovery\",\"version\":1,\"clips\":[";
        bool first = true;
        std::size_t incomplete = 0;
        for (const auto& file : inventory.files) {
            const auto names = vrca::collect_animation_names(file);
            for (const auto& asset : file.assets) {
                if (asset.class_id != 74) {
                    continue;
                }
                if (!first) {
                    std::cout << ',';
                }
                first = false;
                std::cout << "{\"path_id\":" << asset.object.path_id
                          << ",\"name\":" << vrca::json_string(asset.name);
                try {
                    const auto recovered = vrca::recover_animation(asset, names);
                    incomplete += !recovered.issues.empty();
                    std::cout << ",\"curve_count\":" << recovered.curves.size() << ",\"issues\":[";
                    for (std::size_t i = 0; i < recovered.issues.size(); ++i) {
                        if (i) {
                            std::cout << ',';
                        }
                        std::cout << vrca::json_string(recovered.issues[i]);
                    }
                    std::cout << ']';
                } catch (const vrca::Error& error) {
                    ++incomplete;
                    std::cout << ",\"error\":" << vrca::json_string(error.what());
                }
                std::cout << '}';
            }
        }
        std::cout << "],\"incomplete_clips\":" << incomplete << "}\n";
        return incomplete ? 3 : 0;
    }
    if (command == "dump") {
        if (output.empty()) {
            throw vrca::Error("dump requires a new --out directory");
        }
        vrca::StagedDirectory staged(output);
        for (std::size_t i = 0; i < inventory.files.size(); ++i) {
            const auto& file = inventory.files[i];
            const auto directory = staged.path() / std::to_string(i);
            std::filesystem::create_directory(directory);
            for (const auto& asset : file.assets) {
                if (!asset.value) {
                    continue;
                }
                std::ofstream stream(directory / (std::to_string(asset.object.path_id) + ".json"));
                stream.exceptions(std::ios::failbit | std::ios::badbit);
                vrca::write_value_json(stream, *asset.value);
                stream << '\n';
            }
        }
        std::ofstream report(staged.path() / "inventory.json");
        report.exceptions(std::ios::failbit | std::ios::badbit);
        vrca::write_inventory_json(report, bundle, inventory);
        report.close();
        staged.publish();
        return inventory.failed_objects == 0 ? 0 : 1;
    }
    if (command == "shaders") {
        if (output.empty()) {
            throw vrca::Error("shaders requires --out");
        }
        vrca::export_shader_candidates(inventory, output);
        return 3;
    }
    if (command == "convert") {
        if (output.empty()) {
            throw vrca::Error("convert requires --out");
        }
        if (script_map.empty() && !sdk_root.empty()) {
            script_map = sdk_root / "script-map.tsv";
        }
        const auto scripts =
            script_map.empty() ? vrca::ScriptMap{} : vrca::read_script_map(script_map);
        if (!shader_inputs.empty()) {
            if (!shader_evidence.empty()) {
                throw vrca::Error(
                    "choose supplied shader inputs or an existing shader evidence directory");
            }
            vrca::export_with_shader_inputs(bundle, inventory, output, scripts, sdk_root, argv[2],
                                            shader_inputs, unity_editor, project_options);
        } else {
            if (!unity_editor.empty()) {
                throw vrca::Error("--unity-editor requires --shader-input");
            }
            vrca::export_project(bundle, inventory, output, scripts, sdk_root, argv[2],
                                 shader_evidence, project_options);
        }
        std::cout
            << "Project candidate exported. Validation is pending; see Recovery/conversion.json.\n";
        return 3;
    }
    if (command == "inspect") {
        vrca::write_inventory_json(std::cout, bundle, inventory, match);
        return inventory.failed_objects == 0 ? 0 : 1;
    }
    if (!path_id) {
        throw vrca::Error("object requires --id");
    }
    const vrca::Asset* selected = nullptr;
    for (const auto& file : inventory.files) {
        if (!member.empty() && file.member_path != member) {
            continue;
        }
        for (const auto& asset : file.assets) {
            if (asset.object.path_id == *path_id) {
                if (selected) {
                    throw vrca::Error("ambiguous PathID; select --member");
                }
                selected = &asset;
            }
        }
    }
    if (!selected) {
        throw vrca::Error("PathID not found in selected members");
    }
    if (!selected->value) {
        throw vrca::Error("object decode failed: " + selected->error);
    }
    vrca::write_value_json(std::cout, *selected->value);
    std::cout << '\n';
    return 0;
}
int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "vrca: " << error.what() << '\n';
        return 1;
    }
}
