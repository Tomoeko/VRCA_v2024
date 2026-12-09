// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/shader_compare.hpp"
#include "unity_common_bridge.h"
#include "vrca/project.hpp"
#include <algorithm>
#include <charconv>
#include <limits>
#include <map>
#include <memory>
#include <ostream>
#include <tuple>

namespace vrca {
namespace {
bool same_bytes(ByteView a, ByteView b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end());
}
bool same_metadata(const ShaderVariant& a, const ShaderVariant& b) {
    return a.requirements == b.requirements && a.program_type == b.program_type &&
           a.keyword_flags == b.keyword_flags;
}
bool same_bindings(const ShaderVariant& a, const ShaderVariant& b) {
    return a.binding_error.empty() && b.binding_error.empty() && !a.parameters.empty() &&
           !b.parameters.empty() && a.source_map && b.source_map &&
           same_bytes(a.parameters, b.parameters) && a.source_map == b.source_map &&
           a.input_bindings == b.input_bindings;
}
void validate_rows(std::span<const ShaderVariant> rows) {
    for (const auto& row : rows) {
        if (row.key.keywords.size() != row.keyword_flags.size() || row.dxbc.empty() ||
            !std::is_sorted(row.key.keywords.begin(), row.key.keywords.end()) ||
            std::adjacent_find(row.key.keywords.begin(), row.key.keywords.end()) !=
                row.key.keywords.end()) {
            throw Error("shader rows require complete DXBC and canonical keyword metadata");
        }
    }
}
using AliasKey = std::tuple<ShaderVariantKey, std::int32_t, std::int32_t, std::int32_t,
                            std::uint64_t, std::vector<std::uint8_t>>;

const Value& field(const Value& value, std::string_view name) {
    const auto* result = value.find(name);
    if (!result) {
        throw Error("shader field is missing: " + std::string(name));
    }
    return *result;
}
const std::vector<Value>& array(const Value& value) {
    const auto* result = value.array();
    if (!result || result->kind != ValueKind::array) {
        throw Error("shader field is not an array");
    }
    return result->children;
}
std::int32_t index(const Value& value) {
    if (value.kind != ValueKind::integer || value.integer() < 0 ||
        value.bits > std::uint64_t(std::numeric_limits<std::int32_t>::max())) {
        throw Error("shader index is outside the supported nonnegative int32 range");
    }
    return std::int32_t(value.bits);
}
const Value& form(const Asset& asset) {
    if (asset.class_id != 48 || !asset.value) {
        throw Error("shader comparison needs a decoded Shader object");
    }
    return field(*asset.value, "m_ParsedForm");
}
std::string shader_name(const Asset& asset) {
    return std::string(field(form(asset), "m_Name").string());
}
std::vector<ShaderVariant> metadata_rows(const Asset& asset) {
    const auto& parsed = form(asset);
    const auto& keyword_values = array(field(parsed, "m_KeywordNames"));
    const auto& flags_value = field(parsed, "m_KeywordFlags");
    const auto* flags = flags_value.array();
    if (!flags || flags->kind != ValueKind::bytes || flags->bytes.size() != keyword_values.size()) {
        throw Error("shader keyword flags do not match the keyword name table");
    }
    std::vector<std::string> names;
    std::map<std::string, std::size_t> unique_names;
    for (const auto& name_value : keyword_values) {
        const auto name = std::string(name_value.string());
        if (name.empty() || !unique_names.emplace(name, names.size()).second) {
            throw Error("shader keyword names are empty or ambiguous");
        }
        names.push_back(name);
    }
    static constexpr std::string_view stages[] = {"progVertex", "progFragment", "progGeometry",
                                                  "progHull",   "progDomain",   "progRayTracing"};
    constexpr std::size_t kMaxRows = 1'000'000;
    std::vector<ShaderVariant> rows;
    const auto& subshaders = array(field(parsed, "m_SubShaders"));
    for (std::size_t subshader = 0; subshader < subshaders.size(); ++subshader) {
        const auto& passes = array(field(subshaders[subshader], "m_Passes"));
        for (std::size_t pass = 0; pass < passes.size(); ++pass) {
            const auto* platforms = field(passes[pass], "m_Platforms").array();
            const auto* pass_type = passes[pass].find("m_Type");
            const bool d3d11 = platforms && platforms->kind == ValueKind::bytes &&
                               platforms->bytes.size() == 1 && platforms->bytes.front() == 4;
            const bool programless_pass =
                platforms && platforms->kind == ValueKind::bytes && platforms->bytes.empty() &&
                pass_type && pass_type->kind == ValueKind::integer && pass_type->width == 4 &&
                (pass_type->integer() == 1 || pass_type->integer() == 2);
            if (!d3d11 && !programless_pass) {
                throw Error("shader byte comparison requires a D3D11-only pass platform plane");
            }
            for (std::size_t stage = 0; stage < std::size(stages); ++stage) {
                const auto& program = field(passes[pass], stages[stage]);
                const auto& groups = array(field(program, "m_PlayerSubPrograms"));
                const auto& parameters = array(field(program, "m_ParameterBlobIndices"));
                if ((!groups.empty() && groups.size() != 4) || parameters.size() != groups.size()) {
                    throw Error("shader player tier groups have an unsupported layout");
                }
                for (std::size_t tier = 0; tier < groups.size(); ++tier) {
                    const auto& variants = array(groups[tier]);
                    const auto& parameter_indices = array(parameters[tier]);
                    if (programless_pass && !variants.empty()) {
                        throw Error("programless pass cannot own compiled programs");
                    }
                    if (variants.size() != parameter_indices.size()) {
                        throw Error("shader parameter references do not match variant rows");
                    }
                    for (std::size_t ordinal = 0; ordinal < variants.size(); ++ordinal) {
                        if (rows.size() == kMaxRows) {
                            throw Error("shader comparison row limit exceeded");
                        }
                        const auto& value = variants[ordinal];
                        ShaderVariant row;
                        row.key = {subshader, pass, stage, tier, {}};
                        row.ordinal = ordinal;
                        row.blob_index = index(field(value, "m_BlobIndex"));
                        row.parameter_blob_index = index(parameter_indices[ordinal]);
                        row.program_type = index(field(value, "m_GpuProgramType"));
                        const auto& requirements = field(value, "m_ShaderRequirements");
                        if (requirements.kind != ValueKind::integer || requirements.width != 8) {
                            throw Error("shader requirements do not have the expected 64-bit form");
                        }
                        row.requirements = requirements.bits;
                        std::map<std::string, std::uint8_t> keywords;
                        for (const auto& keyword : array(field(value, "m_KeywordIndices"))) {
                            const auto raw = std::size_t(index(keyword));
                            if (raw >= names.size() ||
                                !keywords.emplace(names[raw], flags->bytes[raw]).second) {
                                throw Error("shader variant has an invalid or repeated keyword");
                            }
                        }
                        for (const auto& [name, flag] : keywords) {
                            row.key.keywords.push_back(name);
                            row.keyword_flags.push_back(flag);
                        }
                        rows.push_back(std::move(row));
                    }
                }
            }
        }
    }
    return rows;
}
void write_key(std::ostream& output, const ShaderVariant& row) {
    output << "\"subshader\":" << row.key.subshader << ",\"pass\":" << row.key.pass
           << ",\"stage\":" << row.key.stage << ",\"tier\":" << row.key.tier
           << ",\"ordinal\":" << row.ordinal << ",\"keywords\":[";
    for (std::size_t i = 0; i < row.key.keywords.size(); ++i) {
        if (i) {
            output << ',';
        }
        output << json_string(row.key.keywords[i]);
    }
    output << ']';
}
#ifdef VRCA_WITH_DXBC
using Archive = std::unique_ptr<VrcaShaderArchive, decltype(&vrca_shader_archive_close)>;
Archive open_archive(const AssetFile& file, const Asset& asset) {
    char diagnostic[256] = {0};
    Archive archive(
        vrca_shader_archive_open(file.file.bytes.data(), file.file.bytes.size(),
                                 file.file.schemas.at(asset.object.type_index).wire_offset,
                                 file.file.bytes.data() + asset.object.offset, asset.object.size,
                                 file.file.big_endian, diagnostic),
        vrca_shader_archive_close);
    if (!archive) {
        throw Error(diagnostic);
    }
    return archive;
}
std::vector<ShaderVariant> read_rows(const Asset& asset, const Archive& archive) {
    auto rows = metadata_rows(asset);
    constexpr std::size_t kMaxInputBindings = 4'000'000;
    std::size_t total_bindings = 0;
    for (auto& row : rows) {
        const std::uint8_t* bytes = nullptr;
        std::size_t size = 0;
        char diagnostic[256] = {0};
        if (!vrca_shader_archive_dxbc(archive.get(), row.blob_index, row.program_type, &bytes,
                                      &size, diagnostic)) {
            throw Error("shader row " + std::to_string(row.ordinal) + ": " + diagnostic);
        }
        row.dxbc = {bytes, size};
        std::unique_ptr<VrcaShaderBindings, decltype(&vrca_shader_bindings_close)> bindings(
            vrca_shader_bindings_open(archive.get(), row.blob_index, row.parameter_blob_index,
                                      row.program_type, diagnostic),
            vrca_shader_bindings_close);
        if (!bindings) {
            row.binding_error = diagnostic;
            continue;
        }
        const auto binding_count = vrca_shader_bindings_count(bindings.get());
        if (binding_count > kMaxInputBindings - total_bindings) {
            row.binding_error = "shader input binding comparison limit exceeded";
            continue;
        }
        total_bindings += binding_count;
        bytes = vrca_shader_bindings_parameters(bindings.get(), &size);
        row.parameters = {bytes, size};
        row.source_map = vrca_shader_bindings_source_map(bindings.get());
        row.input_bindings.resize(binding_count);
        for (std::size_t i = 0; i < row.input_bindings.size(); ++i) {
            if (!vrca_shader_bindings_channel(bindings.get(), i, &row.input_bindings[i][0],
                                              &row.input_bindings[i][1])) {
                throw Error("shader input binding index is invalid");
            }
        }
    }
    return rows;
}
std::optional<std::int64_t> original_id(const Asset& asset) {
    std::optional<std::int64_t> result;
    for (const auto& path : asset.container_paths) {
        auto stem = std::filesystem::path(path).stem().string();
        const auto separator = stem.find_last_of('_');
        if (separator != std::string::npos) {
            stem.erase(0, separator + 1);
        }
        std::int64_t id = 0;
        const auto [end, error] = std::from_chars(stem.data(), stem.data() + stem.size(), id);
        if (error != std::errc() || end != stem.data() + stem.size()) {
            continue;
        }
        if (result && *result != id) {
            throw Error("rebuilt shader has conflicting source PathIDs in container paths");
        }
        result = id;
    }
    return result;
}
struct RebuiltShader {
    const AssetFile* file;
    const Asset* asset;
};
#endif
} // namespace

