// Surfaces: what has been spilled on the ground, burns there or is frozen over, and what becomes of it when it meets
// fire, water or lightning.
//
// A surface is a zone that consists of cells instead of having a shape: it flows around walls, burns away in part, and
// where another one is spilled it gives way. Each cell knows the surface that covers it (cell.pool). Contacts are not
// followed up on the spot but queued: a chain of exploding barrels goes on until nothing reacts any more, whatever
// command has set it off.
#include "engine/session.h"

// --- sets of cells ---------------------------------------------------------------------------------------------------
struct region {
    u8 map;
    i32 wide, high;     // of the whole map
    i32 x0, y0, x1, y1; // where its cells are
    u32 n;
    u8 *has;
};
typedef struct region region;

static status region_open(session *s, u8 map, region *r)
{
    const map_rec *m = map_info(&s->w, map);
    *r = (region){.map = map, .wide = m->w, .high = m->h, .x0 = INT32_MAX, .y0 = INT32_MAX, .x1 = -1, .y1 = -1};
    r->has = mem_alloc_zero(&s->alloc, (usize)m->w * m->h + 1);
    return r->has != nullptr ? DND_OK : DND_E_NOMEM;
}
static void region_close(session *s, region *r) { mem_free(&s->alloc, r->has, (usize)r->wide * (usize)r->high + 1); }

static bool region_has(const region *r, i32 x, i32 y)
{
    return x >= 0 && y >= 0 && x < r->wide && y < r->high && r->has[y * r->wide + x] == 1;
}

static void region_add(region *r, i32 x, i32 y)
{
    r->n += r->has[y * r->wide + x] != 1;
    r->has[y * r->wide + x] = 1;
    r->x0 = imin(r->x0, x);
    r->y0 = imin(r->y0, y);
    r->x1 = imax(r->x1, x);
    r->y1 = imax(r->y1, y);
}

#define FOR_CELLS(r, x, y)                                                                         \
    for (i32 y = (r)->y0; y <= (r)->y1; y++)                                                       \
        for (i32 x = (r)->x0; x <= (r)->x1; x++)                                                   \
            if (region_has((r), x, y))

static point ground_at(session *s, u8 map, i32 x, i32 y)
{
    point p = {.x = (i16)x, .y = (i16)y, .map = map};
    p.z = (i16)height_at(s, p);
    return p;
}

// The cell in the middle of it, or as close to that as any.
static point middle_of(session *s, const region *r)
{
    i64 sx = 0, sy = 0, least = INT64_MAX;
    FOR_CELLS(r, x, y) {
        sx += x;
        sy += y;
    }
    i32 bx = 0, by = 0;
    const i64 n = imax((i32)r->n, 1);
    FOR_CELLS(r, x, y) {
        const i64 dx = x * n - sx, dy = y * n - sy, d = dx * dx + dy * dy;
        if (d < least) {
            least = d;
            bx = x;
            by = y;
        }
    }
    return ground_at(s, r->map, bx, by);
}

static i32 radius_of(session *s, const region *r, point middle) // feet
{
    i32 far = 0;
    FOR_CELLS(r, x, y)
        far = imax(far, point_distance(s, middle, (point){.x = (i16)x, .y = (i16)y, .z = middle.z, .map = r->map}));
    return far;
}

// --- what lies where -------------------------------------------------------------------------------------------------
typedef struct pools { // the surfaces by the numbers that cells know them by
    zone_id zone[UINT8_MAX + 1];
    def_id kind[UINT8_MAX + 1];
} pools;

static void find_pools(session *s, pools *p)
{
    *p = (pools){};
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->pool != 0) {
            p->zone[z->pool] = z->h.id;
            p->kind[z->pool] = z->def;
        }
}

static def_id nature_of(session *s, const cell *c) // the water of a pond
{
    return DB_GET(s->db, terrain, s->db->enum_def[K_TERRAIN][c->terrain])->surface;
}

static def_id kind_of(session *s, const pools *p, const cell *c)
{
    return c->pool != 0 ? p->kind[c->pool] : nature_of(s, c);
}

