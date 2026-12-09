// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/serialized_file.hpp"
#include <optional>
namespace vrca {
enum class ValueKind { structure, array, string, integer, floating, bytes };
struct Value {
    const Node* node = nullptr;
    ValueKind kind = ValueKind::structure;
    std::uint64_t bits = 0;
    bool unsigned_integer = false;
    unsigned width = 0;
    std::string text;
    ByteView bytes;
    std::vector<Value> children;
    [[nodiscard]] const Value* find(std::string_view name) const;
    [[nodiscard]] std::int64_t integer() const;
    [[nodiscard]] std::string_view string() const;
    [[nodiscard]] const Value* array() const;
};
struct PPtr {
    std::int32_t file_id = 0;
    std::int64_t path_id = 0;
};
struct DecodeLimits {
    std::size_t max_values = 16'777'216;
    std::size_t max_depth = 128;
};
// Byte spans borrow file. Limits apply independently to this complete object;
// zero values admits nothing, and depth zero admits only a childless root.
// Depth limits above 128 are rejected before traversing the schema.
[[nodiscard]] Value decode_object(const SerializedFile& file, const Object& object,
                                  DecodeLimits limits = {});
[[nodiscard]] std::optional<PPtr> as_pptr(const Value& value);
void write_value_json(std::ostream& output, const Value& value);
} // namespace vrca
