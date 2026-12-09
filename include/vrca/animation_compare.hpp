// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include "vrca/project_identity.hpp"

namespace vrca {
// Compare every serialized clip field, including storage and float bits. Only
// local PPtr relocation is resolved through source-bound project identities.
// This does not establish controller execution or sampled playback equality.
[[nodiscard]] bool compare_animation_bundles(std::ostream& output, const Inventory& source,
                                             const std::vector<Inventory>& rebuilt,
                                             const ProjectIdentities& identities);
} // namespace vrca
