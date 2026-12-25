/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Fixed-size object pools backed by static buffers and allocation bitmaps.
 * Replaces every heap allocation of the original ESP-IDF VFS: capacities are
 * known at compile time, so the maximum number of live objects is bounded.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Declare a static pool named @p name holding @p n objects of @p type, plus
 * name ## _alloc() / name ## _free() helpers guarded by a bitmap.
 *
 * _alloc() returns the first free slot or NULL when exhausted (first-fit).
 * _free() accepts only pointers into the pool, so stray pointers are ignored.
 * The caller is responsible for mutual exclusion while allocating.
 */
#define VFS_POOL_DECLARE(name, type, n)                                        \
  static type name##_pool[n];                                                  \
  static uint32_t name##_bitmap[(n) > 0 ? ((n) + 31) / 32 : 1];                \
  static void name##_init(void) {                                              \
    for (int _i = 0; _i < ((n) >> 5); _i++) {                                  \
      name##_bitmap[_i] = 0;                                                   \
    }                                                                          \
  }                                                                            \
  static type *name##_alloc(void) {                                            \
    for (int _i = 0; _i < (int)(n); _i++) {                                    \
      uint32_t _bit = 1u << (_i & 31);                                         \
      if ((name##_bitmap[_i >> 5] & _bit) == 0) {                              \
        name##_bitmap[_i >> 5] |= _bit;                                        \
        return &name##_pool[_i];                                               \
      }                                                                        \
    }                                                                          \
    return NULL;                                                               \
  }                                                                            \
  static void name##_free(type *_p) {                                          \
    if (_p >= name##_pool && _p < name##_pool + (n)) {                         \
      int _i = (int)(_p - name##_pool);                                        \
      name##_bitmap[_i >> 5] &= ~(1u << (_i & 31));                            \
    }                                                                          \
  }

#define VFS_POOL_INIT(name) name##_init()
#define VFS_POOL_ALLOC(name) name##_alloc()
#define VFS_POOL_FREE(name, p) name##_free(p)

#ifdef __cplusplus
}
#endif
