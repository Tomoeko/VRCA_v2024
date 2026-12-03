// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/animation.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace vrca {
namespace {
constexpr std::string_view kAliasPrefix = "__VRCA_HASH_ALIAS_";
constexpr std::string_view kAlphabet =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
constexpr std::size_t kRadix = kAlphabet.size();
constexpr unsigned kPrefixAttempts = 16;

constexpr auto make_crc_table() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < table.size(); ++i) {
        auto state = i;
        for (unsigned bit = 0; bit < 8; ++bit) {
            state = (state >> 1) ^ (0xedb88320U & (0U - (state & 1U)));
        }
        table[i] = state;
    }
    return table;
}
constexpr auto kCrcTable = make_crc_table();

constexpr bool crc_high_bytes_are_unique() {
    std::array<bool, 256> seen{};
    for (const auto value : kCrcTable) {
        const auto high = value >> 24;
        if (seen[high]) {
            return false;
        }
        seen[high] = true;
    }
    return true;
}
static_assert(crc_high_bytes_are_unique());

constexpr auto make_reverse_table() {
    std::array<std::uint8_t, 256> reverse{};
    for (std::size_t i = 0; i < kCrcTable.size(); ++i) {
        reverse[kCrcTable[i] >> 24] = static_cast<std::uint8_t>(i);
    }
    return reverse;
}
constexpr auto kReverseTable = make_reverse_table();

std::uint32_t crc_step(std::uint32_t state, unsigned char byte) {
    return (state >> 8) ^ kCrcTable[(state ^ byte) & 255U];
}

std::uint32_t reverse_crc_step(std::uint32_t state, unsigned char byte) {
    // The old state's shifted high byte is zero, so the new high byte uniquely
    // identifies the table entry and therefore the old low byte.
    const auto index = kReverseTable[state >> 24];
    return ((state ^ kCrcTable[index]) << 8) | (index ^ byte);
}

struct PrefixState {
    std::uint32_t state;
    std::uint32_t characters;
};

std::vector<PrefixState> make_prefix_states(std::string_view prefix) {
    std::vector<PrefixState> states;
    states.reserve(kRadix * kRadix * kRadix);
    const auto initial = ~unity_crc32(prefix);
    for (std::size_t a = 0; a < kRadix; ++a) {
        const auto first = crc_step(initial, kAlphabet[a]);
        for (std::size_t b = 0; b < kRadix; ++b) {
            const auto second = crc_step(first, kAlphabet[b]);
            for (std::size_t c = 0; c < kRadix; ++c) {
                states.push_back({crc_step(second, kAlphabet[c]),
                                  static_cast<std::uint32_t>((a * kRadix + b) * kRadix + c)});
            }
        }
    }
    std::sort(states.begin(), states.end(), [](const auto& a, const auto& b) {
        return a.state == b.state ? a.characters < b.characters : a.state < b.state;
    });
    return states;
}

std::optional<std::string>
find_alias(std::string_view prefix, const std::vector<PrefixState>& states, std::uint32_t target) {
    for (const unsigned char a : kAlphabet) {
        for (const unsigned char b : kAlphabet) {
            for (const unsigned char c : kAlphabet) {
                const auto state =
                    reverse_crc_step(reverse_crc_step(reverse_crc_step(target, c), b), a);
                const auto found =
                    std::lower_bound(states.begin(), states.end(), state,
                                     [](const PrefixState& entry, std::uint32_t value) {
                                         return entry.state < value;
                                     });
                if (found == states.end() || found->state != state) {
                    continue;
                }
                const auto code = found->characters;
                std::string alias(prefix);
                alias += kAlphabet[code / (kRadix * kRadix)];
                alias += kAlphabet[(code / kRadix) % kRadix];
                alias += kAlphabet[code % kRadix];
                alias += static_cast<char>(a);
                alias += static_cast<char>(b);
                alias += static_cast<char>(c);
                return alias;
            }
        }
    }
    return std::nullopt;
}
} // namespace

std::uint32_t unity_crc32(std::string_view text) {
    std::uint32_t state = 0xffffffffU;
    for (const unsigned char byte : text) {
        state = crc_step(state, byte);
    }
    return ~state;
}

std::string unity_crc32_alias(std::uint32_t hash) {
    // This immutable 238,328-entry cache costs about 2 MiB. Splitting the six
    // printable suffix characters bounds the search without arbitrary binary
    // bytes, path separators or invalid UTF-8 in an editable Unity curve.
    static const auto initial_states = make_prefix_states(kAliasPrefix);
    for (unsigned attempt = 0; attempt < kPrefixAttempts; ++attempt) {
        const auto prefix = attempt == 0
                                ? std::string(kAliasPrefix)
                                : std::string(kAliasPrefix) + std::to_string(attempt) + '_';
        const auto retry_states =
            attempt == 0 ? std::vector<PrefixState>{} : make_prefix_states(prefix);
        const auto& states = attempt == 0 ? initial_states : retry_states;
        auto alias = find_alias(prefix, states, ~hash);
        if (alias) {
            if (unity_crc32(*alias) != hash) {
                throw Error("generated animation alias does not preserve its source hash");
            }
            return std::move(*alias);
        }
    }
    throw Error("bounded animation alias search exhausted for hash " + std::to_string(hash));
}
} // namespace vrca