zone *surface_at(session *s, point p)
{
    const cell *c = map_cell(&s->w, p.map, p.x, p.y);
    if (c == nullptr || c->pool == 0)
        return nullptr;
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->pool == c->pool)
            return z;
    return nullptr;
}

def_id surface_kind(session *s, point p)
{
    const cell *c = map_cell(&s->w, p.map, p.x, p.y);
    const zone *z = surface_at(s, p);
    return c == nullptr ? 0 : z != nullptr ? z->def : nature_of(s, c);
}

static const reaction *reaction_to(const session *s, def_id kind, str_id element)
{
    if (kind == 0 || element == 0)
        return nullptr;
    const zone_def *d = db_zone(s->db, kind);
    for (u32 i = 0; i < d->reactions.n; i++)
        if (d->reactions.p[i].element == element)
            return &d->reactions.p[i];
    return nullptr;
}

// How much of its space a creature has to have in a surface to stand in it. On free maps its feet count rather than all
// of its body: whoever only leans over it is spared.
u32 footing(enum grid_kind g, i32 n) { return space_size(g, g == GRID_FREE ? n - 1 : n); }

// --- telling about it ------------------------------------------------------------------------------------------------
u32 surface_runs(session *s, const zone *z, dnd_run *out, u32 cap)
{
    const map_rec *m = map_info(&s->w, z->pos.map);
    u32 n = 0;
    for (i32 y = 0; y < m->h && z->pool != 0; y++)
        for (i32 x = 0; x < m->w; x++) {
            const i32 from = x;
            while (x < m->w && map_cell(&s->w, z->pos.map, x, y)->pool == z->pool)
                x++;
            if (x == from)
                continue;
            if (n < cap)
                out[n] = (dnd_run){(i16)from, (i16)y, (i16)(x - from)};
            n++;
        }
    return n;
}

static status tell_cells(session *s, const zone *z)
{
    const u32 n = surface_runs(s, z, nullptr, 0);
    dnd_run *runs = arena_array(&s->tmp, dnd_run, n + 1);
    if (runs == nullptr)
        return DND_E_NOMEM;
    (void)surface_runs(s, z, runs, n);
    emit_event(s, &(dnd_event){.type = DND_EV_SURFACE, .runs = runs, .run_count = n,
                               .u.surface = {.zone = (i32)z->h.id, .zone_type = z->def, .map = z->pos.map}});
    return DND_OK;
}

// --- contacts --------------------------------------------------------------------------------------------------------
static status touch_cell(session *s, contact *c, u32 cell)
{
    c->n++;
    return vec_push(&s->alloc, &s->touched, cell);
}

static status queue_contact(session *s, const contact *c)
{
    return c->n == 0 && c->cloud == 0 ? DND_OK : vec_push(&s->alloc, &s->contacts, *c);
}

static bool clouds_react(session *s, const zone *z, str_id what)
{
    return z->pool == 0 && reaction_to(s, z->def, what) != nullptr;
}

// Everything in an area meets fire, water, wind...
status expose_area(session *s, const area_inst *a, str_id what, ent_id by)
{
    const map_rec *m = map_info(&s->w, a->origin.map);
    if (!s->db->reactive || what == 0 || a->origin.map == 0 || !m->used)
        return DND_OK;
    const i32 far = a->shape == AREA_MAP ? INT16_MAX : imax(a->size, a->width) / cell_ft(m->grid) + 8;
    const i32 x0 = imax(a->origin.x - far, 0), x1 = imin(a->origin.x + far, m->w - 1);
    const i32 y0 = imax(a->origin.y - far, 0), y1 = imin(a->origin.y + far, m->h - 1);
    pools p;
    find_pools(s, &p);
    contact c = {.map = a->origin.map, .element = what, .by = by, .first = s->touched.len};
    for (i32 y = y0; y <= y1; y++)
        for (i32 x = x0; x <= x1; x++) {
            const cell *k = map_cell(&s->w, a->origin.map, x, y);
            if (reaction_to(s, kind_of(s, &p, k), what) == nullptr)
                continue;
            const point here = ground_at(s, a->origin.map, x, y);
            if (area_has_cell(s, a, here) && area_gets_to(s, a, here))
                TRY(touch_cell(s, &c, (u32)(y * m->w + x)));
        }
    TRY(queue_contact(s, &c));
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        if (!clouds_react(s, z, what) || zone_area(s, z).origin.map != a->origin.map)
            continue;
        const area_inst cloud = zone_area(s, z);
        bool meet = false;
        for (i32 y = y0; y <= y1 && !meet; y++)
            for (i32 x = x0; x <= x1 && !meet; x++) {
                point here = ground_at(s, a->origin.map, x, y);
                const i32 levels[] = {here.z, a->origin.z, cloud.origin.z};
                for (u32 i = 0; i < countof(levels) && !meet; i++) {
                    here.z = (i16)levels[i];
                    meet = area_has_cell(s, a, here) && area_has_cell(s, &cloud, here);
                }
            }
        if (meet)
            TRY(queue_contact(s, &(contact){.map = c.map, .element = what, .by = by, .cloud = z->h.id}));
    }
    return DND_OK;
}

