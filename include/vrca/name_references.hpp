// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/shader_input.hpp"
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace vrca {
struct NameReferenceFile {
    std::string input_sha256;
    std::string path;
    std::string sha256;
};
struct NameReferences {
    std::vector<NameReferenceFile> files;
    std::map<std::string, std::set<std::size_t>> controller_names;
    std::map<std::string, std::set<std::size_t>> shader_identifiers;
    std::map<std::string, std::set<std::size_t>> texture_transforms;
    std::size_t occurrences = 0;
};
// Reads bounded source snapshots without importing or executing their contents.
// Names are candidates from supplied files, not shader compilation evidence.
[[nodiscard]] NameReferences read_name_references(const std::vector<std::filesystem::path>& inputs);
void collect_name_references(NameReferences& names, const ShaderInput& input);
} // namespace vrca
