// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/bundle.hpp"
#include "unity_common_bridge.h"
extern "C" {
#include "common/relative_path.h"
}
#include <algorithm>
#include <set>

namespace vrca {
Bytes decompress(ByteView bytes, std::size_t size, unsigned kind) {
    if (size > 1024ULL * 1024 * 1024) {
        throw Error("decompressed block exceeds 1 GiB limit");
    }
    Bytes result(size);
    if (!vrca_decompress(kind, bytes.data(), bytes.size(), result.data(), result.size())) {
        throw Error("invalid compressed block (method " + std::to_string(kind) + ")");
    }
    return result;
}
ByteView Bundle::view(const BundleMember& member) const {
    if (member.offset > payload.size() || member.size > payload.size() - member.offset) {
        throw Error("bundle member exceeds payload: " + member.path);
    }
    return ByteView(payload).subspan(static_cast<std::size_t>(member.offset),
                                     static_cast<std::size_t>(member.size));
}
ByteView streamed_resource(const Bundle& bundle, std::string_view source, std::uint64_t offset,
                           std::uint64_t size) {
    const bool archive = source.starts_with("archive:/");
    auto path = archive ? source.substr(9) : source;
    if (path.size() > 4096 || path.find(':') != path.npos ||
        common_relative_path_validate_utf8(path.data(), path.size()).status !=
            COMMON_RELATIVE_PATH_OK) {
        throw Error("invalid streamed resource path");
    }
    if (archive) {
        const auto separator = path.find('/');
        if (separator == path.npos) {
            throw Error("archive resource path has no member identity");
        }
        path.remove_prefix(separator + 1);
    }
    const BundleMember* selected = nullptr;
    for (const auto& member : bundle.members) {
        if (member.path == path) {
            if (selected || (member.flags & 4U) != 0) {
                throw Error("ambiguous or serialized streamed resource member");
            }
            selected = &member;
        }
    }
    if (!selected) {
        throw Error("missing streamed resource member: " + std::string(path));
    }
    const auto bytes = bundle.view(*selected);
    if (offset > bytes.size() || size > bytes.size() - offset) {
        throw Error("streamed resource range exceeds member");
    }
    return bytes.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size));
}
Bundle read_bundle(ByteView bytes) {
    Reader header(bytes, true);
    if (header.cstring(32) != "UnityFS" || header.uint_value(4) != 8 ||
        header.cstring(32) != "5.x.x") {
        throw Error("expected UnityFS v8 / 5.x.x");
    }
    Bundle bundle;
    bundle.engine_version = header.cstring(128);
    if (!supported_engine(bundle.engine_version)) {
        throw Error("unsupported bundle engine: " + bundle.engine_version);
    }
    if (header.uint_value(8) != bytes.size()) {
        throw Error("bundle declared size differs from file size");
    }
    const auto compressed_size = header.uint_value(4);
    const auto decoded_size = header.uint_value(4);
    const auto flags = header.uint_value(4);
    if ((flags & 0x40) == 0 || (flags & ~0x2ffULL) != 0 || (flags & 0x3f) > 3) {
        throw Error("unsupported bundle flags");
    }
    header.align(16);
    const auto data_start = header.position();
    if ((flags & 0x80) != 0) {
        if (compressed_size > bytes.size() - data_start) {
            throw Error("bundle directory overlaps header");
        }
        header.seek(bytes.size() - static_cast<std::size_t>(compressed_size));
    }
    auto decoded = decompress(header.take(static_cast<std::size_t>(compressed_size)),
                              static_cast<std::size_t>(decoded_size), unsigned(flags & 0x3f));
    const auto block_end = (flags & 0x80) != 0 ? bytes.size() - compressed_size : bytes.size();
    if ((flags & 0x80) != 0) {
        header.seek(data_start);
    }
    if ((flags & 0x200) != 0) {
        header.align(16);
    }
    Reader info(decoded, true);
    (void)info.take(16); // Unity's uncompressed data hash, retained by the original input hash.
    struct Block {
        std::size_t size;
        std::size_t compressed_size;
        unsigned flags;
    };
    std::vector<Block> blocks;
    const auto block_count = info.count();
    std::size_t payload_size = 0;
    for (std::size_t i = 0; i < block_count; ++i) {
        Block block;
        block.size = static_cast<std::size_t>(info.uint_value(4));
        block.compressed_size = static_cast<std::size_t>(info.uint_value(4));
        block.flags = static_cast<unsigned>(info.uint_value(2));
        if ((block.flags & ~0x7fU) != 0 || (block.flags & 0x3fU) > 3 ||
            block.size > 1024ULL * 1024 * 1024 - payload_size) {
            throw Error("unsupported block flags or payload exceeds 1 GiB limit");
        }
        payload_size += block.size;
        blocks.push_back(block);
    }
    const auto member_count = info.count();
    std::set<std::string> names;
    for (std::size_t i = 0; i < member_count; ++i) {
        BundleMember member;
        member.offset = info.uint_value(8);
        member.size = info.uint_value(8);
        member.flags = static_cast<std::uint32_t>(info.uint_value(4));
        member.path = info.cstring();
        if (!names.insert(member.path).second || member.offset > payload_size ||
            member.size > payload_size - member.offset || (member.flags & ~7U) != 0) {
            throw Error("invalid or duplicate bundle member: " + member.path);
        }
        bundle.members.push_back(std::move(member));
    }
    if (info.remaining() != 0) {
        throw Error("trailing bytes in bundle directory");
    }
    bundle.payload.reserve(payload_size);
    for (const auto& block : blocks) {
        if (header.position() > block_end ||
            block.compressed_size > block_end - header.position()) {
            throw Error("compressed block overlaps directory or file end");
        }
        auto bytes_out =
            decompress(header.take(block.compressed_size), block.size, block.flags & 0x3f);
        bundle.payload.insert(bundle.payload.end(), bytes_out.begin(), bytes_out.end());
    }
    if (header.position() != block_end) {
        throw Error("unaccounted bytes in bundle data blocks");
    }
    return bundle;
}
} // namespace vrca
