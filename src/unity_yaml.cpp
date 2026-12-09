// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/unity_yaml.hpp"
#include "vrca/binary.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <ostream>
#include <set>

namespace vrca {
namespace {
template <typename T> std::string format(T value) {
    if (std::isnan(value)) {
        throw Error("NaN payload cannot be preserved by Unity YAML");
    }
    if (std::isinf(value)) {
        return std::signbit(value) ? "-Infinity" : "Infinity";
    }
    char buffer[64];
    const auto [end, error] =
        std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general,
                      std::numeric_limits<T>::max_digits10);
    if (error != std::errc()) {
        throw Error("cannot format Unity floating-point value");
    }
    return std::string(buffer, end);
}
std::string float32(std::uint32_t bits) {
    if (bits == 0x7fc00000U) {
        return "NaN";
    }
    if (bits == 0xffc00000U) {
        return "-NaN";
    }
    return format(std::bit_cast<float>(bits));
}
} // namespace
std::optional<std::string> unity_builtin_reference(const External& external, std::int64_t path_id) {
    if (path_id <= 0 || external.type != 0 || external.path != "Library/unity default resources" ||
        external.guid != "00000000000000000e00000000000000") {
        return std::nullopt;
    }
    return "{fileID: " + std::to_string(path_id) +
           ", guid: 0000000000000000e000000000000000, type: 0}";
}
std::string unity_float(std::uint64_t bits, unsigned width) {
    if (width == 4) {
        return float32(std::uint32_t(bits));
    }
    if (width == 8) {
        return format(std::bit_cast<double>(bits));
    }
    throw Error("unsupported Unity floating-point width");
}
std::string unity_float(float value) {
    return float32(std::bit_cast<std::uint32_t>(value));
}
void write_unity_typeless(std::ostream& output, ByteView bytes, std::size_t indent) {
    if (bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw Error("Unity TypelessData exceeds its 32-bit byte count");
    }
    output << ' ' << bytes.size() << '\n'
           << std::string(indent, ' ') << "_typelessdata: " << hex(bytes) << '\n';
}
void write_unity_map(std::ostream& output, const Value& value, std::span<const Node> schema,
                     std::size_t indent, const UnityYamlValueWriter& write_value) {
    const auto found = std::find_if(schema.begin(), schema.end(),
                                    [&](const Node& node) { return &node == value.node; });
    if (found == schema.end() || found->type != "map" || !write_value) {
        throw Error("Unity map requires its owning schema and value writer");
    }
    const auto start = std::size_t(found - schema.begin());
    const auto end = found->end;
    if (end > schema.size() || end < start || end - start < 6) {
        throw Error("Unity map schema is truncated");
    }
    // The canonical subtree is map -> Array -> (size, pair -> first, second).
    const auto array_index = start + 1;
    const auto pair_index = start + 3;
    const auto key_index = start + 4;
    const auto value_index = schema[key_index].end;
    const auto* entries = value.array();
    if (!entries || entries->kind != ValueKind::array || entries->node != &schema[array_index] ||
        schema[array_index].name != "Array" || !(schema[array_index].type_flags & 1) ||
        schema[array_index].end != end || schema[array_index + 1].name != "size" ||
        schema[array_index + 1].end != pair_index || schema[pair_index].end != end ||
        schema[key_index].name != "first" || value_index <= key_index || value_index >= end ||
        schema[value_index].name != "second" || schema[value_index].end != end) {
        throw Error("Unity map requires an array of first/second pairs");
    }
    const bool string_keys = schema[key_index].type == "string";
    const auto key_text = [&](const Value& key) {
        if (string_keys && key.kind == ValueKind::string) {
            return json_string(key.text);
        }
        if (!string_keys && key.kind == ValueKind::integer) {
            return key.unsigned_integer ? std::to_string(key.bits) : std::to_string(key.integer());
        }
        throw Error("unsupported Unity map key type " + schema[key_index].type);
    };
    std::set<std::string> numeric_keys;
    for (const auto& entry : entries->children) {
        if (entry.kind != ValueKind::structure || entry.node != &schema[pair_index] ||
            entry.children.size() != 2 || entry.children[0].node != &schema[key_index] ||
            entry.children[1].node != &schema[value_index]) {
            throw Error("Unity map entry does not match its pair schema");
        }
        const auto text = key_text(entry.children[0]);
        if (!string_keys && !numeric_keys.insert(text).second) {
            throw Error("duplicate numeric Unity map key " + text);
        }
    }
    if (entries->children.empty()) {
        output << (string_keys ? " []\n" : " {}\n");
        return;
    }
    output << '\n';
    for (const auto& entry : entries->children) {
        output << std::string(indent + (string_keys ? 0 : 2), ' ') << (string_keys ? "- " : "")
               << key_text(entry.children[0]) << ':';
        write_value(output, entry.children[1], indent + 2);
    }
}
} // namespace vrca
