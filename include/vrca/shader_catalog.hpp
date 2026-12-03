// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include "vrca/shader_input.hpp"
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace vrca {
struct ShaderSourceProperty {
    std::string name;
    std::string description;
    std::string type;
    std::string default_literal;
};
struct ShaderSource {
    std::string path;
    std::string name;
    std::string guid;
    std::string version_label;
    std::vector<ShaderSourceProperty> properties;
    std::optional<std::pair<std::size_t, std::size_t>> property_content;
    std::pair<std::size_t, std::size_t> name_token;
    bool recovery_dummy = false;
};
struct ShaderLibrary {
    ShaderInput input;
    std::vector<ShaderSource> shaders;
};
struct ShaderInputSelection {
    std::int64_t path_id = 0;
    std::int64_t material_id = 0;
    std::string target_guid;
    std::string name;
    std::string asset_path;
    std::string keywords;
    std::string material_guid;
    bool requires_lock = false;
};
struct ShaderInputPlan {
    std::vector<ShaderInputSelection> selections;
    std::vector<std::string> installed_paths;
    std::string provenance_json;
};
// Installs immutable input snapshots into a newly generated validation project.
// Selection uses names, original GUIDs and version metadata; it grants no proof.
[[nodiscard]] ShaderInputPlan
install_shader_inputs(const Inventory& inventory, const std::vector<std::filesystem::path>& inputs,
                      const std::filesystem::path& validation_project);
// Reads actual ShaderLab declarations outside comments/quoted descriptions.
// Candidate discovery is separate from compilation and never grants exactness.
[[nodiscard]] std::optional<ShaderSource> inspect_shader_source(std::string_view source);
[[nodiscard]] ShaderLibrary read_shader_library(const std::filesystem::path& input,
                                                bool complete_snapshot = false);
void export_shader_input_catalog(const Inventory& inventory,
                                 const std::vector<std::filesystem::path>& inputs,
                                 const std::filesystem::path& output);
} // namespace vrca
