// SPDX-License-Identifier: GPL-3.0-only
#include "cache_bridge.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <set>
#include <span>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#elif defined(__linux__)
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace {
constexpr size_t kProbeBytes = 1024;
constexpr size_t kMaxWords = 65536 * 6;

bool read_memory(uintptr_t address, std::span<std::byte> output) {
    if (!address || output.size() > std::numeric_limits<uintptr_t>::max() - address) {
        return false;
    }
#if defined(_WIN32)
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                             output.data(), output.size(), &copied) &&
           copied == output.size();
#elif defined(__APPLE__)
    mach_vm_size_t copied = 0;
    return mach_vm_read_overwrite(mach_task_self(), address, output.size(),
                                  reinterpret_cast<mach_vm_address_t>(output.data()),
                                  &copied) == KERN_SUCCESS &&
           copied == output.size();
#elif defined(__linux__)
    iovec local{output.data(), output.size()};
    iovec remote{reinterpret_cast<void*>(address), output.size()};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) ==
           static_cast<ssize_t>(output.size());
#else
    (void)output;
    return false;
#endif
}
bool write_memory(uintptr_t address, std::span<const std::byte> input) {
#if defined(_WIN32)
    SIZE_T copied = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), input.data(),
                              input.size(), &copied) &&
           copied == input.size();
#elif defined(__APPLE__)
    return mach_vm_write(mach_task_self(), address,
                         reinterpret_cast<vm_offset_t>(const_cast<std::byte*>(input.data())),
                         static_cast<mach_msg_type_number_t>(input.size())) == KERN_SUCCESS;
#elif defined(__linux__)
    iovec local{const_cast<std::byte*>(input.data()), input.size()};
    iovec remote{reinterpret_cast<void*>(address), input.size()};
    return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) ==
           static_cast<ssize_t>(input.size());
#else
    (void)address;
    (void)input;
    return false;
#endif
}
uintptr_t pointer_at(std::span<const std::byte> bytes, size_t offset) {
    uintptr_t value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}
uint32_t word_at(std::span<const std::byte> bytes, size_t offset) {
    uint32_t value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

// Unity 2022.3.22f1 arm64: AnimationClip::GetRange and its settings setter
// identify the allocation at +0x270, byte count at +0x278, and range at +0x600.
// Native rebuild/serialization probes bind the two 48-byte xforms at +0x520
// and +0x550. The managed image fingerprint gates this exact native layout.
constexpr size_t kClipPointerOffset = 0x270;
constexpr size_t kClipSizeOffset = 0x278;
constexpr size_t kClipRangeOffset = 0x600;
constexpr std::array<size_t, 20> kClipFields = {0x520, 0x524, 0x528, 0x530, 0x534, 0x538, 0x53c,
                                                0x540, 0x544, 0x548, 0x550, 0x554, 0x558, 0x560,
                                                0x564, 0x568, 0x56c, 0x570, 0x574, 0x578};

bool animation_profile_supported(uint32_t profile) {
#if defined(__APPLE__) && defined(__aarch64__)
    return profile == VRCA_UNITY_2022_3_22_MAC_ARM64 && sizeof(uintptr_t) == 8 &&
           std::endian::native == std::endian::little;
#else
    (void)profile;
    return false;
#endif
}
struct AnimationCache {
    std::array<std::byte, kClipSizeOffset + sizeof(uint32_t)> object;
    uintptr_t address = 0;
    std::vector<std::byte> bytes;
};
bool read_animation_cache(void* clip, const uint32_t* expected_range, AnimationCache& result) {
    if (!read_memory(reinterpret_cast<uintptr_t>(clip), result.object)) {
        return false;
    }
    result.address = pointer_at(result.object, kClipPointerOffset);
    const auto size = word_at(result.object, kClipSizeOffset);
    if (!result.address || result.address % 16 != 0 || size < kClipRangeOffset + 8 ||
        size > 16 * 1024 * 1024 || size % 4 != 0) {
        return false;
    }
    result.bytes.resize(size);
    return read_memory(result.address, result.bytes) &&
           word_at(result.bytes, kClipRangeOffset) == expected_range[0] &&
           word_at(result.bytes, kClipRangeOffset + 4) == expected_range[1];
}
std::array<uint32_t, 20> animation_fields(std::span<const std::byte> bytes) {
    std::array<uint32_t, 20> result{};
    for (size_t i = 0; i < result.size(); ++i) {
        result[i] = word_at(bytes, kClipFields[i]);
    }
    return result;
}
} // namespace

