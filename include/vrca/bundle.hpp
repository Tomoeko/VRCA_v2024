// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "vrca/binary.hpp"
namespace vrca {
struct BundleMember {
    std::string path;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint32_t flags = 0;
};
struct Bundle {
    std::string engine_version;
    std::vector<BundleMember> members;
    Bytes payload;
    [[nodiscard]] ByteView view(const BundleMember& member) const;
};
[[nodiscard]] Bundle read_bundle(ByteView bytes);
[[nodiscard]] Bytes decompress(ByteView bytes, std::size_t size, unsigned kind);
} // namespace vrca
