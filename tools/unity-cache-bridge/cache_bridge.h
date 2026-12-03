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
#ifdef __cplusplus
}
#endif