// The ground under somebody `n` cells wide who stands there, and the clouds around.
status expose_place(session *s, point at, i32 n, str_id what, ent_id by)
{
    const map_rec *m = map_info(&s->w, at.map);
    if (!s->db->reactive || what == 0 || at.map == 0 || !m->used)
        return DND_OK;
    contact c = {.map = at.map, .element = what, .by = by, .first = s->touched.len};
    for (u32 i = 0; i < footing(m->grid, n); i++) {
        const point p = space_cell(m->grid, at, n, i);
        if (map_cell(&s->w, p.map, p.x, p.y) != nullptr && at.z <= height_at(s, p))
            TRY(touch_cell(s, &c, (u32)(p.y * m->w + p.x)));
    }
    TRY(queue_contact(s, &c));
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (clouds_react(s, z, what)) {
            const area_inst cloud = zone_area(s, z);
            if (area_has_cell(s, &cloud, at))
                TRY(queue_contact(s, &(contact){.map = c.map, .element = what, .by = by, .cloud = z->h.id}));
        }
    return DND_OK;
}

// --- laying it out ---------------------------------------------------------------------------------------------------
// Nothing lies on a wall or over an abyss.
static bool is_ground(session *s, point p)
{
    const terrain_def *t = terrain_at(s, p);
    return !t->blocks_move && !t->bottomless;
}

// Where something runs that is spilled at a point: over the ground within the area, around walls, down a step but not
// up again.
static status flow(session *s, const area_inst *a, region *r)
{
    const enum grid_kind g = grid_of(&s->w, a->origin.map);
    const i32 up = g == GRID_FREE ? 1 : 0, down = LEDGE / cell_ft(g);
    vec(u32) line = {};
    status st = DND_OK;
    const cell *start = map_cell(&s->w, r->map, a->origin.x, a->origin.y);
    if (start == nullptr || !is_ground(s, a->origin))
        return DND_OK;
    constexpr u8 SEEN = 2; // but it isn't part of the area itself
    const bool whole = a->shape == AREA_MAP;
    if (area_has_cell(s, a, a->origin))
        region_add(r, a->origin.x, a->origin.y);
    else
        r->has[a->origin.y * r->wide + a->origin.x] = SEEN;
    st = vec_push(&s->alloc, &line, (u32)(a->origin.y * r->wide + a->origin.x));
    for (u32 i = 0; i < line.len && st == DND_OK; i++) {
        const point p = ground_at(s, r->map, (i32)line.data[i] % r->wide, (i32)line.data[i] / r->wide);
        point next[6];
        const u32 n = cells_at_sides(g, p, next);
        for (u32 k = 0; k < n && st == DND_OK; k++) {
            point q = next[k];
            if (map_cell(&s->w, q.map, q.x, q.y) == nullptr || r->has[q.y * r->wide + q.x] != 0 || !is_ground(s, q))
                continue;
            const i32 rise = height_at(s, q) - p.z;
            q.z = a->origin.z;
            if (rise > up || rise < -down || (!whole && !area_has_cell(s, a, q)))
                continue;
            region_add(r, q.x, q.y);
            st = vec_push(&s->alloc, &line, (u32)(q.y * r->wide + q.x));
        }
    }
    vec_free(&s->alloc, &line);
    return st;
}

