#include "world/world.h"

static const usize ROW_SIZE[TB_COUNT] = {
    [TB_ENT] = sizeof(ent),          [TB_ITEM] = sizeof(item),        [TB_EFFECT] = sizeof(effect),
    [TB_ZONE] = sizeof(zone),        [TB_CAST] = sizeof(cast_rec),    [TB_KNOWN] = sizeof(known_spell),
    [TB_USE] = sizeof(use_count),    [TB_CHOICE] = sizeof(choice_rec), [TB_CELL] = sizeof(cell),
};

// The image must not depend on pointer width.
static_assert(sizeof(ent) % 8 == 0 && sizeof(effect) % 8 == 0 && sizeof(zone) % 8 == 0);
static_assert(offsetof(ent, h) == 0 && offsetof(effect, h) == 0 && offsetof(item, h) == 0);

constexpr u32 MAX_INDEX = ID_INDEX_MASK;

usize row_size(enum table_id t) { return ROW_SIZE[t]; }

static usize layout(world *w, const u32 caps[TB_COUNT], u8 *block)
{
    usize at = (sizeof(world_hdr) + 15) & ~(usize)15;
    for (u32 t = 0; t < TB_COUNT; t++) {
        if (w != nullptr)
            w->rows[t] = block + at;
        at = (at + ROW_SIZE[t] * caps[t] + 15) & ~(usize)15;
    }
    return at;
}

status world_create(world *w, const dnd_allocator *a, const u32 caps[TB_COUNT])
{
    const usize size = layout(nullptr, caps, nullptr);
    u8 *block = mem_alloc_zero(a, size);
    if (block == nullptr)
        return DND_E_NOMEM;
    *w = (world){.hdr = (world_hdr *)(void *)block, .block = block, .size = size};
    (void)layout(w, caps, block);
    for (u32 t = 0; t < TB_COUNT; t++)
        w->hdr->t[t] = (table_state){.cap = caps[t], .len = 1};
    return DND_OK;
}

void world_free(world *w, const dnd_allocator *a)
{
    mem_free(a, w->block, w->size);
    *w = (world){};
}

void world_copy(world *dst, const world *src)
{
    const bool same_cells = dst->hdr->cells_version == src->hdr->cells_version &&
                            dst->hdr->t[TB_CELL].len == src->hdr->t[TB_CELL].len;
    *dst->hdr = *src->hdr;
    for (u32 t = 0; t < TB_COUNT; t++)
        if (t != TB_CELL || !same_cells)
            memcpy(dst->rows[t], src->rows[t], ROW_SIZE[t] * src->hdr->t[t].len);
}

status world_grow(world *w, const dnd_allocator *a, enum table_id grow)
{
    u32 caps[TB_COUNT];
    for (u32 t = 0; t < TB_COUNT; t++)
        caps[t] = w->hdr->t[t].cap;
    if (caps[grow] > MAX_INDEX / 2)
        return DND_E_LIMIT;
    caps[grow] *= 2;
    world bigger;
    TRY(world_create(&bigger, a, caps));
    *bigger.hdr = *w->hdr;
    bigger.hdr->t[grow].cap = caps[grow];
    for (u32 t = 0; t < TB_COUNT; t++)
        memcpy(bigger.rows[t], w->rows[t], ROW_SIZE[t] * w->hdr->t[t].len);
    world_free(w, a);
    *w = bigger;
    return DND_OK;
}

void *row_at(const world *w, enum table_id t, u32 index)
{
    return w->rows[t] + ROW_SIZE[t] * index;
}

void *row_get(const world *w, enum table_id t, u32 id)
{
    const u32 index = id_index(id);
    if (index == 0 || index >= w->hdr->t[t].len)
        return nullptr;
    row_hdr *h = row_at(w, t, index);
    return h->id == id ? h : nullptr;
}

void *row_new(world *w, enum table_id t)
{
    table_state *s = &w->hdr->t[t];
    u32 index = s->free_head;
    u32 gen = 0;
    if (index != 0) {
        const row_hdr *h = row_at(w, t, index);
        s->free_head = h->link;
        gen = h->gen;
    } else {
        if (s->len >= s->cap)
            return nullptr;
        index = s->len++;
    }
    row_hdr *h = row_at(w, t, index);
    memset(h, 0, ROW_SIZE[t]);
    h->gen = gen;
    h->id = gen << ID_INDEX_BITS | index;
    s->live++;
    return h;
}

void row_free(world *w, enum table_id t, u32 id)
{
    row_hdr *h = row_get(w, t, id);
    if (h == nullptr)
        return;
    table_state *s = &w->hdr->t[t];
    h->id = 0;
    h->gen = (h->gen + 1) & ID_GEN_MASK;
    h->link = s->free_head;
    s->free_head = id_index(id);
    s->live--;
}

status map_create(world *w, u8 map, enum grid_kind grid, u16 width, u16 height, u8 terrain, u8 light)
{
    if (map == 0 || map >= MAX_MAPS || width == 0 || height == 0)
        return DND_E_ARG;
    const u32 n = (u32)width * height;
    table_state *s = &w->hdr->t[TB_CELL];
    map_rec *m = &w->hdr->maps[map];
    // Reuse the previous area when the map is rebuilt with at most the same size.
    const u32 old = m->used ? (u32)m->w * m->h : 0;
    if (n > old) {
        if (n > s->cap - s->len)
            return DND_E_CAPACITY;
        m->first = s->len;
        s->len += n;
    }
    m->w = width;
    m->h = height;
    m->light = light;
    m->grid = grid;
    m->used = 1;
    cell *cells = row_at(w, TB_CELL, m->first);
    for (u32 i = 0; i < n; i++)
        cells[i] = (cell){.terrain = terrain};
    w->hdr->cells_version++;
    return DND_OK;
}

const cell *map_cell(const world *w, u8 map, i32 x, i32 y)
{
    if (map == 0 || map >= MAX_MAPS)
        return nullptr;
    const map_rec *m = &w->hdr->maps[map];
    if (!m->used || x < 0 || y < 0 || x >= m->w || y >= m->h)
        return nullptr;
    return row_at(w, TB_CELL, m->first + (u32)y * m->w + (u32)x);
}

cell *edit_cell(world *w, u8 map, i32 x, i32 y)
{
    if (map_cell(w, map, x, y) == nullptr)
        return nullptr;
    w->hdr->cells_version++; // snapshots copy the cells only when this has changed
    const map_rec *m = &w->hdr->maps[map];
    return row_at(w, TB_CELL, m->first + (u32)y * m->w + (u32)x);
}

const map_rec *map_info(const world *w, u8 map)
{
    static const map_rec nowhere = {};
    return map < MAX_MAPS ? &w->hdr->maps[map] : &nowhere;
}
