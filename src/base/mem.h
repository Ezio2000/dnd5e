// Memory: host allocator plumbing, growable vectors, block arena, string interner, hash map.
#pragma once

#include "base/base.h"

// ---------------------------------------------------------------------------------------------
// Allocator helpers. All memory comes from the allocator the host passed in.
// ---------------------------------------------------------------------------------------------
[[nodiscard]] void *mem_realloc(const dnd_allocator *a, void *p, usize old_size, usize new_size);
[[nodiscard]] void *mem_alloc_zero(const dnd_allocator *a, usize size);
void mem_free(const dnd_allocator *a, void *p, usize size);

// ---------------------------------------------------------------------------------------------
// Typed growable vector. `vec(T)` is an anonymous struct type; elements may move on push.
// ---------------------------------------------------------------------------------------------
#define vec(T)                                                                                     \
    struct {                                                                                       \
        T *data;                                                                                   \
        void *grown_; /* scratch for vec_reserve */                                                \
        u32 len, cap;                                                                              \
    }

[[nodiscard]] void *vec_grow_(const dnd_allocator *a, void *data, u32 *cap, u32 need, usize elem);

#define vec_reserve(alloc, v, extra)                                                               \
    ((v)->len + (extra) <= (v)->cap ? DND_OK                                                       \
     : ((v)->grown_ = vec_grow_((alloc), (v)->data, &(v)->cap, (v)->len + (extra),                 \
                                sizeof *(v)->data)) != nullptr                                     \
         ? ((v)->data = (v)->grown_, DND_OK)                                                       \
         : DND_E_NOMEM)

// Appends `item`; evaluates to a status.
#define vec_push(alloc, v, item)                                                                   \
    (vec_reserve((alloc), (v), 1) == DND_OK ? ((v)->data[(v)->len++] = (item), DND_OK)             \
                                            : DND_E_NOMEM)

#define vec_free(alloc, v)                                                                         \
    do {                                                                                           \
        mem_free((alloc), (v)->data, (usize)(v)->cap * sizeof *(v)->data);                         \
        *(v) = (typeof(*(v))){};                                                                   \
    } while (0)

// ---------------------------------------------------------------------------------------------
// Arena: chained blocks, freed all at once. Addresses are stable.
// ---------------------------------------------------------------------------------------------
typedef struct arena_block arena_block;
typedef struct arena {
    const dnd_allocator *alloc;
    arena_block *head;
    u32 used, cap; // within head
    usize total;
    bool oom;      // an allocation has failed
} arena;

void arena_init(arena *a, const dnd_allocator *alloc);
void arena_free(arena *a);
[[nodiscard]] void *arena_alloc(arena *a, usize size, usize align); // zeroed; nullptr on OOM
#define arena_new(a, T) ((T *)arena_alloc((a), sizeof(T), alignof(T)))
#define arena_array(a, T, n) ((T *)arena_alloc((a), sizeof(T) * (usize)(n), alignof(T)))

// ---------------------------------------------------------------------------------------------
// Hash map u64 -> u32 (open addressing, no deletion). Key 0 is reserved.
// ---------------------------------------------------------------------------------------------
typedef struct map64 {
    u64 *keys;
    u32 *vals;
    u32 cap, len;
} map64;

[[nodiscard]] status map64_put(const dnd_allocator *a, map64 *m, u64 key, u32 val);
[[nodiscard]] bool map64_get(const map64 *m, u64 key, u32 *out);
void map64_free(const dnd_allocator *a, map64 *m);

[[nodiscard]] u64 hash_bytes(const void *p, usize n);
[[nodiscard]] u64 hash_mix(u64 h, u64 v);

// ---------------------------------------------------------------------------------------------
// String interner. A str_id is an offset into one contiguous pool of NUL-terminated strings,
// so ids are deterministic (first-come order) and trivially serializable. Id 0 is "".
// ---------------------------------------------------------------------------------------------
typedef u32 str_id;

typedef struct strpool {
    vec(char) chars;
    u32 *slots; // hash slots holding str_id (0 = empty)
    u32 cap, len;
} strpool;

[[nodiscard]] status str_intern(const dnd_allocator *a, strpool *sp, sv s, str_id *out);
[[nodiscard]] str_id str_find(const strpool *sp, sv s); // 0 when absent
void strpool_free(const dnd_allocator *a, strpool *sp);
[[nodiscard]] static inline const char *str_get(const strpool *sp, str_id id)
{
    return id < sp->chars.len ? sp->chars.data + id : "";
}
