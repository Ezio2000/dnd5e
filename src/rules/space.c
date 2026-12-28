// Geometry on the grid: distance, lines, cover, areas of effect, light and sight.
//
// All math is exact integer arithmetic. Lines and areas work in "half cells": the center of cell x
// is 2x+1 and its corners are 2x and 2x+2, so both centers and corners are representable.
#include "engine/session.h"

constexpr i32 FT = 5; // feet per cell

bool same_map(const ent *a, const ent *b)
{
    return a->pos.map == b->pos.map && a->pos.map != MAP_ELSEWHERE;
}

i32 space_of(session *s, ent *e)
{
    const i32 z = size_of(s, e);
    return z <= SZ_MEDIUM ? 1 : z - SZ_MEDIUM + 1;
}

// --- distance: count cells by the shortest route, diagonals included -----------------------------------------
static i32 gap(i32 a, i32 an, i32 b, i32 bn)
{
    if (a + an <= b)
        return b - (a + an) + 1;
    if (b + bn <= a)
        return a - (b + bn) + 1;
    return 0;
}

i32 distance_ft(session *s, ent *a, ent *b)
{
    if (a->h.id == b->h.id)
        return 0;
    if (!same_map(a, b))
        return INT32_MAX;
    if (a->pos.map == 0)
        return FT; // without a grid everyone is within reach
    const i32 an = space_of(s, a), bn = space_of(s, b);
    const i32 dx = gap(a->pos.x, an, b->pos.x, bn), dy = gap(a->pos.y, an, b->pos.y, bn);
    const i32 dz = gap(a->pos.z, an, b->pos.z, bn);
    return imax(imax(dx, dy), dz) * FT;
}

i32 distance_point(session *s, ent *a, point p)
{
    if (a->pos.map != p.map || p.map == MAP_ELSEWHERE)
        return INT32_MAX;
    if (p.map == 0)
        return FT;
    const i32 n = space_of(s, a);
    return imax(imax(gap(a->pos.x, n, p.x, 1), gap(a->pos.y, n, p.y, 1)), gap(a->pos.z, n, p.z, 1)) * FT;
}

i32 point_distance(point a, point b)
{
    if (a.map != b.map || a.map == MAP_ELSEWHERE)
        return INT32_MAX;
    if (a.map == 0)
        return FT;
    return imax(imax(iabs(a.x - b.x), iabs(a.y - b.y)), iabs(a.z - b.z)) * FT;
}

// --- allegiance -------------------------------------------------------------------------------------------------
bool is_ally(session *, const ent *a, const ent *b) { return a->team == b->team && a->kind != ENT_OBJECT; }
bool is_enemy(session *, const ent *a, const ent *b)
{
    return a->team != b->team && a->kind != ENT_OBJECT && b->kind != ENT_OBJECT;
}

// --- terrain ------------------------------------------------------------------------------------------------------
const terrain_def *terrain_at(session *s, point p)
{
    const cell *c = map_cell(&s->w, p.map, p.x, p.y);
    return c == nullptr ? nullptr : DB_GET(s->db, terrain, s->db->enum_def[K_TERRAIN][c->terrain]);
}

i32 height_at(session *s, point p)
{
    const cell *c = map_cell(&s->w, p.map, p.x, p.y);
    return c != nullptr ? c->height : 0;
}

// Does the cell stop movement / sight / effects at level z?
static bool cell_blocks(session *s, u8 map, i32 x, i32 y, i32 z, bool sight)
{
    const cell *c = map_cell(&s->w, map, x, y);
    if (c == nullptr)
        return true;
    const terrain_def *t = DB_GET(s->db, terrain, s->db->enum_def[K_TERRAIN][c->terrain]);
    if (z < c->height)
        return true; // inside a hill
    return sight ? t->blocks_sight : t->blocks_move && t->cover == 3;
}

static bool zone_blocks_cell(session *s, point p, bool sight)
{
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if ((sight ? d->blocks_sight : d->blocks_line)) {
            const area_inst a = zone_barrier(s, z);
            if (area_has_cell(s, &a, p))
                return true;
        }
    }
    return false;
}

static bool any_blocking_zone(session *s, bool sight)
{
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if (sight ? d->blocks_sight : d->blocks_line)
            return true;
    }
    return false;
}

