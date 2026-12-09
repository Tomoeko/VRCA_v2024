// SPDX-License-Identifier: GPL-3.0-only
#include "cache_bridge.h"
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace {
void check(bool value) {
    if (!value) {
        throw std::runtime_error("cache bridge contract failed");
    }
}
void pointer(std::array<std::byte, 1024>& object, size_t at, uintptr_t value) {
    std::memcpy(object.data() + at, &value, sizeof(value));
}
void test_animation_cache() {
    std::array<std::byte, 1024> object{};
    alignas(16) std::array<std::byte, 4096> cache{};
    cache.fill(std::byte{0x5a});
    const std::array<size_t, 20> fields{0x520, 0x524, 0x528, 0x530, 0x534, 0x538, 0x53c,
                                        0x540, 0x544, 0x548, 0x550, 0x554, 0x558, 0x560,
                                        0x564, 0x568, 0x56c, 0x570, 0x574, 0x578};
    const std::array<uint32_t, 2> range{0x3e800000, 0x40100000};
    std::array<uint32_t, 20> current{};
    std::array<uint32_t, 20> original{};
    uint32_t random = 0x97e3a61b;
    for (size_t i = 0; i < current.size(); ++i) {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        current[i] = random;
        original[i] = random ^ 0x6847f23d;
        std::memcpy(cache.data() + fields[i], &current[i], sizeof(uint32_t));
    }
    std::memcpy(cache.data() + 0x600, range.data(), sizeof(range));
    pointer(object, 0x270, reinterpret_cast<uintptr_t>(cache.data()));
    const uint32_t allocation_bytes = uint32_t(cache.size());
    std::memcpy(object.data() + 0x278, &allocation_bytes, sizeof(allocation_bytes));
    std::array<uint32_t, 20> actual{};
    size_t bytes = 0;
    constexpr auto profile = VRCA_UNITY_2022_3_22_MAC_ARM64;
    const auto before = cache;
#if defined(__APPLE__) && defined(__aarch64__)
    check(vrca_read_animation_cache(object.data(), profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_OK);
    check(actual == current && bytes == cache.size());
    auto wrong = current;
    wrong[7] ^= 1;
    check(vrca_restore_animation_cache(object.data(), profile, range.data(), wrong.data(),
                                       original.data(), bytes) == VRCA_ANIMATION_CACHE_CHANGED);
    check(cache == before);
    check(vrca_restore_animation_cache(object.data(), profile, range.data(), current.data(),
                                       original.data(), bytes + 4) == VRCA_ANIMATION_CACHE_CHANGED);
    check(cache == before);
    auto wrong_range = range;
    wrong_range[1] ^= 1;
    check(vrca_restore_animation_cache(object.data(), profile, wrong_range.data(), current.data(),
                                       original.data(),
                                       bytes) == VRCA_ANIMATION_CACHE_INVALID_MEMORY);
    check(cache == before);
    check(vrca_restore_animation_cache(object.data(), profile, range.data(), current.data(),
                                       original.data(), bytes) == VRCA_ANIMATION_CACHE_OK);
    auto expected = before;
    for (size_t i = 0; i < fields.size(); ++i) {
        std::memcpy(expected.data() + fields[i], &original[i], sizeof(uint32_t));
    }
    check(cache == expected); // Padding, other cache fields and arrays stay intact.
    check(vrca_read_animation_cache(object.data(), profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_OK);
    check(actual == original);
    const auto restored = cache;
    pointer(object, 0x270, reinterpret_cast<uintptr_t>(cache.data()) + 4);
    check(vrca_read_animation_cache(object.data(), profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_INVALID_MEMORY);
    check(cache == restored && bytes == 0);
    pointer(object, 0x270, 1);
    check(vrca_read_animation_cache(object.data(), profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_INVALID_MEMORY);
    pointer(object, 0x270, reinterpret_cast<uintptr_t>(cache.data()));
    const uint32_t short_size = 0x600;
    std::memcpy(object.data() + 0x278, &short_size, sizeof(short_size));
    check(vrca_read_animation_cache(object.data(), profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_INVALID_MEMORY);
#else
    check(vrca_read_animation_cache(object.data(), profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_UNSUPPORTED_PROFILE);
    check(cache == before);
#endif
    check(vrca_read_animation_cache(object.data(), 0, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_UNSUPPORTED_PROFILE);
    check(vrca_read_animation_cache(nullptr, profile, range.data(), actual.data(), &bytes) ==
          VRCA_ANIMATION_CACHE_INVALID_ARGUMENT);
    check(vrca_restore_animation_cache(object.data(), profile, range.data(), current.data(),
                                       original.data(),
                                       1) == VRCA_ANIMATION_CACHE_INVALID_ARGUMENT);
}
} // namespace
int main() {
    try {
        test_animation_cache();
        std::array<std::byte, 1024> object{};
        const std::array<uint32_t, 12> current{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
        const std::array<uint32_t, 12> original{12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
        auto cache = current;
        pointer(object, 0x178, reinterpret_cast<uintptr_t>(cache.data()));
        pointer(object, 0x190, 2);
        size_t offset = 0;
        check(vrca_restore_mesh_cache(object.data(), current.data(), original.data(), 12,
                                      &offset) == 0);
        check(cache == original && offset == 0x178);
        cache = current;
        pointer(object, 0x190, 1);
        check(vrca_restore_mesh_cache(object.data(), current.data(), original.data(), 12,
                                      &offset) == 3);
        check(cache == current);
        pointer(object, 0x190, 2);
        auto other = current;
        pointer(object, 0x240, reinterpret_cast<uintptr_t>(other.data()));
        pointer(object, 0x258, 2);
        check(vrca_restore_mesh_cache(object.data(), current.data(), original.data(), 12,
                                      &offset) == 4);
        check(cache == current && other == current);
        object.fill(std::byte{0});
        pointer(object, 0x90, 1); // An unreadable candidate must not fault.
        pointer(object, 0xa8, 2);
        check(vrca_restore_mesh_cache(object.data(), current.data(), original.data(), 12,
                                      &offset) == 3);
        check(vrca_restore_mesh_cache(nullptr, current.data(), original.data(), 12, &offset) == 1);
        check(vrca_restore_mesh_cache(object.data(), current.data(), original.data(), 11,
                                      &offset) == 1);
        std::puts("cache bridge contracts passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
