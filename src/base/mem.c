#include "base/mem.h"

void *mem_realloc(const dnd_allocator *a, void *p, usize old_size, usize new_size)
{
    return a->realloc(a->user, p, old_size, new_size);
}

void *mem_alloc_zero(const dnd_allocator *a, usize size)
{
    void *p = mem_realloc(a, nullptr, 0, size);
    if (p != nullptr)
        memset(p, 0, size);
    return p;
}

void mem_free(const dnd_allocator *a, void *p, usize size)
{
    if (p != nullptr)
        (void)a->realloc(a->user, p, size, 0);
}

void *vec_grow_(const dnd_allocator *a, void *data, u32 *cap, u32 need, usize elem)
{
    const u32 new_cap = umax(pow2_ceil(need), 8);
    usize bytes;
    if (ckd_mul(&bytes, (usize)new_cap, elem))
        return nullptr;
    void *p = mem_realloc(a, data, (usize)*cap * elem, bytes);
    if (p != nullptr)
        *cap = new_cap;
    return p;
}

// --- arena -----------------------------------------------------------------------------------------------------------
struct arena_block {
    arena_block *next;
    usize size; // total bytes including this header
    alignas(16) u8 mem[];
};

constexpr u32 ARENA_BLOCK = 64 * 1024;

void arena_init(arena *a, const dnd_allocator *alloc) { *a = (arena){.alloc = alloc}; }

void arena_free(arena *a)
{
    for (arena_block *b = a->head; b != nullptr;) {
        arena_block *next = b->next;
        mem_free(a->alloc, b, b->size);
        b = next;
    }
    arena_init(a, a->alloc);
}

void *arena_alloc(arena *a, usize size, usize align)
{
    if (size == 0)
        size = 1;
    usize at = ((usize)a->used + align - 1) & ~(align - 1);
    if (a->head == nullptr || at + size > a->cap) {
        const usize payload = size > ARENA_BLOCK ? size : ARENA_BLOCK;
        const usize total = sizeof(arena_block) + payload;
        arena_block *b = payload <= INT32_MAX ? mem_realloc(a->alloc, nullptr, 0, total) : nullptr;
        if (b == nullptr) {
            a->oom = true;
            return nullptr;
        }
        b->next = a->head;
        b->size = total;
        a->head = b;
        a->cap = (u32)payload;
        a->total += total;
        at = 0;
    }
    a->used = (u32)(at + size);
    void *p = a->head->mem + at;
    memset(p, 0, size);
    return p;
}

// --- hashing ---------------------------------------------------------------------------------------------------------
u64 hash_mix(u64 h, u64 v)
{
    h ^= v;
    h *= UINT64_C(0x9E3779B97F4A7C15);
    return h ^ (h >> 32);
}

u64 hash_bytes(const void *p, usize n)
{
    // FNV-1a with a final avalanche; strings here are short identifiers.
    const u8 *b = p;
    u64 h = UINT64_C(0xCBF29CE484222325);
    for (usize i = 0; i < n; i++)
        h = (h ^ b[i]) * UINT64_C(0x100000001B3);
    return hash_mix(h, n);
}

// --- map64 -----------------------------------------------------------------------------------------------------------
static u32 map64_slot(const map64 *m, u64 key)
{
    u32 i = (u32)hash_mix(key, 0) & (m->cap - 1);
    while (m->keys[i] != 0 && m->keys[i] != key)
        i = (i + 1) & (m->cap - 1);
    return i;
}

status map64_put(const dnd_allocator *a, map64 *m, u64 key, u32 val)
{
    if ((m->len + 1) * 4 > m->cap * 3) {
        map64 bigger = {.cap = m->cap == 0 ? 64 : m->cap * 2};
        bigger.keys = mem_alloc_zero(a, sizeof(u64) * bigger.cap);
        bigger.vals = mem_alloc_zero(a, sizeof(u32) * bigger.cap);
        if (bigger.keys == nullptr || bigger.vals == nullptr) {
            map64_free(a, &bigger);
            return DND_E_NOMEM;
        }
        for (u32 i = 0; i < m->cap; i++) {
            if (m->keys[i] != 0) {
                const u32 s = map64_slot(&bigger, m->keys[i]);
                bigger.keys[s] = m->keys[i];
                bigger.vals[s] = m->vals[i];
                bigger.len++;
            }
        }
        map64_free(a, m);
        *m = bigger;
    }
    const u32 s = map64_slot(m, key);
    if (m->keys[s] == 0) {
        m->keys[s] = key;
        m->len++;
    }
    m->vals[s] = val;
    return DND_OK;
}

bool map64_get(const map64 *m, u64 key, u32 *out)
{
    if (m->cap == 0)
        return false;
    const u32 s = map64_slot(m, key);
    if (m->keys[s] != key)
        return false;
    *out = m->vals[s];
    return true;
}

void map64_free(const dnd_allocator *a, map64 *m)
{
    mem_free(a, m->keys, sizeof(u64) * m->cap);
    mem_free(a, m->vals, sizeof(u32) * m->cap);
    *m = (map64){};
}

// --- string pool -----------------------------------------------------------------------------------------------------
static u32 str_slot(const strpool *sp, sv s)
{
    u32 i = (u32)hash_bytes(s.p, s.n) & (sp->cap - 1);
    while (sp->slots[i] != 0 && !sv_eq(sv_from(sp->chars.data + sp->slots[i]), s))
        i = (i + 1) & (sp->cap - 1);
    return i;
}

str_id str_find(const strpool *sp, sv s)
{
    return sp->cap == 0 || s.n == 0 ? 0 : sp->slots[str_slot(sp, s)];
}

status str_intern(const dnd_allocator *a, strpool *sp, sv s, str_id *out)
{
    *out = 0;
    if (sp->chars.len == 0)
        TRY(vec_push(a, &sp->chars, '\0'));
    if (s.n == 0)
        return DND_OK;
    if ((sp->len + 1) * 4 > sp->cap * 3) {
        const u32 cap = sp->cap == 0 ? 256 : sp->cap * 2;
        u32 *slots = mem_alloc_zero(a, sizeof(u32) * cap);
        if (slots == nullptr)
            return DND_E_NOMEM;
        const strpool old = *sp;
        sp->slots = slots;
        sp->cap = cap;
        for (u32 i = 0; i < old.cap; i++)
            if (old.slots[i] != 0)
                sp->slots[str_slot(sp, sv_from(sp->chars.data + old.slots[i]))] = old.slots[i];
        mem_free(a, old.slots, sizeof(u32) * old.cap);
    }
    const u32 slot = str_slot(sp, s);
    if (sp->slots[slot] == 0) {
        TRY(vec_reserve(a, &sp->chars, s.n + 1));
        const u32 at = sp->chars.len;
        memcpy(sp->chars.data + at, s.p, s.n);
        sp->chars.data[at + s.n] = '\0';
        sp->chars.len += s.n + 1;
        sp->slots[slot] = at;
        sp->len++;
    }
    *out = sp->slots[slot];
    return DND_OK;
}

void strpool_free(const dnd_allocator *a, strpool *sp)
{
    vec_free(a, &sp->chars);
    mem_free(a, sp->slots, sizeof(u32) * sp->cap);
    *sp = (strpool){};
}
