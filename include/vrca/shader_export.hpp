// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include <memory>
#include <optional>

namespace vrca {
struct CompiledShaderSource {
    std::string path;
    std::string asset_guid;
};
struct ShaderBuildEvidence {
    ShaderBuildEvidence() = default;
    ShaderBuildEvidence(const ShaderBuildEvidence&) = delete;
    ShaderBuildEvidence& operator=(const ShaderBuildEvidence&) = delete;
    ShaderBuildEvidence(ShaderBuildEvidence&&) = delete;
    ShaderBuildEvidence& operator=(ShaderBuildEvidence&&) = delete;
    std::map<std::string, std::string> source_hashes;
    std::map<std::string, CompiledShaderSource> external_sources;
    std::map<std::string, Bytes> source_files;
    std::string compiler_identity;
    Bundle bundle;
    Inventory inventory;
};
// The returned inventory borrows this owner's bundle. Keep the owner stationary.
[[nodiscard]] std::unique_ptr<ShaderBuildEvidence>
read_shader_build_evidence(const std::filesystem::path& directory, std::string_view source_hash);
// Replaces only the parsed ShaderLab Properties contents with original ordered
// declarations. Shader programs remain literal unchanged and need recompilation.
[[nodiscard]] std::string restore_shader_properties(std::string source, const Asset& original);
[[nodiscard]] std::string restore_shader_identity(std::string source, const Asset& original);

struct ProjectShader {
    std::string source;
    bool byte_exact = false;
    std::string diagnostic;
    std::optional<CompiledShaderSource> external_source;
};
// Unverified and partially matching shaders always produce a documented dummy.
[[nodiscard]] ProjectShader recover_project_shader(const AssetFile& file, const Asset& asset,
                                                   std::string_view source_hash,
                                                   const ShaderBuildEvidence* evidence = nullptr);
} // namespace vrca
