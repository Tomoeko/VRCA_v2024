// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <functional>

namespace vrca {
struct ControllerRecovery {
    std::string yaml;
    std::vector<std::string> issues;
    std::size_t layers = 0;
    std::size_t states = 0;
    std::size_t blend_trees = 0;
};
// The callback serializes a reference relative to the controller's output file.
using ControllerReference = std::function<std::string(PPtr)>;
[[nodiscard]] ControllerRecovery recover_controller(const Asset& asset,
                                                    const ControllerReference& reference);
} // namespace vrca
