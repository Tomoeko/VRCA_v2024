// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include "vrca/project_identity.hpp"

namespace vrca {
// Compare runtime controller fields, resolving relocated clips and behaviours through
// generated asset container paths or a source-bound export identity manifest.
// This does not certify the contents of those assets.
[[nodiscard]] bool compare_controller_bundles(std::ostream& output, const Inventory& source,
                                              const std::vector<Inventory>& rebuilt,
                                              const ProjectIdentities* identities = nullptr);
} // namespace vrca
