// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/project_identity.hpp"
#include "vrca/shader_input.hpp"
#include <charconv>
#include <set>
#include <sstream>

namespace vrca {
namespace {
std::string container_key(std::string path) {
    path = shader_input_path(path);
    if (!path.starts_with("Assets/") && !path.starts_with("assets/")) {
        throw Error("project identity path must be under Assets");
    }
    for (auto& c : path) {
        if (c >= 'A' && c <= 'Z') {
            c = char(c - 'A' + 'a');
        }
    }
    return path;
}
template <class Integer> Integer integer(std::string_view text) {
    Integer result = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    if (error != std::errc() || end != text.data() + text.size()) {
        throw Error("invalid project asset identity integer");
    }
    return result;
}
} // namespace
ProjectIdentities read_project_identities(const std::filesystem::path& manifest,
                                          std::string_view source_hash) {
    if (std::filesystem::file_size(manifest) > 16 * 1024 * 1024) {
        throw Error("project identity manifest exceeds the byte budget");
    }
    const auto bytes = read_file(manifest);
    std::istringstream input(std::string(bytes.begin(), bytes.end()));
    ProjectIdentities result;
    result.source_hash = source_hash;
    result.manifest_hash = sha256(bytes);
    std::string line;
    if (!std::getline(input, line) || line != "vrca.asset-identities\t1" ||
        source_hash.size() != 64 ||
        source_hash.find_first_not_of("0123456789abcdef") != source_hash.npos ||
        !std::getline(input, line) || line != "source_sha256\t" + result.source_hash) {
        throw Error("project identity manifest is invalid or belongs to another source bundle");
    }
    std::set<std::int64_t> ids;
    while (std::getline(input, line)) {
        const auto first = line.find('\t');
        const auto second = first == line.npos ? line.npos : line.find('\t', first + 1);
        if (first == line.npos || second == line.npos || line.find('\t', second + 1) != line.npos ||
            line.size() > 8192) {
            throw Error("malformed project asset identity row");
        }
        const auto id = integer<std::int64_t>(std::string_view(line).substr(0, first));
        const auto class_id = integer<std::int32_t>(
            std::string_view(line).substr(first + 1, second - first - 1));
        if (id == 0 || class_id < 1 || !ids.insert(id).second ||
            !result.paths.emplace(container_key(line.substr(second + 1)),
                                  ProjectAssetIdentity{id, class_id}).second) {
            throw Error("duplicate or invalid project asset identity");
        }
    }
    if (!input.eof() || result.paths.empty()) {
        throw Error("incomplete project identity manifest");
    }
    return result;
}
std::optional<std::int64_t> project_asset_identity(const Asset& asset,
                                                 const ProjectIdentities& identities) {
    std::optional<std::int64_t> result;
    for (const auto& path : asset.container_paths) {
        const auto found = identities.paths.find(container_key(path));
        if (found == identities.paths.end()) {
            continue;
        }
        if (asset.class_id != found->second.class_id ||
            (result && *result != found->second.path_id)) {
            throw Error("rebuilt asset conflicts with its declared project identity");
        }
        result = found->second.path_id;
    }
    return result;
}
} // namespace vrca
