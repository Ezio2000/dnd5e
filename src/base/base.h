// Base layer: fixed-width types, attributes, small integer helpers and error propagation.
//
// The whole engine core is written against this header only. It needs a C23 *freestanding*
// environment plus the four mem* functions; there is no malloc, stdio, clock, floating point or
// mutable global state anywhere below src/, which is what makes native and WebAssembly builds
// behave bit-for-bit identically.
#pragma once

#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#if __STDC_VERSION__ < 202311L
#error "dnd5e requires a C23 compiler (GCC >= 15 or Clang >= 19)"
#endif

#include <stdckdint.h>

#ifndef unreachable
#define unreachable() __builtin_unreachable()
#endif

#if __has_include(<string.h>)
#include <string.h>
#else // wasm32-unknown-unknown ships no libc headers
void *memcpy(void *restrict dst, const void *restrict src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
#endif

#include "dnd5e/dnd5e.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef size_t usize;
typedef dnd_status status;

// memcpy() that accepts "nothing at all" as (nullptr, 0).
static inline void copy_bytes(void *restrict dst, const void *restrict src, usize n)
{
    if (n > 0)
        memcpy(dst, src, n);
}

// C23 function-type attributes; Clang does not implement them yet.
#if __has_c_attribute(unsequenced)
#define PURE_FN [[unsequenced]]
#else
#define PURE_FN
#endif

#define countof(a) (sizeof(a) / sizeof((a)[0]))
#define STR_(x) #x
#define STR(x) STR_(x)

// Propagate any non-OK status, including DND_PENDING (a player decision is required).
#define TRY(...)                                                                                   \
    do {                                                                                           \
        const status try_status_ = (__VA_ARGS__);                                                  \
        if (try_status_ != DND_OK)                                                                 \
            return try_status_;                                                                    \
    } while (0)

[[nodiscard]] static inline i64 i64_min(i64 a, i64 b) PURE_FN { return a < b ? a : b; }
[[nodiscard]] static inline i64 i64_max(i64 a, i64 b) PURE_FN { return a > b ? a : b; }
[[nodiscard]] static inline i32 imin(i32 a, i32 b) PURE_FN { return a < b ? a : b; }
[[nodiscard]] static inline i32 imax(i32 a, i32 b) PURE_FN { return a > b ? a : b; }
[[nodiscard]] static inline i32 iabs(i32 a) PURE_FN { return a < 0 ? -a : a; }
[[nodiscard]] static inline i32 isign(i32 a) PURE_FN { return (a > 0) - (a < 0); }
[[nodiscard]] static inline i32 iclamp(i32 v, i32 lo, i32 hi) PURE_FN
{
    return v < lo ? lo : v > hi ? hi : v;
}
[[nodiscard]] static inline u32 umin(u32 a, u32 b) PURE_FN { return a < b ? a : b; }
[[nodiscard]] static inline u32 umax(u32 a, u32 b) PURE_FN { return a > b ? a : b; }

// Division rounding toward negative infinity ("round down" in the rules).
[[nodiscard]] static inline i32 floor_div(i32 a, i32 b) PURE_FN
{
    const i32 q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}
[[nodiscard]] static inline i32 ceil_div(i32 a, i32 b) PURE_FN { return -floor_div(-a, b); }

[[nodiscard]] static inline i32 sat_i32(i64 v) PURE_FN
{
    return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (i32)v;
}

// <stdbit.h> is missing from bare wasm32 toolchains; fall back to the equivalent builtins there.
#if __has_include(<stdbit.h>)
#include <stdbit.h>
[[nodiscard]] static inline i32 popcount64(u64 v) PURE_FN { return (i32)stdc_count_ones(v); }
[[nodiscard]] static inline i32 lowest_bit(u64 v) PURE_FN { return (i32)stdc_trailing_zeros(v); }
[[nodiscard]] static inline u32 pow2_ceil(u32 v) PURE_FN { return (u32)stdc_bit_ceil(v); }
#else
[[nodiscard]] static inline i32 popcount64(u64 v) PURE_FN { return __builtin_popcountll(v); }
[[nodiscard]] static inline i32 lowest_bit(u64 v) PURE_FN { return __builtin_ctzll(v); }
[[nodiscard]] static inline u32 pow2_ceil(u32 v) PURE_FN
{
    return v <= 1 ? 1 : UINT32_C(1) << (32 - __builtin_clz(v - 1));
}
#endif
[[nodiscard]] static inline u64 bit64(u32 n) PURE_FN { return n < 64 ? UINT64_C(1) << n : 0; }
#define FOR_BITS(var, mask)                                                                        \
    for (u64 bits_##var = (mask); bits_##var != 0; bits_##var &= bits_##var - 1)                   \
        for (i32 var = lowest_bit(bits_##var), once_##var = 1; once_##var; once_##var = 0)

// Integer square root (floor).
[[nodiscard]] static inline u32 isqrt(u32 v) PURE_FN
{
    u32 r = 0;
    for (u32 bit = UINT32_C(1) << 30; bit != 0; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
    }
    return r;
}

[[nodiscard]] static inline u32 isqrt64(u64 v) PURE_FN // of numbers below 2^62
{
    u64 r = 0;
    for (u64 bit = UINT64_C(1) << (v >> 32 != 0 ? 60 : 30); bit != 0; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
    }
    return (u32)r;
}
[[nodiscard]] static inline u32 isqrt_up(u64 v) PURE_FN // the same, rounded up
{
    const u32 r = isqrt64(v);
    return r + ((u64)r * r < v);
}

// ---------------------------------------------------------------------------------------------
// String views
// ---------------------------------------------------------------------------------------------
typedef struct sv {
    const char *p;
    u32 n;
} sv;

#define SV(lit) ((sv){(lit), sizeof(lit) - 1})

[[nodiscard]] static inline u32 cstr_len(const char *s)
{
    u32 n = 0;
    if (s != nullptr)
        while (s[n] != '\0')
            n++;
    return n;
}
[[nodiscard]] static inline sv sv_from(const char *s) { return (sv){s, cstr_len(s)}; }
[[nodiscard]] static inline bool sv_eq(sv a, sv b)
{
    return a.n == b.n && (a.n == 0 || memcmp(a.p, b.p, a.n) == 0);
}
[[nodiscard]] static inline bool sv_is(sv a, const char *lit) { return sv_eq(a, sv_from(lit)); }

// Copies `s` into a fixed buffer, truncating on a UTF-8 character boundary; always terminates.
static inline void copy_name(char *dst, u32 cap, sv s)
{
    u32 n = umin(s.n, cap - 1);
    while (n > 0 && n < s.n && ((u8)s.p[n] & 0xC0) == 0x80)
        n--;
    if (n > 0)
        memcpy(dst, s.p, n);
    memset(dst + n, 0, cap - n);
}
