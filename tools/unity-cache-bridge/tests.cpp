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
} // namespace
int main() {
    try {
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
