// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <functional>
#include <string>
#include <vector>

namespace vrca {
struct NameReferences;
struct ControllerNameReference {
    std::uint32_t source_hash = 0;
    std::string full_path;
    std::string reference_name;
};
struct ControllerTransformPath {
    std::uint32_t source_hash = 0;
    std::string source_path;
    std::string exported_path;
};
struct ControllerRecovery {
    std::string yaml;
    std::vector<std::string> issues;
    std::size_t layers = 0;
    std::size_t states = 0;
    std::size_t blend_trees = 0;
    std::vector<ControllerTransformPath> mask_paths;
    std::vector<ControllerNameReference> name_references;
};
// The callback serializes a reference relative to the controller's output file.
using ControllerReference = std::function<std::string(PPtr)>;
// The source spelling must match its CRC; the exported spelling includes explicit renames.
using ControllerPathResolver = std::function<ControllerTransformPath(std::uint32_t)>;
[[nodiscard]] ControllerRecovery recover_controller(const Asset& asset,
                                                    const ControllerReference& reference,
                                                    const ControllerPathResolver& paths = {},
                                                    const NameReferences* names = nullptr);
} // namespace vrca