std::vector<ShaderVariant> shader_variant_metadata(const Asset& asset) {
    return metadata_rows(asset);
}
void write_shader_variant_rules(std::ostream& output, const Inventory& inventory,
                                const std::map<std::int64_t, std::string>& shader_guids,
                                const std::set<std::int64_t>& dummy_shaders) {
    output << "{\"schema\":\"vrca.shader-variants\",\"version\":1,\"source_sha256\":"
           << json_string(inventory.source_hash) << ",\"shaders\":[";
    bool first = true;
    std::map<std::int64_t, std::pair<std::string, std::string>> unresolved;
    for (const auto& file : inventory.files) {
        for (const auto& asset : file.assets) {
            if (asset.class_id != 48) {
                continue;
            }
            const auto found = shader_guids.find(asset.object.path_id);
            const auto guid = found == shader_guids.end()
                                  ? source_asset_guid(inventory.source_hash, file.member_path,
                                                      asset.object.path_id)
                                  : found->second;
            if (guid.size() != 32 || guid.find_first_not_of("0123456789abcdef") != guid.npos) {
                throw Error("shader variant rule GUID is invalid");
            }
            std::vector<ShaderVariant> rows;
            try {
                rows = metadata_rows(asset);
            } catch (const Error& error) {
                if (!dummy_shaders.contains(asset.object.path_id)) {
                    throw;
                }
                unresolved.emplace(asset.object.path_id, std::pair(guid, error.what()));
                continue;
            }
            if (!first) {
                output << ',';
            }
            first = false;
            output << "{\"guid\":" << json_string(guid)
                   << ",\"name\":" << json_string(shader_name(asset))
                   << ",\"path_id\":" << asset.object.path_id << ",\"rows\":[";
            for (std::size_t i = 0; i < rows.size(); ++i) {
                if (i) {
                    output << ',';
                }
                output << '{';
                write_key(output, rows[i]);
                output << '}';
            }
            output << "]}";
        }
    }
    output << "],\"complete\":" << (unresolved.empty() ? "true" : "false")
           << ",\"unresolved_shaders\":[";
    first = true;
    for (const auto& [id, failure] : unresolved) {
        if (!first) {
            output << ',';
        }
        first = false;
        output << "{\"path_id\":" << id << ",\"guid\":" << json_string(failure.first)
               << ",\"error\":" << json_string(failure.second) << '}';
    }
    output << "]}\n";
}
bool ShaderRowsComparison::equal() const {
    return extra_rebuilt_rows.empty() && std::all_of(rows.begin(), rows.end(), [](const auto& row) {
               return row.rebuilt_index && row.bytes_equal && row.metadata_equal;
           });
}
ShaderRowsComparison compare_shader_rows(std::span<const ShaderVariant> source,
                                         std::span<const ShaderVariant> rebuilt) {
    validate_rows(source);
    validate_rows(rebuilt);
    std::map<ShaderVariantKey, std::vector<std::size_t>> candidates;
    for (std::size_t i = 0; i < rebuilt.size(); ++i) {
        candidates[rebuilt[i].key].push_back(i);
    }
    std::map<ShaderVariantKey, std::size_t> consumed;
    std::map<AliasKey, std::size_t> aliases;
    std::vector<bool> used(rebuilt.size());
    ShaderRowsComparison result;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const auto& original = source[i];
        ShaderRowComparison row;
        row.source_index = i;
        const auto key =
            AliasKey(original.key, original.blob_index, original.parameter_blob_index,
                     original.program_type, original.requirements, original.keyword_flags);
        const auto [canonical, inserted] = aliases.emplace(key, i);
        if (!inserted && original.blob_index >= 0 && original.parameter_blob_index >= 0 &&
            same_bytes(original.dxbc, source[canonical->second].dxbc) &&
            same_bytes(original.parameters, source[canonical->second].parameters) &&
            original.source_map == source[canonical->second].source_map &&
            original.input_bindings == source[canonical->second].input_bindings) {
            row.source_alias_of = canonical->second;
        }
        const auto found = candidates.find(original.key);
        auto& count = consumed[original.key];
        if (found != candidates.end() && count < found->second.size()) {
            row.rebuilt_index = found->second[count++];
            used[*row.rebuilt_index] = true;
        } else if (row.source_alias_of) {
            row.rebuilt_index = result.rows[*row.source_alias_of].rebuilt_index;
            row.reused_rebuilt_row = row.rebuilt_index.has_value();
        }
        if (row.rebuilt_index) {
            const auto& candidate = rebuilt[*row.rebuilt_index];
            row.bytes_equal = same_bytes(original.dxbc, candidate.dxbc);
            row.metadata_equal = same_metadata(original, candidate);
            row.parameter_bindings_equal = same_bindings(original, candidate);
            if (!row.bytes_equal) {
                const auto mismatch = std::mismatch(original.dxbc.begin(), original.dxbc.end(),
                                                    candidate.dxbc.begin(), candidate.dxbc.end());
                row.first_difference = std::size_t(mismatch.first - original.dxbc.begin());
            }
        }
        result.rows.push_back(std::move(row));
    }
    for (std::size_t i = 0; i < used.size(); ++i) {
        if (!used[i]) {
            result.extra_rebuilt_rows.push_back(i);
        }
    }
    return result;
}

