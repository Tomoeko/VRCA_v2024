// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string>
#include <string_view>

namespace vrca {
// Restores legacy numeric drawer arguments only for the recognized newer Thry
// constructor body. Other versions and already compatible files are unchanged.
// Preserves the surrounding source and its line endings; does not edit shaders.
[[nodiscard]] std::string restore_legacy_thry_drawers(std::string_view source);
// Applies recognized Thry Editor API compatibility changes by logical path.
// Leaves unrelated files, unknown bodies and existing adaptations unchanged.
[[nodiscard]] std::string adapt_thry_editor(std::string_view path, std::string_view source);
} // namespace vrca