static void cover(session *s, const region *r, u8 pool)
{
    FOR_CELLS(r, x, y)
        edit_cell(&s->w, r->map, x, y)->pool = pool;
}

static u8 unused_pool(session *s)
{
    pools p;
    find_pools(s, &p);
    for (u32 i = 1; i <= UINT8_MAX; i++)
        if (p.zone[i] == 0)
            return (u8)i;
    return 0;
}

typedef struct standing { // who is in which surface
    zone_id zone;
    ent_id who;
} standing;
typedef struct standings {
    standing *at;
    u32 n, cap;
} standings;

static status note_standings(session *s, u8 map, standings *l)
{
    *l = (standings){.cap = 9 * s->w.hdr->t[TB_ENT].live + 1}; // a large space may well touch several of them
    l->at = arena_array(&s->tmp, standing, l->cap);
    if (l->at == nullptr)
        return DND_E_NOMEM;
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        FOR_ROWS(&s->w, TB_ENT, ent, e)
            if (z->pool != 0 && z->pos.map == map && !e->dead && l->n < l->cap && zone_covers(s, z, e))
                l->at[l->n++] = (standing){z->h.id, e->h.id};
    return DND_OK;
}

// Those under whose feet something has changed hear of it, and so does everybody of what is left of the surfaces.
static status sort_out(session *s, u8 map, const standings *l, const u32 *before)
{
    for (u32 i = 0; i < l->n; i++) {
        const zone *z = zone_get(&s->w, l->at[i].zone);
        ent *e = E(s, l->at[i].who);
        if (z != nullptr && e != nullptr && !zone_covers(s, z, e))
            TRY(zone_left(s, l->at[i].zone, l->at[i].who));
    }
    u32 after[UINT8_MAX + 1];
    count_cells(s, map, after);
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        if (z->pool == 0 || z->pos.map != map || before[z->pool] == after[z->pool])
            continue;
        if (after[z->pool] == 0)
            TRY(zone_remove(s, z->h.id));
        else if (before[z->pool] != 0)
            TRY(tell_cells(s, z));
    }
    return DND_OK;
}

void count_cells(session *s, u8 map, u32 by_pool[UINT8_MAX + 1])
{
    memset(by_pool, 0, (UINT8_MAX + 1) * sizeof *by_pool);
    const map_rec *m = map_info(&s->w, map);
    for (i32 y = 0; y < m->h; y++)
        for (i32 x = 0; x < m->w; x++)
            by_pool[map_cell(&s->w, map, x, y)->pool]++;
}

// Puts a new surface on the ground: on these cells if somebody has chosen them, else where it flows. What it meets
// there reacts to it, or it reacts to that; anything else gives way. Nothing may be left of it in the end.
static status lay(session *s, zone *z, region *r, const region *chosen)
{
    const zone_def *d = db_zone(s->db, z->def);
    pools p;
    find_pools(s, &p);
    if (chosen != nullptr) {
        FOR_CELLS(chosen, x, y)
            region_add(r, x, y);
    } else {
        area_inst a = zone_area(s, z);
        a.pool = 0;
        TRY(flow(s, &a, r));
    }
    contact given = {.map = r->map, .element = d->element, .by = z->source, .first = s->touched.len};
    FOR_CELLS(r, x, y) { // what lies there reacts to it, and that takes up the place
        const def_id old = kind_of(s, &p, map_cell(&s->w, r->map, x, y));
        const reaction *how = old != z->def ? reaction_to(s, old, d->element) : nullptr;
        if (chosen != nullptr || how == nullptr || how->stays)
            continue;
        TRY(touch_cell(s, &given, (u32)(y * r->wide + x)));
        r->has[y * r->wide + x] = 0;
        r->n--;
    }
    TRY(queue_contact(s, &given));
    for (u32 i = 0; i < d->reactions.n && chosen == nullptr; i++) { // it reacts to what lies there
        contact taken = {.map = r->map, .element = d->reactions.p[i].element, .by = z->source, .first = s->touched.len};
        FOR_CELLS(r, x, y) {
            const def_id old = kind_of(s, &p, map_cell(&s->w, r->map, x, y));
            if (old != 0 && old != z->def && db_zone(s->db, old)->element == taken.element)
                TRY(touch_cell(s, &taken, (u32)(y * r->wide + x)));
        }
        TRY(queue_contact(s, &taken));
    }
    FOR_CELLS(r, x, y) { // water in a pond makes no difference
        const def_id nature = nature_of(s, map_cell(&s->w, r->map, x, y));
        if (nature == z->def || (nature != 0 && d->element != 0 && db_zone(s->db, nature)->element == d->element)) {
            edit_cell(&s->w, r->map, x, y)->pool = 0;
            r->has[y * r->wide + x] = 0;
            r->n--;
        }
    }
    cover(s, r, z->pool);
    return DND_OK;
}