ShaderVerification verify_shader_rebuild(const AssetFile& file, const Asset& asset,
                                         const Inventory& rebuilt) {
#ifndef VRCA_WITH_DXBC
    (void)file;
    (void)asset;
    (void)rebuilt;
    return {false, "shader byte comparison requires DXBCSandbox at configure time"};
#else
    if (asset.class_id != 48 || !asset.value || rebuilt.failed_objects != 0) {
        throw Error("shader verification requires completely decoded Shader objects");
    }
    const AssetFile* candidate_file = nullptr;
    const Asset* candidate = nullptr;
    for (const auto& rebuilt_file : rebuilt.files) {
        for (const auto& rebuilt_asset : rebuilt_file.assets) {
            if (rebuilt_asset.class_id != 48 ||
                original_id(rebuilt_asset) != asset.object.path_id) {
                continue;
            }
            if (candidate) {
                throw Error("multiple rebuilt shaders claim the same source PathID");
            }
            candidate_file = &rebuilt_file;
            candidate = &rebuilt_asset;
        }
    }
    if (!candidate) {
        return {false, "no attributed rebuilt shader in the supplied compiler evidence"};
    }
    if (shader_name(asset) != shader_name(*candidate)) {
        return {false, "rebuilt shader name differs from the original"};
    }
    auto source_archive = open_archive(file, asset);
    auto rebuilt_archive = open_archive(*candidate_file, *candidate);
    const auto source_rows = read_rows(asset, source_archive);
    const auto rebuilt_rows = read_rows(*candidate, rebuilt_archive);
    if (source_rows.empty()) {
        return {false, "no released DXBC programs available to verify compilation"};
    }
    const auto comparison = compare_shader_rows(source_rows, rebuilt_rows);
    if (!comparison.equal()) {
        return {false, "whole-shader DXBC or variant coverage differs from the original"};
    }
    if (!std::all_of(comparison.rows.begin(), comparison.rows.end(),
                     [](const auto& row) { return row.parameter_bindings_equal; })) {
        return {false, "rebuilt shader parameter or input bindings differ from the original"};
    }
    const auto metadata = compare_shader_metadata(asset, *candidate);
    if (!metadata.render_state_differences.empty() ||
        !metadata.common_parameter_differences.empty()) {
        return {false, "rebuilt shader render state or common parameter tables differ"};
    }
    if (!compare_shader_properties(asset, *candidate).empty()) {
        return {false,
                "rebuilt shader properties, descriptions, attributes or default bits differ"};
    }
    return {true,
            "all released DXBC programs, variants, bindings, render state and properties match"};
#endif
}

