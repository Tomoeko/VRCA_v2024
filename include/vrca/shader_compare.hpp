// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/inventory.hpp"
#include "vrca/project_identity.hpp"
#include <array>
#include <compare>
#include <iosfwd>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace vrca {
struct ShaderVariantKey {
    std::size_t subshader = 0;
    std::size_t pass = 0;
    std::size_t stage = 0;
    std::size_t tier = 0;
    std::vector<std::string> keywords;
    auto operator<=>(const ShaderVariantKey&) const = default;
};
struct ShaderVariant {
    ShaderVariantKey key;
    std::size_t ordinal = 0;
    std::int32_t blob_index = -1;
    std::int32_t parameter_blob_index = -1;
    std::int32_t program_type = 0;
    std::uint64_t requirements = 0;
    std::vector<std::uint8_t> keyword_flags;
    ByteView dxbc;       // Borrows an open shader archive or caller-owned storage.
    ByteView parameters; // Complete validated player parameter blob, same lifetime as DXBC.
    std::optional<std::uint32_t> source_map;
    std::vector<std::array<std::uint32_t, 2>> input_bindings;
    std::string binding_error;
};
struct ShaderRowComparison {
    std::size_t source_index = 0;
    std::optional<std::size_t> rebuilt_index;
    std::optional<std::size_t> source_alias_of;
    std::optional<std::size_t> first_difference;
    bool reused_rebuilt_row = false;
    bool bytes_equal = false;
    bool metadata_equal = false; // Selector metadata, independent of parameter bindings.
    bool parameter_bindings_equal = false;
};
struct ShaderRowsComparison {
    std::vector<ShaderRowComparison> rows;
    std::vector<std::size_t> extra_rebuilt_rows;
    [[nodiscard]] bool equal() const; // Complete DXBC and selector equality only.
};
struct ShaderProgramIdDifference {
    std::size_t subshader = 0;
    std::size_t pass = 0;
    std::uint32_t source = 0;
    std::uint32_t rebuilt = 0;
};
struct ShaderMetadataComparison {
    std::size_t compared_passes = 0;
    std::size_t compared_common_tables = 0;
    std::vector<std::string> render_state_differences;
    std::vector<std::string> common_parameter_differences;
    std::vector<ShaderProgramIdDifference> generated_program_id_differences;
};
struct ShaderVerification {
    bool exact = false;
    std::string diagnostic;
};
// Verifies a whole shader against its attributed rebuilt object. Empty program
// sets cannot establish a DXBC compilation claim.
[[nodiscard]] ShaderVerification verify_shader_rebuild(const AssetFile& file, const Asset& asset,
                                                       const Inventory& rebuilt);
// Compares subshader/pass state and all six common parameter tables, resolving
// NameIndex fields through each pass's own name table. Generated gpuProgramID
// changes are reported separately; every other state field remains bit-exact.
[[nodiscard]] ShaderMetadataComparison compare_shader_metadata(const Asset& source,
                                                               const Asset& rebuilt);
// Property order, descriptions, attributes, default bits, flags and texture
// defaults are independent of DXBC equality and must also survive export.
[[nodiscard]] std::vector<std::string> compare_shader_properties(const Asset& source,
                                                                 const Asset& rebuilt);
// Decodes selector metadata without opening bytecode archives. Returned DXBC
// spans are empty until populated by an archive reader.
[[nodiscard]] std::vector<ShaderVariant> shader_variant_metadata(const Asset& asset);
// Metadata failures may be retained explicitly only for known unverified dummies.
// Such shaders receive no manufactured variant domain or compilation certificate.
void write_shader_variant_rules(std::ostream& output, const Inventory& inventory,
                                const std::map<std::int64_t, std::string>& shader_guids = {},
                                const std::set<std::int64_t>& dummy_shaders = {});
// Keys have sorted, unique keyword names with aligned flags. Source aliases may
// reuse a rebuilt row only after proving identical source payload references,
// metadata and complete DXBC bytes. Every source row remains in the result.
[[nodiscard]] ShaderRowsComparison compare_shader_rows(std::span<const ShaderVariant> source,
                                                       std::span<const ShaderVariant> rebuilt);
// Compares every source Shader against explicit generated PathID container paths
// or a source-bound export identity manifest for readable container paths.
// Reports DXBC, selectors, parameter/input bindings, and serialized render state
// independently. Does not establish dependency, import or runtime parity.
[[nodiscard]] bool compare_shader_bundles(std::ostream& output, const Inventory& source,
                                          const std::vector<Inventory>& rebuilt,
                                          const ProjectIdentities* identities = nullptr);
} // namespace vrca