status surface_lay(session *s, zone_id id, const region *chosen)
{
    zone *z = zone_get(&s->w, id);
    region r;
    z->pool = unused_pool(s);
    if (z->pool == 0 || z->pos.map == 0 || !map_info(&s->w, z->pos.map)->used) {
        z->pool = 0;
        return DND_OK; // there are too many already, or no ground
    }
    TRY(region_open(s, z->pos.map, &r));
    standings before;
    u32 cells[UINT8_MAX + 1];
    count_cells(s, r.map, cells);
    status st = note_standings(s, r.map, &before);
    if (st == DND_OK)
        st = lay(s, z, &r, chosen);
    const bool some = r.n > 0;
    region_close(s, &r);
    TRY(st);
    if (!some)
        z->pool = 0;
    cells[z->pool] = 0;
    return sort_out(s, z->pos.map, &before, cells);
}

status surface_told(session *s, zone_id id)
{
    const zone *z = zone_get(&s->w, id);
    return z != nullptr && z->pool != 0 ? tell_cells(s, z) : DND_OK;
}

void surface_dries(session *s, const zone *z)
{
    const map_rec *m = map_info(&s->w, z->pos.map);
    for (i32 y = 0; y < m->h && z->pool != 0; y++)
        for (i32 x = 0; x < m->w; x++)
            if (map_cell(&s->w, z->pos.map, x, y)->pool == z->pool)
                edit_cell(&s->w, z->pos.map, x, y)->pool = 0;
}

// --- reactions -------------------------------------------------------------------------------------------------------
static status run_reaction(session *s, const reaction *r, zone_id id, ent_id by)
{
    const zone *z = zone_get(&s->w, id);
    if (r->code.at == 0 || z == nullptr)
        return DND_OK;
    rctx c = ctx_for_zone(s, z);
    if (by != 0 && E(s, by) != nullptr)
        c.self = c.source = by;
    c.hook = c.harmful = true;
    const status st = vm_run(&c, r->code, nullptr);
    return is_refusal(st) ? DND_OK : st;
}

// Something new in the place of the old, as large as that was unless it never gets as large.
static status rise(session *s, def_id what, point at, i32 size, i32 lasts, ent_id by, i32 dc, const region *cells,
                   zone_id *out)
{
    *out = 0;
    if (what == 0)
        return DND_OK;
    const zone_def *d = db_zone(s->db, what);
    const i32 most = d->area.size.code.at == 0 ? imax(d->area.size.k, 5) : size;
    return zone_create(s, &(zone_args){.def = what, .at = at, .seconds = lasts, .source = by, .dc = dc,
                                       .size = iclamp(size, 5, imax(most, 5)), .cells = d->surface ? cells : nullptr},
                       out);
}