// Does the segment (in half cells) pass through the open interior of cell (cx, cy)?
static bool crosses_cell(i32 x0, i32 y0, i32 x1, i32 y1, i32 cx, i32 cy)
{
    const i32 lx = 2 * cx, ly = 2 * cy, hx = lx + 2, hy = ly + 2;
    if (imax(x0, x1) <= lx || imin(x0, x1) >= hx || imax(y0, y1) <= ly || imin(y0, y1) >= hy)
        return false;
    const i32 dx = x1 - x0, dy = y1 - y0;
    const i32 c0 = dx * (ly - y0) - dy * (lx - x0), c1 = dx * (ly - y0) - dy * (hx - x0);
    const i32 c2 = dx * (hy - y0) - dy * (lx - x0), c3 = dx * (hy - y0) - dy * (hx - x0);
    const bool pos = c0 > 0 || c1 > 0 || c2 > 0 || c3 > 0;
    const bool neg = c0 < 0 || c1 < 0 || c2 < 0 || c3 < 0;
    return pos && neg;
}

typedef struct ray {
    i32 x0, y0, z0, dx, dy, dz;
    u8 map;
    bool sight, zones;
} ray;

static bool blocks_ray(session *s, const ray *r, i32 cx, i32 cy)
{
    // Height of the line above this cell, interpolated along the longer axis.
    const i32 len = imax(iabs(r->dx), iabs(r->dy));
    const i32 at = iabs(r->dx) >= iabs(r->dy) ? iabs(2 * cx + 1 - r->x0) : iabs(2 * cy + 1 - r->y0);
    const i32 z = len == 0 ? r->z0 : r->z0 + floor_div(r->dz * imin(at, len), len);
    return cell_blocks(s, r->map, cx, cy, z, r->sight) ||
           (r->zones && zone_blocks_cell(s, (point){.x = (i16)cx, .y = (i16)cy, .z = (i16)z, .map = r->map},
                                         r->sight));
}

// A line along the seam of two blocked cells, or through the corner where two of them meet, doesn't
// slip through.
static bool blocked_at_seam(session *s, const ray *r)
{
    const i32 x1 = r->x0 + r->dx, y1 = r->y0 + r->dy;
    if (r->dy == 0 && (r->y0 & 1) == 0) {
        for (i32 cx = (imin(r->x0, x1) + 1) >> 1; 2 * cx + 2 <= imax(r->x0, x1); cx++)
            if (blocks_ray(s, r, cx, r->y0 / 2 - 1) && blocks_ray(s, r, cx, r->y0 / 2))
                return true;
    } else if (r->dx == 0 && (r->x0 & 1) == 0) {
        for (i32 cy = (imin(r->y0, y1) + 1) >> 1; 2 * cy + 2 <= imax(r->y0, y1); cy++)
            if (blocks_ray(s, r, r->x0 / 2 - 1, cy) && blocks_ray(s, r, r->x0 / 2, cy))
                return true;
    } else if (r->dx != 0 && r->dy != 0) {
        const bool rising = (r->dx > 0) == (r->dy > 0);
        for (i32 x = (imin(r->x0, x1) + 2) & ~1; x < imax(r->x0, x1); x += 2) {
            const i32 num = r->dy * (x - r->x0);
            if (num % r->dx != 0 || ((r->y0 + num / r->dx) & 1) != 0)
                continue;
            const i32 cx = x / 2, cy = (r->y0 + num / r->dx) / 2;
            if (rising ? blocks_ray(s, r, cx - 1, cy) && blocks_ray(s, r, cx, cy - 1)
                       : blocks_ray(s, r, cx - 1, cy - 1) && blocks_ray(s, r, cx, cy))
                return true;
        }
    }
    return false;
}

// Walks the cells between two half-cell points; false when an obstacle interrupts the line. The
// cells of the two ends don't count.
static bool trace(session *s, u8 map, i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, bool sight,
                  point end_a, point end_b, bool zones)
{
    const i32 lo_x = imin(x0, x1) >> 1, hi_x = imax(x0, x1) >> 1;
    const i32 lo_y = imin(y0, y1) >> 1, hi_y = imax(y0, y1) >> 1;
    const i32 dx = x1 - x0, dy = y1 - y0;
    const ray r = {x0, y0, z0, dx, dy, z1 - z0, map, sight, zones};
    for (i32 cy = lo_y; cy <= hi_y; cy++) {
        // Only the span of cells this row of the segment can touch.
        i32 from = lo_x, to = hi_x;
        if (dy != 0) {
            const i32 ya = iclamp(2 * cy, imin(y0, y1), imax(y0, y1));
            const i32 yb = iclamp(2 * cy + 2, imin(y0, y1), imax(y0, y1));
            const i32 xa = x0 + floor_div(dx * (ya - y0), dy), xb = x0 + floor_div(dx * (yb - y0), dy);
            from = imax(lo_x, (imin(xa, xb) >> 1) - 1);
            to = imin(hi_x, (imax(xa, xb) >> 1) + 1);
        }
        for (i32 cx = from; cx <= to; cx++) {
            if ((cx == end_a.x && cy == end_a.y) || (cx == end_b.x && cy == end_b.y))
                continue;
            if (crosses_cell(x0, y0, x1, y1, cx, cy) && blocks_ray(s, &r, cx, cy))
                return false;
        }
    }
    return !blocked_at_seam(s, &r);
}