bool compare_shader_bundles(std::ostream& output, const Inventory& source,
                            const std::vector<Inventory>& rebuilt,
                            const ProjectIdentities* identities) {
#ifndef VRCA_WITH_DXBC
    (void)output;
    (void)source;
    (void)rebuilt;
    (void)identities;
    throw Error("shader byte comparison requires DXBCSandbox at configure time");
#else
    if (source.failed_objects || source.files.size() != 1) {
        throw Error("shader comparison requires one complete source serialized member");
    }
    if (identities && identities->source_hash != source.source_hash) {
        throw Error("project identities belong to another source bundle");
    }
    std::map<std::int64_t, RebuiltShader> candidates;
    std::vector<RebuiltShader> unattributed;
    for (const auto& inventory : rebuilt) {
        if (inventory.failed_objects) {
            throw Error("rebuilt bundle contains undecoded objects");
        }
        for (const auto& file : inventory.files) {
            for (const auto& asset : file.assets) {
                if (asset.class_id != 48) {
                    continue;
                }
                const auto id =
                    identities ? project_asset_identity(asset, *identities) : original_id(asset);
                if (!id) {
                    unattributed.push_back({&file, &asset});
                } else if (!candidates.emplace(*id, RebuiltShader{&file, &asset}).second) {
                    throw Error("multiple rebuilt shaders claim the same source PathID");
                }
            }
        }
    }
    output << "{\"schema\":\"vrca.shader-byte-comparison\",\"version\":2,\"scope\":"
           << json_string("released D3D11 containers, selectors, parameter/input bindings and "
                          "serialized subshader/pass render state")
           << ",\"render_state_scope\":"
           << json_string("all serialized state fields and pass controls; generated gpuProgramID "
                          "differences reported separately")
           << ",\"source_sha256\":" << json_string(source.source_hash) << ",\"rebuilt_sha256\":[";
    for (std::size_t i = 0; i < rebuilt.size(); ++i) {
        if (i) {
            output << ',';
        }
        output << json_string(rebuilt[i].source_hash);
    }
    output << "],\"shaders\":[";
    bool first = true;
    bool equal = true;
    bool bindings_equal = true;
    bool states_equal = true;
    bool properties_equal = true;
    std::size_t shader_count = 0;
    std::size_t source_row_count = 0;
    std::size_t matching_rows = 0;
    std::size_t missing_rows = 0;
    std::size_t extra_rows = 0;
    std::size_t matching_bindings = 0;
    std::size_t compared_passes = 0;
    std::size_t compared_common_tables = 0;
    for (const auto& asset : source.files.front().assets) {
        if (asset.class_id != 48) {
            continue;
        }
        ++shader_count;
        if (!first) {
            output << ',';
        }
        first = false;
        output << "{\"path_id\":" << asset.object.path_id;
        try {
            const auto name = shader_name(asset);
            output << ",\"name\":" << json_string(name);
            auto original_archive = open_archive(source.files.front(), asset);
            const auto original = read_rows(asset, original_archive);
            source_row_count += original.size();
            output << ",\"source_rows\":" << original.size();
            const auto found = candidates.find(asset.object.path_id);
            const bool has_rebuilt = found != candidates.end();
            Archive rebuilt_archive(nullptr, vrca_shader_archive_close);
            std::vector<ShaderVariant> compiled;
            std::optional<ShaderMetadataComparison> metadata;
            std::optional<std::vector<std::string>> property_differences;
            std::string metadata_error;
            if (!has_rebuilt) {
                output << ",\"missing_shader\":true";
            } else {
                const auto candidate = found->second;
                candidates.erase(found);
                if (shader_name(*candidate.asset) != name) {
                    throw Error("rebuilt shader name does not match its source PathID");
                }
                rebuilt_archive = open_archive(*candidate.file, *candidate.asset);
                compiled = read_rows(*candidate.asset, rebuilt_archive);
                try {
                    metadata = compare_shader_metadata(asset, *candidate.asset);
                    property_differences = compare_shader_properties(asset, *candidate.asset);
                } catch (const Error& error) {
                    metadata_error = error.what();
                }
            }
            const auto comparison = compare_shader_rows(original, compiled);
            const bool shader_equal = has_rebuilt && comparison.equal();
            equal = equal && shader_equal;
            const bool common_equal = metadata && metadata->common_parameter_differences.empty();
            const bool state_equal = metadata && metadata->render_state_differences.empty();
            bool row_bindings_equal = has_rebuilt;
            for (const auto& row : comparison.rows) {
                row_bindings_equal = row_bindings_equal && row.parameter_bindings_equal;
                matching_bindings += row.parameter_bindings_equal;
            }
            bindings_equal = bindings_equal && common_equal && row_bindings_equal &&
                             comparison.extra_rebuilt_rows.empty();
            states_equal = states_equal && state_equal;
            const bool property_equal = property_differences && property_differences->empty();
            properties_equal = properties_equal && property_equal;
            if (metadata) {
                compared_passes += metadata->compared_passes;
                compared_common_tables += metadata->compared_common_tables;
            }
            extra_rows += comparison.extra_rebuilt_rows.size();
            output << ",\"rebuilt_rows\":" << compiled.size()
                   << ",\"byte_exact\":" << (shader_equal ? "true" : "false") << ",\"rows\":[";
            for (std::size_t i = 0; i < comparison.rows.size(); ++i) {
                if (i) {
                    output << ',';
                }
                const auto& row = comparison.rows[i];
                const auto& expected = original[row.source_index];
                matching_rows += row.bytes_equal && row.metadata_equal;
                missing_rows += !row.rebuilt_index;
                output << '{';
                write_key(output, expected);
                output << ",\"source_index\":" << row.source_index
                       << ",\"source_bytes\":" << expected.dxbc.size()
                       << ",\"source_dxbc_sha256\":" << json_string(sha256(expected.dxbc));
                if (row.rebuilt_index) {
                    const auto& actual = compiled[*row.rebuilt_index];
                    output << ",\"rebuilt_index\":" << *row.rebuilt_index
                           << ",\"rebuilt_bytes\":" << actual.dxbc.size()
                           << ",\"rebuilt_dxbc_sha256\":" << json_string(sha256(actual.dxbc));
                    if (!row.parameter_bindings_equal) {
                        output << ",\"parameter_blob_bytes_equal\":"
                               << (same_bytes(expected.parameters, actual.parameters) ? "true"
                                                                                      : "false")
                               << ",\"input_bindings_equal\":"
                               << (expected.source_map == actual.source_map &&
                                           expected.input_bindings == actual.input_bindings
                                       ? "true"
                                       : "false")
                               << ",\"source_parameters_sha256\":"
                               << json_string(sha256(expected.parameters))
                               << ",\"rebuilt_parameters_sha256\":"
                               << json_string(sha256(actual.parameters));
                    }
                    if (!actual.binding_error.empty()) {
                        output << ",\"rebuilt_binding_error\":"
                               << json_string(actual.binding_error);
                    }
                } else {
                    output << ",\"rebuilt_index\":null";
                }
                if (row.source_alias_of) {
                    output << ",\"source_alias_of\":" << *row.source_alias_of;
                }
                if (!expected.binding_error.empty()) {
                    output << ",\"source_binding_error\":" << json_string(expected.binding_error);
                }
                if (row.first_difference) {
                    output << ",\"first_difference\":" << *row.first_difference;
                }
                output << ",\"reused_rebuilt_row\":" << (row.reused_rebuilt_row ? "true" : "false")
                       << ",\"bytes_equal\":" << (row.bytes_equal ? "true" : "false")
                       << ",\"metadata_equal\":" << (row.metadata_equal ? "true" : "false")
                       << ",\"parameter_bindings_equal\":"
                       << (row.parameter_bindings_equal ? "true" : "false") << '}';
            }
            output << "],\"extra_rebuilt_rows\":[";
            for (std::size_t i = 0; i < comparison.extra_rebuilt_rows.size(); ++i) {
                if (i) {
                    output << ',';
                }
                output << comparison.extra_rebuilt_rows[i];
            }
            output << "],\"common_parameters_equal\":" << (common_equal ? "true" : "false")
                   << ",\"render_state_equal\":" << (state_equal ? "true" : "false")
                   << ",\"properties_equal\":" << (property_equal ? "true" : "false")
                   << ",\"property_differences\":[";
            if (property_differences) {
                for (std::size_t i = 0; i < property_differences->size(); ++i) {
                    if (i) {
                        output << ',';
                    }
                    output << json_string((*property_differences)[i]);
                }
            }
            output << ']';
            if (!metadata_error.empty()) {
                output << ",\"metadata_error\":" << json_string(metadata_error);
            }
            if (metadata) {
                const auto write_differences = [&](std::string_view key,
                                                   const std::vector<std::string>& values) {
                    output << ',' << json_string(key) << ":[";
                    for (std::size_t i = 0; i < values.size(); ++i) {
                        if (i) {
                            output << ',';
                        }
                        output << json_string(values[i]);
                    }
                    output << ']';
                };
                write_differences("render_state_differences", metadata->render_state_differences);
                write_differences("common_parameter_differences",
                                  metadata->common_parameter_differences);
                output << ",\"generated_program_id_differences\":[";
                for (std::size_t i = 0; i < metadata->generated_program_id_differences.size();
                     ++i) {
                    if (i) {
                        output << ',';
                    }
                    const auto& ids = metadata->generated_program_id_differences[i];
                    output << "{\"subshader\":" << ids.subshader << ",\"pass\":" << ids.pass
                           << ",\"source\":" << ids.source << ",\"rebuilt\":" << ids.rebuilt << '}';
                }
                output << ']';
            }
            output << '}';
        } catch (const Error& error) {
            equal = false;
            bindings_equal = false;
            states_equal = false;
            properties_equal = false;
            output << ",\"byte_exact\":false,\"error\":" << json_string(error.what()) << '}';
        }
    }
    output << "],\"extra_shaders\":[";
    bool first_extra = true;
    for (const auto& [id, candidate] : candidates) {
        (void)id;
        unattributed.push_back(candidate);
    }
    for (const auto& extra : unattributed) {
        if (!first_extra) {
            output << ',';
        }
        first_extra = false;
        output << "{\"member\":" << json_string(extra.file->member_path)
               << ",\"path_id\":" << extra.asset->object.path_id
               << ",\"name\":" << json_string(shader_name(*extra.asset)) << '}';
    }
    equal = equal && unattributed.empty() && shader_count != 0;
    bindings_equal = bindings_equal && unattributed.empty() && shader_count != 0;
    states_equal = states_equal && unattributed.empty() && shader_count != 0;
    output << "],\"source_shader_count\":" << shader_count
           << ",\"source_variant_rows\":" << source_row_count
           << ",\"matching_variant_rows\":" << matching_rows
           << ",\"missing_variant_rows\":" << missing_rows
           << ",\"extra_variant_rows\":" << extra_rows
           << ",\"matching_parameter_binding_rows\":" << matching_bindings
           << ",\"compared_render_state_passes\":" << compared_passes
           << ",\"compared_common_parameter_tables\":" << compared_common_tables
           << ",\"parameter_bindings_verified\":" << (bindings_equal ? "true" : "false")
           << ",\"render_state_verified\":" << (states_equal ? "true" : "false")
           << ",\"properties_verified\":" << (properties_equal ? "true" : "false")
           << ",\"byte_exact\":" << (equal ? "true" : "false") << ",\"equal\":"
           << (equal && bindings_equal && states_equal && properties_equal ? "true" : "false")
           << "}\n";
    return equal && bindings_equal && states_equal && properties_equal;
#endif
}
} // namespace vrca