// Makes a region as large as what hangs together with it, all of the same kind.
static status spread(session *s, const pools *p, def_id kind, region *r)
{
    const enum grid_kind g = grid_of(&s->w, r->map);
    vec(u32) line = {};
    status st = DND_OK;
    FOR_CELLS(r, x, y)
        if (st == DND_OK)
            st = vec_push(&s->alloc, &line, (u32)(y * r->wide + x));
    for (u32 i = 0; i < line.len && st == DND_OK; i++) {
        const point here = {.x = (i16)((i32)line.data[i] % r->wide), .y = (i16)((i32)line.data[i] / r->wide),
                            .map = r->map};
        point next[8];
        const u32 n = cells_around(g, here, next);
        for (u32 k = 0; k < n && st == DND_OK; k++) {
            const cell *c = map_cell(&s->w, r->map, next[k].x, next[k].y);
            if (c == nullptr || region_has(r, next[k].x, next[k].y) || kind_of(s, p, c) != kind)
                continue;
            region_add(r, next[k].x, next[k].y);
            st = vec_push(&s->alloc, &line, (u32)(next[k].y * r->wide + next[k].x));
        }
    }
    vec_free(&s->alloc, &line);
    return st;
}

static status react(session *s, const pools *p, def_id kind, const reaction *how, region *r, ent_id by)
{
    zone_id old = 0;
    if (how->spreads)
        TRY(spread(s, p, kind, r));
    FOR_CELLS(r, x, y)
        if (old == 0)
            old = p->zone[map_cell(&s->w, r->map, x, y)->pool];
    const zone *was = zone_get(&s->w, old);
    const i32 dc = was != nullptr ? was->dc : 0;
    by = by != 0 || was == nullptr ? by : was->source;
    if (how->stays)
        return run_reaction(s, how, old, by);
    standings before;
    u32 cells[UINT8_MAX + 1];
    TRY(note_standings(s, r->map, &before));
    count_cells(s, r->map, cells);
    const point at = middle_of(s, r);
    const i32 size = radius_of(s, r, at);
    const bool solid = how->becomes != 0 && db_zone(s->db, how->becomes)->surface;
    zone_id now = 0;
    if (how->becomes == 0) { // the last it does; the script sees all of it as one
        if (was != nullptr)
            cover(s, r, was->pool);
        TRY(run_reaction(s, how, old, by));
    }
    if (!solid)
        FOR_CELLS(r, x, y) { // unless something else has taken its place meanwhile
            const point here = {.x = (i16)x, .y = (i16)y, .map = r->map};
            const zone *lies = surface_at(s, here);
            if (lies != nullptr && lies->def == kind)
                edit_cell(&s->w, r->map, x, y)->pool = 0;
        }
    TRY(rise(s, how->becomes, at, size, how->lasts, by, dc, r, &now));
    if (now != 0)
        TRY(run_reaction(s, how, now, by));
    TRY(sort_out(s, r->map, &before, cells));
    return rise(s, how->releases, at, size, 0, by, dc, nullptr, &now);
}

static status meet_ground(session *s, const contact *c)
{
    const i32 wide = map_info(&s->w, c->map)->w;
    for (u32 i = 0; i < c->n; i++) { // all of one kind at once
        pools p;
        find_pools(s, &p);
        const u32 at = s->touched.data[c->first + i];
        const cell *k = map_cell(&s->w, c->map, (i32)at % wide, (i32)at / wide);
        const def_id kind = k != nullptr ? kind_of(s, &p, k) : 0;
        const reaction *how = reaction_to(s, kind, c->element);
        if (how == nullptr)
            continue;
        region r;
        TRY(region_open(s, c->map, &r));
        for (u32 j = i; j < c->n; j++) {
            const i32 x = (i32)s->touched.data[c->first + j] % wide, y = (i32)s->touched.data[c->first + j] / wide;
            const cell *q = map_cell(&s->w, c->map, x, y);
            if (q != nullptr && kind_of(s, &p, q) == kind) {
                region_add(&r, x, y);
                s->touched.data[c->first + j] = UINT32_MAX; // it reacts once
            }
        }
        const status st = react(s, &p, kind, how, &r, c->by);
        region_close(s, &r);
        TRY(st);
    }
    return DND_OK;
}