bool line_clear(session *s, point a, point b, bool sight)
{
    if (a.map != b.map || a.map == MAP_ELSEWHERE)
        return false;
    if (a.map == 0)
        return true;
    const bool zones = any_blocking_zone(s, sight);
    return trace(s, a.map, 2 * a.x + 1 - a.corner, 2 * a.y + 1 - a.corner, a.z,
                 2 * b.x + 1 - b.corner, 2 * b.y + 1 - b.corner, b.z, sight, a, b, zones);
}

// The surface of something solid is within view, or reach, if one of the open cells in front of it is.
bool faces(session *s, point from, point p, bool sight)
{
    if (line_clear(s, from, p, sight))
        return true;
    if (from.map != p.map || !cell_blocks(s, p.map, p.x, p.y, p.z, sight))
        return false;
    for (i32 i = 0; i < 4; i++) {
        point q = p;
        q.x = (i16)(q.x + (i == 0) - (i == 1));
        q.y = (i16)(q.y + (i == 2) - (i == 3));
        if (!cell_blocks(s, q.map, q.x, q.y, q.z, sight) && line_clear(s, from, q, sight))
            return true;
    }
    return false;
}

// --- cover: 0 none, 1 half, 2 three-quarters, 3 total ----------------------------------------------------------------
static u8 creature_cover(session *s, point from, ent_id from_ent, ent *target, i32 tx, i32 ty)
{
    // Another creature in between grants Half Cover.
    FOR_ROWS(&s->w, TB_ENT, ent, o) {
        if (o->h.id == from_ent || o->h.id == target->h.id || o->dead || o->pos.map != from.map ||
            o->h.id == target->mount || o->h.id == target->rider || o->carrier != 0)
            continue;
        const i32 n = space_of(s, o);
        if (iabs(o->pos.z - target->pos.z) >= n && iabs(o->pos.z - from.z) >= n)
            continue;
        for (i32 y = 0; y < n; y++)
            for (i32 x = 0; x < n; x++) {
                const i32 cx = o->pos.x + x, cy = o->pos.y + y;
                if ((cx == from.x && cy == from.y) || (cx == tx && cy == ty))
                    continue;
                if (crosses_cell(2 * from.x + 1, 2 * from.y + 1, 2 * tx + 1, 2 * ty + 1, cx, cy)) {
                    const monster_def *m = o->kind == ENT_OBJECT ? stat_block(s, o) : nullptr;
                    return m != nullptr && m->size >= size_of(s, target) + 1 ? 2 : 1;
                }
            }
    }
    return 0;
}

u8 cover_between(session *s, point from, ent_id from_ent, ent *target)
{
    if (from.map != target->pos.map || from.map == MAP_ELSEWHERE)
        return 3;
    if (from.map == 0)
        return 0;
    const i32 n = space_of(s, target);
    const bool zones = any_blocking_zone(s, false);
    ent *shooter = E(s, from_ent);
    const i32 fn = shooter != nullptr ? space_of(s, shooter) : 1;
    u8 best = 3;
    // The attacker uses its most favorable cell and corner; the target its most exposed cell.
    for (i32 fy = 0; fy < fn && best > 0; fy++)
        for (i32 fx = 0; fx < fn && best > 0; fx++) {
            const point f = {.x = (i16)(from.x + fx), .y = (i16)(from.y + fy), .z = from.z, .map = from.map};
            for (i32 ty = 0; ty < n && best > 0; ty++)
                for (i32 tx = 0; tx < n && best > 0; tx++) {
                    const point t = {.x = (i16)(target->pos.x + tx), .y = (i16)(target->pos.y + ty),
                                     .z = target->pos.z, .map = from.map};
                    if (f.x == t.x && f.y == t.y) {
                        best = 0;
                        break;
                    }
                    i32 fewest = 4;
                    for (i32 c = 0; c < 4 && fewest > 0; c++) {
                        const i32 ox = 2 * f.x + (c & 1) * 2, oy = 2 * f.y + (c >> 1) * 2;
                        i32 blocked = 0;
                        for (i32 k = 0; k < 4; k++)
                            blocked += !trace(s, from.map, ox, oy, f.z, 2 * t.x + (k & 1) * 2,
                                              2 * t.y + (k >> 1) * 2, t.z, false, f, t, zones);
                        fewest = imin(fewest, blocked);
                    }
                    u8 cover = fewest == 0 ? 0 : fewest <= 2 ? 1 : fewest == 3 ? 2 : 3;
                    if (cover == 3 && line_clear(s, f, t, false))
                        cover = 2;
                    if (cover < 2)
                        cover = (u8)imax(cover, creature_cover(s, f, from_ent, target, t.x, t.y));
                    best = (u8)imin(best, cover);
                }
        }
    const terrain_def *own = terrain_at(s, target->pos);
    if (own != nullptr && own->cover > best && own->cover < 3 && point_distance(from, target->pos) > FT)
        best = own->cover;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if (d->cover > best && zone_covers(s, z, target)) {
            const area_inst a = zone_area(s, z);
            if (!area_has_cell(s, &a, from))
                best = d->cover;
        }
    }
    if (target->section_of != 0 && best < 3)
        return 0; // the rest of the wall doesn't shelter a piece of it
    return best == 3 ? 3 : (u8)iclamp(stat_value(s, target, ST_COVER, 0, best, nullptr, nullptr), best, 2);
}

