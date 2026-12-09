// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/cache_support.hpp"
#include "vrca/inventory.hpp"
#include <span>

namespace vrca {
// Preserve the two derived start/stop transforms, bound to unchanged exported
// clips. This does not certify other clip caches, storage or runtime playback.
void export_animation_cache_support(const Inventory& inventory,
                                    const std::filesystem::path& project,
                                    std::span<const CacheAssetLocation> locations);
} // namespace vrca
