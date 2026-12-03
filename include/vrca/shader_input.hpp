// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/binary.hpp"

namespace vrca {
struct ShaderInputFile {
    std::string path;
    Bytes bytes;
};
struct ShaderInput {
    std::string origin;
    std::string format;
    std::string source_hash;
    std::vector<ShaderInputFile> files;
};
// Paths are portable, relative logical asset paths. Links, traversal, case-folded
// collisions, corrupt archives and oversized inputs are rejected before export.
// Complete snapshots also retain non-source dependencies reported by Unity's
// importer. The same path/size limits apply to folders and archives.
[[nodiscard]] ShaderInput read_shader_input(const std::filesystem::path& path,
                                            bool complete_snapshot = false);
[[nodiscard]] ShaderInput decode_shader_archive(ByteView bytes, std::string_view format,
                                                bool complete_snapshot = false);
[[nodiscard]] std::string shader_input_path(std::string_view path);
[[nodiscard]] bool shader_support_file(std::string_view path);
} // namespace vrca