// --- areas of effect --------------------------------------------------------------------------------------------------------
bool area_has_cell(session *s, const area_inst *a, point p)
{
    if (a->shape == AREA_MAP)
        return a->origin.map == p.map;
    if (a->origin.map == 0 || a->origin.map != p.map)
        return false;
    for (u32 i = 0; a->gaps != nullptr && i < a->gaps->n_gaps; i++) {
        const opening g = a->gaps->gaps[i];
        if (p.x >= g.x && p.x < g.x + g.cells && p.y >= g.y && p.y < g.y + g.cells)
            return false;
    }
    const point o = a->origin;
    // Offsets from the point of origin to the cell's center, in half cells.
    const i32 ox = 2 * o.x + 1 - o.corner, oy = 2 * o.y + 1 - o.corner;
    const i32 vx = 2 * p.x + 1 - ox, vy = 2 * p.y + 1 - oy, vz = 2 * (p.z - o.z);
    const i32 r = 2 * a->size / FT; // size in half cells
    switch (a->shape) {
    case AREA_NONE: return p.x == o.x && p.y == o.y;
    case AREA_MAP: return true;
    case AREA_SPHERE: return vx * vx + vy * vy + vz * vz <= r * r;
    case AREA_CYLINDER:
        return vx * vx + vy * vy <= r * r && p.z >= o.z - 1 && (p.z - o.z) * FT < imax(a->width, FT);
    case AREA_CUBE: {
        const i32 n = imax(a->size / FT, 1);
        const i32 half = (n - 1 + o.corner) / 2; // around the point, as far as an even number of cells allows
        i32 x0 = o.x - half, y0 = o.y - half;
        if (a->dir_x != 0 || a->dir_y != 0) {
            // The origin lies on a face: the cube extends away from it, centered sideways.
            x0 = a->dir_x > 0 ? o.x + 1 : a->dir_x < 0 ? o.x - n : o.x - n / 2;
            y0 = a->dir_y > 0 ? o.y + 1 : a->dir_y < 0 ? o.y - n : o.y - n / 2;
        }
        return p.x >= x0 && p.x < x0 + n && p.y >= y0 && p.y < y0 + n && p.z >= o.z - (n - 1) / 2 &&
               p.z <= o.z + n;
    }
    case AREA_CONE: {
        const i64 dx = a->dir_x, dy = a->dir_y, len2 = dx * dx + dy * dy;
        const i64 dot = vx * dx + vy * dy, cross = vx * dy - vy * dx;
        if (dot <= 0 || dot * dot > (i64)r * r * len2)
            return false;
        // Width equals distance: |perpendicular| <= along / 2, with a quarter-cell of tolerance.
        const i64 side = cross < 0 ? -cross : cross;
        return 2 * side <= dot + (i64)isqrt((u32)len2) / 2 && 
               iabs(vz) * 2 <= (i32)isqrt((u32)(vx * vx + vy * vy)) + 2;
    }
    case AREA_LINE: {
        const i64 dx = a->dir_x, dy = a->dir_y, len2 = dx * dx + dy * dy;
        const i64 dot = vx * dx + vy * dy, cross = vx * dy - vy * dx;
        if (dot <= 0 || dot * dot > (i64)r * r * len2)
            return false;
        const i64 w = imax(a->width, FT) / FT; // half the width, in half cells
        return cross * cross <= w * w * len2 && iabs(vz) <= 2;
    }
    case AREA_WALL: { // from the origin along the direction
        const i64 dx = a->dir_x, dy = a->dir_y, len2 = imax((i32)(dx * dx + dy * dy), 1);
        const i64 dot = vx * dx + vy * dy, cross = vx * dy - vy * dx;
        const i64 w = imax(a->thick, FT) / FT; // half the thickness, in half cells
        return dot >= 0 && dot * dot < (i64)r * r * len2 && cross * cross <= w * w * len2 &&
               p.z >= o.z && (p.z - o.z) * FT < imax(a->width, FT);
    }
    case AREA_RING: { // the outermost cells of a circle
        const i32 d2 = vx * vx + vy * vy, inner = imax(r - 2 * ceil_div(imax(a->thick, FT), FT), 0);
        return d2 <= r * r && d2 > inner * inner && p.z >= o.z && (p.z - o.z) * FT < imax(a->width, FT);
    }
    case AREA_EMANATION: {
        ent *h = E(s, a->host);
        const i32 n = h != nullptr ? space_of(s, h) : 1;
        const i32 dx = gap(o.x, n, p.x, 1), dy = gap(o.y, n, p.y, 1), dz = gap(o.z, n, p.z, 1);
        return imax(imax(dx, dy), dz) * FT <= a->size;
    }
    }
    return false;
}

