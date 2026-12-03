// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/binary.hpp"
#include "vrca/value.hpp"
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <span>
#include <string>

namespace vrca {
// Unity 2022's YAMLRead routes float scalars through StringToFloatAccurate.
// Use a decimal with enough digits to round-trip every finite IEEE value.
[[nodiscard]] std::string unity_float(std::uint64_t bits, unsigned width);
[[nodiscard]] std::string unity_float(float value);
// The caller has written the field name and colon. Unity emits TypelessData
// as a byte count followed by a sibling _typelessdata field, not a hex scalar.
void write_unity_typeless(std::ostream& output, ByteView bytes, std::size_t indent);
using UnityYamlValueWriter = std::function<void(std::ostream&, const Value&, std::size_t)>;
// The caller has written the field name and colon. The borrowed schema identifies
// key types even for empty maps; values use the caller's reference relocation.
void write_unity_map(std::ostream& output, const Value& value, std::span<const Node> schema,
                     std::size_t indent, const UnityYamlValueWriter& write_value);
} // namespace vrca