static status meet_cloud(session *s, const contact *c)
{
    const zone *z = zone_get(&s->w, c->cloud);
    const reaction *how = z != nullptr ? reaction_to(s, z->def, c->element) : nullptr;
    if (how == nullptr)
        return DND_OK;
    if (how->stays)
        return run_reaction(s, how, c->cloud, c->by);
    const point at = zone_area(s, z).origin;
    const i32 size = z->size, dc = z->dc;
    const ent_id by = c->by != 0 ? c->by : z->source;
    if (how->becomes == 0)
        TRY(run_reaction(s, how, c->cloud, by));
    if ((z = zone_get(&s->w, c->cloud)) != nullptr)
        TRY(z->cast != 0 ? cast_end(s, z->cast) : zone_remove(s, c->cloud));
    zone_id now = 0;
    TRY(rise(s, how->becomes, at, size, how->lasts, by, dc, nullptr, &now));
    if (now != 0)
        TRY(run_reaction(s, how, now, by));
    return rise(s, how->releases, at, size, 0, by, dc, nullptr, &now);
}

status react_now(session *s)
{
    constexpr u32 ENDLESS = 5'000;
    if (s->reacting)
        return DND_OK; // one at a time: whoever is at it already will come to this as well
    s->reacting = true;
    for (u32 i = 0; i < s->contacts.len; i++) {
        const contact c = s->contacts.data[i];
        if (i == ENDLESS)
            return refuse(s, DND_E_LIMIT, "endless_reaction", 0, 0, 0);
        const status st = c.cloud != 0 ? meet_cloud(s, &c) : meet_ground(s, &c);
        if (st != DND_OK && !is_refusal(st)) // what can't happen doesn't
            return st;
    }
    s->contacts.len = s->touched.len = 0;
    s->reacting = false;
    return DND_OK;
}

// Its time is up: what is left where it was.
status surface_fades(session *s, zone_id id)
{
    const zone *z = zone_get(&s->w, id);
    const zone_def *d = db_zone(s->db, z->def);
    if (d->leaves == 0)
        return DND_OK;
    zone_id now = 0;
    const point at = zone_area(s, z).origin;
    const i32 size = z->size, dc = z->dc;
    const ent_id by = z->source;
    if (z->pool == 0)
        return rise(s, d->leaves, at, size, 0, by, dc, nullptr, &now);
    region r;
    TRY(region_open(s, z->pos.map, &r));
    for (i32 y = 0; y < r.high; y++)
        for (i32 x = 0; x < r.wide; x++)
            if (map_cell(&s->w, r.map, x, y)->pool == z->pool)
                region_add(&r, x, y);
    const status st = r.n > 0 ? rise(s, d->leaves, at, size, 0, by, dc, &r, &now) : DND_OK;
    region_close(s, &r);
    return st;
}

// Nothing lies on what is no longer ground.
status bare_walls(session *s, u8 map)
{
    const map_rec *m = map_info(&s->w, map);
    standings before;
    u32 cells[UINT8_MAX + 1];
    count_cells(s, map, cells);
    if (cells[0] == (u32)m->w * m->h)
        return DND_OK;
    TRY(note_standings(s, map, &before));
    for (i32 y = 0; y < m->h; y++)
        for (i32 x = 0; x < m->w; x++)
            if (map_cell(&s->w, map, x, y)->pool != 0 && !is_ground(s, ground_at(s, map, x, y)))
                edit_cell(&s->w, map, x, y)->pool = 0;
    return sort_out(s, map, &before, cells);
}

// Takes surfaces off the ground within some feet of a point.
status wipe_ground(session *s, point at, i32 feet)
{
    const map_rec *m = map_info(&s->w, at.map);
    if (at.map == 0 || !m->used)
        return DND_OK;
    standings before;
    u32 cells[UINT8_MAX + 1];
    TRY(note_standings(s, at.map, &before));
    count_cells(s, at.map, cells);
    const i32 far = feet / cell_ft(m->grid) + 1;
    for (i32 y = imax(at.y - far, 0); y <= imin(at.y + far, m->h - 1); y++)
        for (i32 x = imax(at.x - far, 0); x <= imin(at.x + far, m->w - 1); x++)
            if (map_cell(&s->w, at.map, x, y)->pool != 0 &&
                point_distance(s, at, (point){.x = (i16)x, .y = (i16)y, .z = at.z, .map = at.map}) <= feet)
                edit_cell(&s->w, at.map, x, y)->pool = 0;
    return sort_out(s, at.map, &before, cells);
}