bool area_has_entity(session *s, const area_inst *a, ent *e)
{
    if (e->pos.map != a->origin.map || e->pos.map == MAP_ELSEWHERE)
        return false;
    if (a->shape == AREA_MAP)
        return true;
    if (e->pos.map == 0) // areas without a grid: only what is attached to a creature is certain
        return a->shape == AREA_EMANATION && a->host != e->h.id && a->host != 0;
    const i32 n = space_of(s, e);
    for (i32 z = 0; z < n; z++)
        for (i32 y = 0; y < n; y++)
            for (i32 x = 0; x < n; x++) {
                const point p = {.x = (i16)(e->pos.x + x), .y = (i16)(e->pos.y + y),
                                 .z = (i16)(e->pos.z + z), .map = e->pos.map};
                if (!area_has_cell(s, a, p))
                    continue;
                // Total Cover from the point of origin excludes a location.
                if (a->shape == AREA_WALL || a->shape == AREA_RING || line_clear(s, a->origin, p, false))
                    return true;
            }
    return false;
}

u32 area_entities(session *s, const area_inst *a, ent_id *out, u32 cap)
{
    u32 n = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (!e->dead && n < cap && area_has_entity(s, a, e))
            out[n++] = e->h.id;
    return n;
}

// --- light ---------------------------------------------------------------------------------------------------------------------
i32 effect_glow(session *s, const effect *f, i32 *bright, i32 *dim)
{
    const effect_def *d = db_effect(s->db, f->def);
    *bright = d->shines ? num_now(s, f->owner, f->h.id, d->light_bright) : 0;
    *dim = d->shines ? num_now(s, f->owner, f->h.id, d->light_dim) : 0;
    return *bright + *dim;
}

static void shine(i32 distance, i32 bright, i32 dim, u8 *level)
{
    if (bright > 0 && distance <= bright)
        *level = 3;
    else if (bright + dim > 0 && distance <= bright + dim && *level < 2)
        *level = 2;
}

u8 light_at(session *s, point p)
{
    const cell *c = map_cell(&s->w, p.map, p.x, p.y);
    if (c == nullptr)
        return p.map == 0 ? 3 : 1;
    u8 level = c->light != 0 ? c->light : map_info(&s->w, p.map)->light;
    if (level == 0)
        level = 3;
    i32 dark_level = -1;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if (d->magic_dark && z->level > dark_level) {
            const area_inst a = zone_area(s, z);
            if (area_has_cell(s, &a, p))
                dark_level = z->level;
        }
    }
    bool dispelled = false;
    if (level < 3 || dark_level >= 0) {
        FOR_ROWS(&s->w, TB_ZONE, zone, z) {
            const zone_def *d = db_zone(s->db, z->def);
            const bool shines = d->light_bright > 0 || d->light_dim > 0;
            if ((shines || d->lit != 0) && z->pos.map == p.map) {
                if (dark_level >= 0 && z->level <= dark_level)
                    continue; // magical darkness swallows weaker light
                u8 lit = 0;
                if (shines && line_clear(s, z->pos, p, false))
                    shine(point_distance(z->pos, p), d->light_bright, d->light_dim, &lit);
                if (d->lit > lit) {
                    const area_inst a = zone_area(s, z);
                    if (area_has_cell(s, &a, p))
                        lit = d->lit;
                }
                if (lit > 0)
                    dispelled = true;
                level = (u8)imax(level, lit);
            }
        }
    }
    if (dark_level >= 0 && !dispelled)
        return 0;
    if (level >= 3)
        return level;
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (e->pos.map != p.map)
            continue;
        i32 bright = 0, dim = 0;
        for (item_id id = e->item_first; id != 0;) {
            const item *i = item_get(&s->w, id);
            id = i->next;
            const item_def *d = db_item(s->db, i->def);
            if (i->lit) {
                bright = imax(bright, i->hooded ? 0 : d->light_bright);
                dim = imax(dim, i->hooded ? d->hood : d->light_dim);
            }
        }
        effect *f;
        def_id def;
        const effect_def *d;
        for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
            i32 b = 0, m = 0;
            if (d->shines && def == f->def && effect_glow(s, f, &b, &m) > 0) {
                bright = imax(bright, b);
                dim = imax(dim, m);
            }
        }
        if (bright + dim > 0 && point_distance(e->pos, p) <= bright + dim &&
            line_clear(s, e->pos, p, false))
            shine(point_distance(e->pos, p), bright, dim, &level);
        if (level >= 3)
            break;
    }
    return level;
}

