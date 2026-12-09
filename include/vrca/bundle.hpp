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
// Resolves an exact member identity, optionally prefixed by archive:/OWNER/.
// The returned bounded slice borrows bundle.payload; no host file is accessed.
[[nodiscard]] ByteView streamed_resource(const Bundle& bundle, std::string_view source,
                                         std::uint64_t offset, std::uint64_t size);
[[nodiscard]] Bytes decompress(ByteView bytes, std::size_t size, unsigned kind);
} // namespace vrca
