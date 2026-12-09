// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#if defined(VRCA_CACHE_BUILD)
#define VRCA_CACHE_EXPORT __declspec(dllexport)
#else
#define VRCA_CACHE_EXPORT __declspec(dllimport)
#endif
#else
#define VRCA_CACHE_EXPORT __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif
// Main-thread Editor helper. The caller supplies the complete cache returned by
// Unity's SerializedObject API. No native class offset is assumed. An incomplete,
// changed or ambiguous match fails without writing. Only the matched live array
// is replaced; the executable, allocation metadata and geometry are untouched.
VRCA_CACHE_EXPORT int vrca_restore_mesh_cache(void* mesh, const uint32_t* current,
                                              const uint32_t* original, size_t words,
                                              size_t* matched_offset);

enum VrcaAnimationCacheStatus {
    VRCA_ANIMATION_CACHE_OK = 0,
    VRCA_ANIMATION_CACHE_INVALID_ARGUMENT = 1,
    VRCA_ANIMATION_CACHE_UNSUPPORTED_PROFILE = 2,
    VRCA_ANIMATION_CACHE_INVALID_MEMORY = 3,
    VRCA_ANIMATION_CACHE_CHANGED = 4,
    VRCA_ANIMATION_CACHE_WRITE_FAILED = 5,
    VRCA_ANIMATION_CACHE_EXCEPTION = 6
};
enum VrcaAnimationCacheProfile { VRCA_UNITY_2022_3_22_MAC_ARM64 = 1 };
// Main-thread Editor bridge. The managed caller must first validate the Editor
// image profile and unchanged clip/GUID/source hashes, and build its live cache.
// Each transform is t.xyz, q.xyzw, s.xyz; the range is start/stop float bits.
// Only these twenty live float fields may be restored. No executable code,
// curve data, array payloads, pointers or allocation metadata are written.
VRCA_CACHE_EXPORT int vrca_read_animation_cache(void* clip, uint32_t profile,
                                                const uint32_t* expected_range,
                                                uint32_t* transforms, size_t* cache_bytes);
VRCA_CACHE_EXPORT int vrca_restore_animation_cache(void* clip, uint32_t profile,
                                                   const uint32_t* expected_range,
                                                   const uint32_t* current,
                                                   const uint32_t* original,
                                                   size_t expected_cache_bytes);
#ifdef __cplusplus
}
#endif