bool in_sunlight(session *s, ent *e)
{
    const point p = e->pos;
    if (p.map == 0 || p.map >= MAX_MAPS || light_at(s, p) < 3)
        return p.map == 0 && s->w.hdr->maps[0].sunlit;
    if (map_info(&s->w, p.map)->sunlit)
        return true;
    const str_id sun = str_find(&s->db->strings, SV("sunlight"));
    if (sun == 0)
        return false;
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (db_has_tag(s->db, z->def, sun)) {
            const zone_def *d = db_zone(s->db, z->def);
            const area_inst a = zone_area(s, z);
            if (area_has_entity(s, &a, e) || point_distance(z->pos, p) <= d->light_bright + d->light_dim)
                return true;
        }
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (db_has_tag(s->db, f->def, sun)) {
            ent *o = E(s, f->owner);
            i32 b = 0, m = 0;
            if (o != nullptr && distance_ft(s, o, e) <= effect_glow(s, f, &b, &m))
                return true;
        }
    return false;
}

u8 obscurement_at(session *s, point p)
{
    const terrain_def *t = terrain_at(s, p);
    u8 o = t != nullptr ? t->obscured : 0;
    if (map_info(&s->w, p.map)->heavy_rain)
        o = (u8)imax(o, 1);
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if (d->obscured > o) {
            const area_inst a = zone_area(s, z);
            if (area_has_cell(s, &a, p))
                o = d->obscured;
        }
    }
    return o;
}

// --- sight -----------------------------------------------------------------------------------------------------------------------
bool in_sight_line(session *s, ent *a, ent *b)
{
    if (!same_map(a, b))
        return false;
    const i32 an = space_of(s, a), bn = space_of(s, b);
    for (i32 i = 0; i < an * an; i++) {
        const point p = {.x = (i16)(a->pos.x + i % an), .y = (i16)(a->pos.y + i / an),
                         .z = (i16)(a->pos.z + an - 1), .map = a->pos.map};
        for (i32 k = 0; k < bn * bn; k++) {
            const point q = {.x = (i16)(b->pos.x + k % bn), .y = (i16)(b->pos.y + k / bn),
                             .z = (i16)(b->pos.z + bn - 1), .map = b->pos.map};
            if (line_clear(s, p, q, true))
                return true;
        }
    }
    return false;
}

// The effect keeps its bearer in plain view of whoever is behind it (Mind Spike).
static bool revealed_to(session *s, const ent *e, ent_id viewer)
{
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        if (flag_in(d->flags, FL_REVEALED) && f->source == viewer)
            return true;
    return false;
}

static bool sees_cell(session *s, ent *a, point p, i32 distance)
{
    if (distance <= sense_range(s, a, ST_TRUESIGHT))
        return obscurement_at(s, p) < 2;
    if (has_flag(s, a, FL_CANT_SEE))
        return false;
    if (obscurement_at(s, p) == 2 || obscurement_at(s, a->pos) == 2)
        return false;
    const u8 light = light_at(s, p);
    if (light >= 2)
        return true;
    return (light == 1 || has_flag(s, a, FL_DEVILS_SIGHT)) && distance <= sense_range(s, a, ST_DARKVISION);
}

