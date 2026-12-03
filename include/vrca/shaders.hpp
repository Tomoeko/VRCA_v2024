// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
namespace vrca {
struct ShaderCandidate {
    std::string source;
    std::string diagnostic;
};
// ShaderLab retains literal CR/LF/tab inside quoted descriptions. JSON escape
// syntax would change the imported text. Other control bytes are unsupported.
[[nodiscard]] std::string shaderlab_string(std::string_view text);
// Restores descriptions in the pinned emitter's Properties block only. HLSL
// remains unchanged; the resulting source still requires compilation evidence.
[[nodiscard]] std::string restore_shaderlab_descriptions(std::string source, const Asset& asset);
[[nodiscard]] ShaderCandidate recover_shader_source(const AssetFile& file, const Asset& asset);
// Writes candidate sources and a complete per-shader status ledger; no compiler claim is made.
void export_shader_candidates(const Inventory& inventory, const std::filesystem::path& output);
} // namespace vrca
