// SPDX-License-Identifier: GPL-3.0-only
#include "cache_bridge.h"
#include <algorithm>
#include <array>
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
