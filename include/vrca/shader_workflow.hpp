// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/project.hpp"
#include <vector>

namespace vrca {
// Uses an isolated temporary project for supplied-source compilation. Final
// export still applies whole-shader verification and publishes atomically.
void export_with_shader_inputs(const Bundle& bundle, const Inventory& inventory,
                               const std::filesystem::path& output, const ScriptMap& scripts,
                               const std::filesystem::path& sdk_root,
                               const std::filesystem::path& source_path,
                               const std::vector<std::filesystem::path>& shader_inputs,
                               const std::filesystem::path& unity_editor,
                               ProjectOptions options = {});
} // namespace vrca