bool can_see(session *s, ent *a, ent *b)
{
    if (a->h.id == b->h.id)
        return !has_flag(s, a, FL_CANT_SEE);
    if (!same_map(a, b) || has_flag(s, a, FL_UNAWARE))
        return false;
    const i32 d = distance_ft(s, a, b);
    // The Ethereal Plane looks onto the Material one, 60 feet far; the other way it takes special senses.
    if (on_other_plane(s, a, b) && !((has_flag(s, a, FL_ETHEREAL) || has_flag(s, a, FL_SEES_ETHEREAL)) && d <= 60) &&
        (has_flag(s, a, FL_ETHEREAL) || (!has_flag(s, a, FL_SEES_INVISIBLE) && d > sense_range(s, a, ST_TRUESIGHT))))
        return false;
    if (d > sense_range(s, a, ST_XRAY) && !in_sight_line(s, a, b))
        return false;
    if (d <= sense_range(s, a, ST_BLINDSIGHT))
        return true;
    if (d <= sense_range(s, a, ST_TRUESIGHT))
        return sees_cell(s, a, b->pos, d);
    const monster_def *m = stat_block(s, a);
    if (m != nullptr && m->blind_beyond)
        return false;
    if (has_flag(s, b, FL_INVISIBLE) && !has_flag(s, a, FL_SEES_INVISIBLE) &&
        !(has_flag(s, b, FL_REVEALED) && revealed_to(s, b, a->h.id)))
        return false;
    return sees_cell(s, a, b->pos, d);
}

bool can_see_point(session *s, ent *a, point p)
{
    if (a->pos.map != p.map || p.map == MAP_ELSEWHERE || has_flag(s, a, FL_UNAWARE))
        return false;
    const i32 d = distance_point(s, a, p);
    if (d > sense_range(s, a, ST_XRAY) && !faces(s, a->pos, p, true))
        return false;
    return d <= sense_range(s, a, ST_BLINDSIGHT) || sees_cell(s, a, p, d);
}

bool can_hear(session *s, ent *a, ent *b)
{
    return same_map(a, b) && !has_flag(s, a, FL_CANT_HEAR) && !has_flag(s, a, FL_UNAWARE) &&
           !has_flag(s, a, FL_SILENCED) && !has_flag(s, b, FL_SILENCED);
}

// --- occupancy -------------------------------------------------------------------------------------------------------------------------
static bool overlaps(session *s, ent *o, i32 x, i32 y, i32 z, i32 n)
{
    const i32 on = space_of(s, o);
    return o->pos.x < x + n && x < o->pos.x + on && o->pos.y < y + n && y < o->pos.y + on &&
           o->pos.z < z + n && z < o->pos.z + on;
}

ent_id entity_at(session *s, point p, ent_id except)
{
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->h.id != except && !o->dead && o->pos.map == p.map && o->carrier == 0 &&
            overlaps(s, o, p.x, p.y, p.z, 1))
            return o->h.id;
    return 0;
}

// Cliffs, ledges and ladders can be climbed by anybody, walls only by spiders and the like. The smooth walls of a pit
// take a Climb Speed or climbing gear.
bool has_hold(session *s, ent *e, point p)
{
    const terrain_def *here = terrain_at(s, p);
    const bool spider = has_flag(s, e, FL_SPIDER_CLIMB);
    if (here == nullptr)
        return false;
    if (here->climb)
        return true;
    if (here->smooth && !spider && speed_of(s, e, MM_CLIMB) == 0) {
        bool gear = false;
        for (item_id id = e->item_first; id != 0 && !gear;) {
            const item *i = item_get(&s->w, id);
            gear = db_has_tag(s->db, i->def, str_find(&s->db->strings, SV("climbing_gear")));
            id = i->next;
        }
        if (!gear)
            return false;
    }
    const i32 n = space_of(s, e);
    for (i32 y = -1; y <= n; y++)
        for (i32 x = -1; x <= n; x++) {
            if (x >= 0 && x < n && y >= 0 && y < n)
                continue;
            const point q = {.x = (i16)(p.x + x), .y = (i16)(p.y + y), .z = p.z, .map = p.map};
            const terrain_def *t = terrain_at(s, q);
            if (t != nullptr && (height_at(s, q) > p.z - 1 || (spider && t->blocks_move)))
                return true;
        }
    return false;
}

bool in_water(session *s, ent *e)
{
    if (map_info(&s->w, e->pos.map)->underwater)
        return true;
    const terrain_def *t = terrain_at(s, e->pos);
    return t != nullptr && t->liquid && !e->flying && e->pos.z <= height_at(s, e->pos) && !has_flag(s, e, FL_WATER_WALK);
}

bool map_exists(const session *s, u8 map) { return map != 0 && map < MAX_MAPS && s->w.hdr->maps[map].used; }

i16 usual_level(session *s, const ent *mover, point p)
{
    const i32 ground = height_at(s, p);
    const bool afloat = mover != nullptr && mover->pos.map == p.map &&
                        (mover->flying || map_info(&s->w, p.map)->underwater);
    return (i16)(afloat ? imax(mover->pos.z, ground) : ground);
}

bool in_the_air(session *s, point p)
{
    return p.map != 0 && p.map != MAP_ELSEWHERE && !map_info(&s->w, p.map)->underwater && p.z > height_at(s, p);
}