int vrca_restore_mesh_cache(void* mesh, const uint32_t* current, const uint32_t* original,
                            size_t words, size_t* matched_offset) {
    if (matched_offset) {
        *matched_offset = 0;
    }
    if (sizeof(uintptr_t) != 8 || !mesh || !current || !original || !matched_offset || !words ||
        words % 6 || words > kMaxWords) {
        return 1;
    }
    try {
        const auto expected = std::as_bytes(std::span(current, words));
        const auto replacement = std::as_bytes(std::span(original, words));
        std::array<std::byte, kProbeBytes> object{};
        const auto base = reinterpret_cast<uintptr_t>(mesh);
        if (!read_memory(base, object)) {
            return 2;
        }
        // Unity's native core::vector variants use an allocation pointer and a
        // 64-bit count separated by memory-label metadata. Validate the count
        // and every byte, rather than treating a fixed Mesh offset as an ABI.
        std::set<uintptr_t> candidates;
        size_t offset = 0;
        std::vector<std::byte> observed(expected.size());
        for (size_t at = 0; at + 40 <= object.size(); at += sizeof(uintptr_t)) {
            bool count_matches = false;
            for (const size_t count_offset : {8U, 16U, 24U, 32U}) {
                count_matches |= pointer_at(object, at + count_offset) == words / 6;
            }
            if (!count_matches) {
                continue;
            }
            const auto address = pointer_at(object, at);
            if (!address || address % alignof(float) || !read_memory(address, observed) ||
                !std::equal(observed.begin(), observed.end(), expected.begin(), expected.end())) {
                continue;
            }
            if (candidates.insert(address).second) {
                offset = at;
            }
        }
        if (candidates.size() != 1) {
            return candidates.empty() ? 3 : 4;
        }
        // Recheck ownership and the complete payload immediately before writing.
        std::array<std::byte, kProbeBytes> rechecked{};
        const auto address = *candidates.begin();
        if (!read_memory(base, rechecked) || object != rechecked ||
            !read_memory(address, observed) || observed.size() != expected.size() ||
            !std::equal(observed.begin(), observed.end(), expected.begin(), expected.end())) {
            return 5;
        }
        if (!write_memory(address, replacement) || !read_memory(address, observed) ||
            !std::equal(observed.begin(), observed.end(), replacement.begin(), replacement.end())) {
            return 6;
        }
        *matched_offset = offset;
        return 0;
    } catch (...) {
        // Exceptions cannot cross the Unity P/Invoke boundary.
        return 7;
    }
}

int vrca_read_animation_cache(void* clip, uint32_t profile, const uint32_t* expected_range,
                              uint32_t* transforms, size_t* cache_bytes) {
    if (cache_bytes) {
        *cache_bytes = 0;
    }
    if (!clip || !expected_range || !transforms || !cache_bytes) {
        return VRCA_ANIMATION_CACHE_INVALID_ARGUMENT;
    }
    if (!animation_profile_supported(profile)) {
        return VRCA_ANIMATION_CACHE_UNSUPPORTED_PROFILE;
    }
    try {
        AnimationCache cache;
        if (!read_animation_cache(clip, expected_range, cache)) {
            return VRCA_ANIMATION_CACHE_INVALID_MEMORY;
        }
        const auto fields = animation_fields(cache.bytes);
        std::copy(fields.begin(), fields.end(), transforms);
        *cache_bytes = cache.bytes.size();
        return VRCA_ANIMATION_CACHE_OK;
    } catch (...) {
        return VRCA_ANIMATION_CACHE_EXCEPTION;
    }
}

int vrca_restore_animation_cache(void* clip, uint32_t profile, const uint32_t* expected_range,
                                 const uint32_t* current, const uint32_t* original,
                                 size_t expected_cache_bytes) {
    if (!clip || !expected_range || !current || !original ||
        expected_cache_bytes < kClipRangeOffset + 8 || expected_cache_bytes > 16 * 1024 * 1024) {
        return VRCA_ANIMATION_CACHE_INVALID_ARGUMENT;
    }
    if (!animation_profile_supported(profile)) {
        return VRCA_ANIMATION_CACHE_UNSUPPORTED_PROFILE;
    }
    try {
        AnimationCache cache;
        if (!read_animation_cache(clip, expected_range, cache)) {
            return VRCA_ANIMATION_CACHE_INVALID_MEMORY;
        }
        const auto fields = animation_fields(cache.bytes);
        if (cache.bytes.size() != expected_cache_bytes ||
            !std::equal(fields.begin(), fields.end(), current)) {
            return VRCA_ANIMATION_CACHE_CHANGED;
        }
        AnimationCache rechecked;
        if (!read_animation_cache(clip, expected_range, rechecked) ||
            rechecked.object != cache.object || rechecked.address != cache.address ||
            rechecked.bytes != cache.bytes) {
            return VRCA_ANIMATION_CACHE_CHANGED;
        }
        auto replacement = cache.bytes;
        for (size_t i = 0; i < kClipFields.size(); ++i) {
            std::memcpy(replacement.data() + kClipFields[i], original + i, sizeof(uint32_t));
        }
        // Keep all padding from the current allocation. One bounded write covers
        // the two adjacent xforms; their twenty scalar fields are the only changes.
        const auto transforms = std::span<const std::byte>(replacement).subspan(0x520, 96);
        if (!write_memory(cache.address + 0x520, transforms)) {
            return VRCA_ANIMATION_CACHE_WRITE_FAILED;
        }
        std::vector<std::byte> observed(replacement.size());
        if (!read_memory(cache.address, observed) || observed != replacement) {
            return VRCA_ANIMATION_CACHE_WRITE_FAILED;
        }
        return VRCA_ANIMATION_CACHE_OK;
    } catch (...) {
        return VRCA_ANIMATION_CACHE_EXCEPTION;
    }
}