bool is_underwater(session *s, ent *e)
{
    return in_water(s, e) && (map_info(&s->w, e->pos.map)->underwater || terrain_at(s, e->pos)->deep);
}

// One of them walks the Border Ethereal: they don't get in each other's way.
bool on_other_plane(session *s, ent *a, ent *b) { return has_flag(s, a, FL_ETHEREAL) != has_flag(s, b, FL_ETHEREAL); }

bool cuts_corner(session *s, ent *e, point to)
{
    const point from = e->pos;
    if (from.x == to.x || from.y == to.y)
        return false;
    const point a = {.x = to.x, .y = from.y, .z = from.z, .map = from.map};
    const point b = {.x = from.x, .y = to.y, .z = from.z, .map = from.map};
    const terrain_def *ta = terrain_at(s, a), *tb = terrain_at(s, b);
    if (ta == nullptr || tb == nullptr || ta->blocks_move || tb->blocks_move)
        return true;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) { // walls of magic: only where two of their cells meet
        const zone_def *d = db_zone(s->db, z->def);
        if (!d->blocks_move && !d->confines)
            continue;
        const area_inst area = zone_barrier(s, z);
        const bool in = area_has_entity(s, &area, e);
        if ((in ? d->confines : d->blocks_move) && area_has_cell(s, &area, a) != in &&
            area_has_cell(s, &area, b) != in && zone_affects(s, z, e))
            return true;
    }
    return false;
}

bool can_stand(session *s, ent *e, point p, bool ignore_creatures)
{
    if (p.map == 0 || p.map == MAP_ELSEWHERE)
        return true;
    const i32 n = space_of(s, e);
    const bool ghost = has_flag(s, e, FL_INCORPOREAL), glides = has_tagged_effect(s, e, "earth_glide");
    for (i32 y = 0; y < n; y++)
        for (i32 x = 0; x < n; x++) {
            const cell *c = map_cell(&s->w, p.map, p.x + x, p.y + y);
            if (c == nullptr)
                return false;
            const terrain_def *t = DB_GET(s->db, terrain, s->db->enum_def[K_TERRAIN][c->terrain]);
            if ((t->blocks_move && !ghost && !(t->earth && glides)) || p.z < c->height)
                return false;
            const point q = {.x = (i16)(p.x + x), .y = (i16)(p.y + y), .z = p.z, .map = p.map};
            FOR_ROWS(&s->w, TB_ZONE, zone, z) {
                const zone_def *d = db_zone(s->db, z->def);
                if (!d->blocks_move && !d->confines)
                    continue;
                const area_inst a = zone_barrier(s, z);
                const bool there = area_has_cell(s, &a, q);
                if (there ? !d->blocks_move : !d->confines)
                    continue;
                if (area_has_entity(s, &a, e) != there && zone_affects(s, z, e))
                    return false;
            }
        }
    if (ignore_creatures)
        return true;
    const bool tiny = size_of(s, e) == SZ_TINY;
    FOR_ROWS(&s->w, TB_ENT, ent, o) {
        if (o->h.id == e->h.id || o->dead || o->pos.map != p.map || o->h.id == e->mount ||
            o->h.id == e->rider || o->carrier != 0 || o->h.id == e->carrier)
            continue;
        if (!overlaps(s, o, p.x, p.y, p.z, n) || on_other_plane(s, e, o))
            continue;
        if (tiny && size_of(s, o) == SZ_TINY)
            continue; // four Tiny creatures share a square
        if (has_flag(s, o, FL_SHARED_SPACE) || has_flag(s, e, FL_SHARED_SPACE))
            continue;
        return false;
    }
    return true;
}

point nearest_free(session *s, ent *e, point p)
{
    for (i32 r = 0; r <= 12; r++)
        for (i32 dy = -r; dy <= r; dy++)
            for (i32 dx = -r; dx <= r; dx++) {
                if (imax(iabs(dx), iabs(dy)) != r)
                    continue;
                point q = {.x = (i16)(p.x + dx), .y = (i16)(p.y + dy), .z = p.z, .map = p.map};
                q.z = (i16)imax(q.z, height_at(s, q));
                if (can_stand(s, e, q, false))
                    return q;
            }
    // No room anywhere near: stay put, or at least on the map.
    if (e->pos.map == p.map && map_cell(&s->w, p.map, e->pos.x, e->pos.y) != nullptr)
        return e->pos;
    const map_rec *m = map_info(&s->w, p.map);
    if (m->w > 0) {
        p.x = (i16)iclamp(p.x, 0, m->w - 1);
        p.y = (i16)iclamp(p.y, 0, m->h - 1);
    }
    return p;
}
