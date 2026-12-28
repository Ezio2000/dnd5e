// Geometry on the grid: distance, lines, cover, areas of effect, light and sight.
//
// All math is exact integer arithmetic. Lines and areas work with the plane described in grid.h, in which the middles
// of cells and their corners have whole coordinates. Lengths there are counted in half cells.
#include "engine/session.h"

constexpr i32 CLOSE = 5; // feet: where there is no map, everyone is within reach
// On free maps, where every bump in the ground is known, lines run from eye to eye and not from foot to foot.
constexpr i32 EYES = 4;

static enum grid_kind grid_at(const session *s, point p) { return grid_of(&s->w, p.map); }
static spot middle_of(enum grid_kind g, point p)
{
    p.corner = 0;
    return spot_of(g, p);
}

bool same_map(const ent *a, const ent *b)
{
    return a->pos.map == b->pos.map && a->pos.map != MAP_ELSEWHERE;
}

i32 body_weight(session *s, ent *e)
{
    static const i32 usual[] = {10, 40, 160, 900, 4'000, 16'000};
    const monster_def *m = stat_block(s, e);
    return (m != nullptr && m->weight > 0 ? m->weight : usual[iclamp(size_of(s, e), SZ_TINY, SZ_GARGANTUAN)]) +
           (i32)(carried_weight(s, e) / 100);
}

i32 space_of(session *s, ent *e)
{
    const i32 z = size_of(s, e);
    return z <= SZ_MEDIUM ? 1 : z - SZ_MEDIUM + 1;
}

// --- distance: count cells by the shortest route, at any angle upwards -----------------------------------------------
i32 distance_ft(session *s, ent *a, ent *b)
{
    if (a->h.id == b->h.id)
        return 0;
    if (!same_map(a, b))
        return INT32_MAX;
    if (a->pos.map == 0)
        return CLOSE;
    const enum grid_kind g = grid_at(s, a->pos);
    return steps_apart(g, a->pos, space_of(s, a), b->pos, space_of(s, b)) * cell_ft(g);
}

i32 distance_point(session *s, ent *a, point p)
{
    if (a->pos.map != p.map || p.map == MAP_ELSEWHERE)
        return INT32_MAX;
    const enum grid_kind g = grid_at(s, p);
    return p.map == 0 ? CLOSE : steps_apart(g, a->pos, space_of(s, a), p, one_cell(g)) * cell_ft(g);
}

i32 point_distance(session *s, point a, point b)
{
    if (a.map != b.map || a.map == MAP_ELSEWHERE)
        return INT32_MAX;
    const enum grid_kind g = grid_at(s, a);
    return a.map == 0 ? CLOSE : steps_apart(g, a, one_cell(g), b, one_cell(g)) * cell_ft(g);
}

// --- allegiance ------------------------------------------------------------------------------------------------------
bool is_ally(session *, const ent *a, const ent *b) { return a->team == b->team && a->kind != ENT_OBJECT; }
bool is_enemy(session *, const ent *a, const ent *b)
{
    return a->team != b->team && a->kind != ENT_OBJECT && b->kind != ENT_OBJECT;
}

// --- terrain ---------------------------------------------------------------------------------------------------------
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

// Does the cell stop movement / sight / effects at this height?
static bool cell_blocks(session *s, point p, bool sight)
{
    const cell *c = map_cell(&s->w, p.map, p.x, p.y);
    if (c == nullptr)
        return true;
    const terrain_def *t = DB_GET(s->db, terrain, s->db->enum_def[K_TERRAIN][c->terrain]);
    if (p.z < c->height)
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

// --- lines -----------------------------------------------------------------------------------------------------------
// What a cell looks like from its middle: its corners and, for each pair of opposite sides, the direction across them
// and how far out they are.
typedef struct outline {
    u32 corners, sides;
    i8 corner[6][2], side[3][3];
} outline;

static const outline SQUARE = {4, 2, {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}, {{1, 0, 1}, {0, 1, 1}}};
static const outline HEXAGON = {6, 3, {{0, -2}, {1, -1}, {1, 1}, {0, 2}, {-1, 1}, {-1, -1}},
                                {{1, 0, 1}, {1, 1, 2}, {1, -1, 2}}};

static const outline *outline_of(enum grid_kind g) { return is_hex(g) ? &HEXAGON : &SQUARE; }

// Does the line from a to b pass through the open interior of the cell that has its middle there?
static bool crosses(const outline *o, spot a, spot b, spot middle)
{
    const spot p = from_to(middle, a), q = from_to(middle, b);
    for (u32 i = 0; i < o->sides; i++) {
        const i8 *k = o->side[i];
        const i32 u = k[0] * p.x + k[1] * p.y, v = k[0] * q.x + k[1] * q.y;
        if (imax(u, v) <= -k[2] || imin(u, v) >= k[2])
            return false;
    }
    bool left = false, right = false; // there are corners on this side of the line
    for (u32 i = 0; i < o->corners; i++) {
        const i32 c = (q.x - p.x) * (o->corner[i][1] - p.y) - (q.y - p.y) * (o->corner[i][0] - p.x);
        left |= c < 0;
        right |= c > 0;
    }
    return left && right;
}

typedef struct ray {
    enum grid_kind grid;
    u8 map;
    spot a, b;
    i32 z, dz; // where it starts, how much it rises
    bool sight, zones;
} ray;

static bool blocks_ray(session *s, const ray *r, spot middle)
{
    point p = cell_of(r->grid, middle, r->map);
    p.z = (i16)r->z;
    if (r->dz != 0) { // the height of the line above this cell; on squares along the longer axis
        const spot way = from_to(r->a, r->b), here = from_to(r->a, middle);
        const bool square = !is_hex(r->grid), wide = iabs(way.x) >= iabs(way.y);
        const i64 len = !square ? dot(r->grid, way, way) : wide ? iabs(way.x) : iabs(way.y);
        const i64 at = !square ? i64_max(dot(r->grid, here, way), 0) : wide ? iabs(here.x) : iabs(here.y);
        const i64 rise = r->dz * i64_min(at, len);
        p.z = (i16)(r->z + (len == 0 ? 0 : rise / len - (rise % len < 0)));
    }
    return cell_blocks(s, p, r->sight) || (r->zones && zone_blocks_cell(s, p, r->sight));
}

// The pairs of cells that a line runs between: along the side they share or, on squares, through the corner where they
// meet. `i` starts at 0.
static bool next_seam(const ray *r, i32 *i, spot *one, spot *other)
{
    const bool back = r->b.x < r->a.x || (r->b.x == r->a.x && r->b.y < r->a.y);
    const spot a = back ? r->b : r->a, b = back ? r->a : r->b, way = from_to(a, b); // to the right, or down
    if (is_hex(r->grid)) { // in three directions lines run along a side, across a cell, along the next side ...
        if (way.x != 0 && way.x != iabs(way.y))
            return false;
        const spot step = {way.x != 0, way.x != 0 ? isign(way.y) : 2};
        for (; *i < (way.x != 0 ? way.x : way.y / 2); ++*i) {
            const spot p = {a.x + *i * step.x, a.y + *i * step.y};
            if (p.y % 3 == 0 || (p.y + step.y) % 3 == 0)
                continue; // it leads into or out of the middle of a cell
            *one = (spot){p.x + 1, way.x != 0 ? p.y - step.y : p.y + 1};
            *other = way.x != 0 ? (spot){p.x, p.y + 2 * step.y} : (spot){p.x - 1, p.y + 1};
            ++*i;
            return true;
        }
        return false;
    }
    if (way.y == 0 || way.x == 0) {
        const bool level = way.y == 0;
        const i32 along = level ? a.x : a.y, end = level ? b.x : b.y, beside = level ? a.y : a.x;
        const i32 k = ((along + 1) & ~1) + 1 + 2 * (*i)++;
        *one = level ? (spot){k, beside - 1} : (spot){beside - 1, k};
        *other = level ? (spot){k, beside + 1} : (spot){beside + 1, k};
        return (beside & 1) == 0 && k < end;
    }
    for (;;) {
        const i32 x = ((a.x + 2) & ~1) + 2 * (*i)++;
        if (x >= b.x)
            return false;
        const i32 num = way.y * (x - a.x), y = a.y + num / way.x;
        if (num % way.x != 0 || (y & 1) != 0)
            continue;
        const i32 k = isign(way.y);
        *one = (spot){x - 1, y + k};
        *other = (spot){x + 1, y - k};
        return true;
    }
}

// Walks the cells between the two ends of a line, which don't count; false when an obstacle interrupts it. Between two
// blocked cells it doesn't slip through.
static bool trace(session *s, const ray *r, point end_a, point end_b)
{
    const bool square = !is_hex(r->grid);
    const outline *o = outline_of(r->grid);
    const spot a = r->a, way = from_to(a, r->b), here = middle_of(r->grid, end_a), there = middle_of(r->grid, end_b);
    const i32 left = imin(a.x, r->b.x), right = imax(a.x, r->b.x);
    const i32 top = imin(a.y, r->b.y), bottom = imax(a.y, r->b.y);
    const i32 first = square ? top >> 1 : floor_div(top + 1, 3), last = square ? bottom >> 1 : floor_div(bottom + 1, 3);
    for (i32 row = first; row <= last; row++) {
        const i32 y = square ? 2 * row + 1 : 3 * row, tall = square ? 1 : 2, odd = square ? 1 : row & 1;
        i32 from = left, to = right; // only what this row of the line can touch
        if (way.y != 0) {
            const i32 ya = iclamp(y - tall, top, bottom), yb = iclamp(y + tall, top, bottom);
            const i32 xa = a.x + floor_div(way.x * (ya - a.y), way.y), xb = a.x + floor_div(way.x * (yb - a.y), way.y);
            from = imax(left, imin(xa, xb));
            to = imin(right, imax(xa, xb) + 1);
        }
        for (i32 x = 2 * ((from - odd + 1) >> 1) + odd; x < to + 1; x += 2) {
            const spot middle = {x, y};
            if ((x == here.x && y == here.y) || (x == there.x && y == there.y))
                continue;
            if (crosses(o, a, r->b, middle) && blocks_ray(s, r, middle))
                return false;
        }
    }
    spot one, other;
    for (i32 i = 0; next_seam(r, &i, &one, &other);)
        if (blocks_ray(s, r, one) && blocks_ray(s, r, other))
            return false;
    return true;
}

static bool exact_line_clear(session *s, point a, point b, bool sight) // at just these heights
{
    const enum grid_kind g = grid_at(s, a);
    const ray r = {.grid = g, .map = a.map, .a = spot_of(g, a), .b = spot_of(g, b), .z = a.z, .dz = b.z - a.z,
                   .sight = sight, .zones = any_blocking_zone(s, sight)};
    return trace(s, &r, a, b);
}

bool line_clear(session *s, point a, point b, bool sight)
{
    if (a.map != b.map || a.map == MAP_ELSEWHERE)
        return false;
    if (a.map == 0)
        return true;
    if (grid_at(s, a) == GRID_FREE) {
        a.z += EYES;
        b.z += EYES;
    }
    return exact_line_clear(s, a, b, sight);
}

// Free maps: a body as somebody at `from` sees it: its middle and its two sides (-1, 0, 1), so far up from its feet.
static point seen_from(session *s, point from, ent *e, i32 side, i32 up)
{
    i32 dx, dy;
    direction_to(GRID_FREE, from, 0, e->pos, &dx, &dy);
    const i32 wide = GIRTH[space_of(s, e)] / 2;
    point p = side == 0 ? e->pos : ahead(GRID_FREE, e->pos, dy * side, -dx * side, wide);
    p.z = (i16)(e->pos.z + up);
    p.corner = 0;
    return p;
}

// Where a creature on a free map has its eyes.
static point eyes_of(session *s, const ent *e)
{
    point p = e->pos;
    p.z = (i16)(p.z + tall(GRID_FREE, space_of(s, E(s, e->h.id))) - 1);
    return p;
}

// The surface of something solid is within view, or reach, if one of the open cells in front of it is.
bool faces(session *s, point from, point p, bool sight)
{
    if (line_clear(s, from, p, sight))
        return true;
    if (from.map != p.map || !cell_blocks(s, p, sight))
        return false;
    point front[6];
    const u32 n = cells_at_sides(grid_at(s, p), p, front);
    for (u32 i = 0; i < n; i++)
        if (!cell_blocks(s, front[i], sight) && line_clear(s, from, front[i], sight))
            return true;
    return false;
}

// --- cover: 0 none, 1 half, 2 three-quarters, 3 total ----------------------------------------------------------------
// Whether a creature could shelter the target at all, wherever exactly it stands.
static bool may_shelter(session *s, ent *o, point from, ent_id from_ent, const ent *target)
{
    if (o->h.id == from_ent || o->h.id == target->h.id || o->dead || o->pos.map != from.map ||
        o->h.id == target->mount || o->h.id == target->rider || o->carrier != 0)
        return false;
    const i32 n = tall(grid_at(s, from), space_of(s, o));
    return iabs(o->pos.z - target->pos.z) < n || iabs(o->pos.z - from.z) < n;
}

static bool sheltered_by_somebody(session *s, point cell, point from, ent_id from_ent, const ent *target)
{
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (may_shelter(s, o, from, from_ent, target) &&
            spaces_meet(grid_at(s, cell), o->pos, space_of(s, o), cell, one_cell(grid_at(s, cell))))
            return true;
    return false;
}

static u8 shelter_of(session *s, const ent *target, ent *o) // what somebody in between is worth
{
    const monster_def *m = o->kind == ENT_OBJECT ? stat_block(s, o) : nullptr;
    return m != nullptr && m->size >= size_of(s, E(s, target->h.id)) + 1 ? 2 : 1;
}

static u8 creature_cover(session *s, point from, ent_id from_ent, ent *target, point to)
{
    const enum grid_kind g = grid_at(s, from);
    const ray r = {.grid = g, .a = spot_of(g, from), .b = spot_of(g, to)};
    // Another creature in between grants Half Cover.
    FOR_ROWS(&s->w, TB_ENT, ent, o) {
        if (!may_shelter(s, o, from, from_ent, target))
            continue;
        const i32 n = space_of(s, o);
        for (u32 i = 0; i < space_size(g, n); i++) {
            const point c = space_cell(g, o->pos, n, i);
            if ((c.x == from.x && c.y == from.y) || (c.x == to.x && c.y == to.y))
                continue;
            if (crosses(outline_of(g), r.a, r.b, spot_of(g, c)))
                return shelter_of(s, target, o);
        }
    }
    spot one, other; // so do two of them side by side, if the line runs along the side between their hexagons
    for (i32 i = 0; is_hex(g) && next_seam(&r, &i, &one, &other);)
        if (sheltered_by_somebody(s, cell_of(g, one, from.map), from, from_ent, target) &&
            sheltered_by_somebody(s, cell_of(g, other, from.map), from, from_ent, target))
            return 1;
    return 0;
}

// On a free map the attacker looks at both sides and the middle of its target, high and low: what is hidden of it makes
// the difference. Behind something low, such as a parapet, one is sheltered as if standing in it, unless the attacker
// has come just as close.
static u8 cover_in_the_open(session *s, point from, ent_id from_ent, ent *target)
{
    ent *shooter = E(s, from_ent);
    point eyes = from;
    eyes.z = (i16)(from.z + (shooter != nullptr ? tall(GRID_FREE, space_of(s, shooter)) - 1 : EYES));
    const i32 high = tall(GRID_FREE, space_of(s, target)) - 1;
    u32 hidden = 0;
    for (i32 side = -1; side <= 1; side++)
        for (i32 k = 0; k < 2; k++)
            hidden += !exact_line_clear(s, eyes, seen_from(s, from, target, side, k == 0 ? high : 1), false);
    if (hidden == 6)
        return 3;
    u8 best = hidden == 0 ? 0 : hidden <= 3 ? 1 : 2;
    const i32 n = cells_apart(GRID_FREE, from, target->pos), wide = GIRTH[space_of(s, target)] / 2;
    for (i32 i = 1; i <= n; i++) {
        const point p = on_the_way(GRID_FREE, target->pos, from, i, n);
        if (point_distance(s, p, from) <= CLOSE || point_distance(s, p, target->pos) > wide + CLOSE)
            break;
        const terrain_def *t = terrain_at(s, p);
        if (t != nullptr && t->cover < 3)
            best = (u8)imax(best, t->cover);
    }
    const spot a = spot_of(GRID_FREE, from), b = spot_of(GRID_FREE, target->pos), way = from_to(a, b);
    const i64 len2 = dot(GRID_FREE, way, way);
    FOR_ROWS(&s->w, TB_ENT, ent, o) {
        if (best >= 2 || !may_shelter(s, o, from, from_ent, target))
            continue;
        const spot v = from_to(a, spot_of(GRID_FREE, o->pos)); // in half feet, just like the girth is its half
        const i64 along = dot(GRID_FREE, v, way), aside = cross(v, way), r = GIRTH[space_of(s, o)];
        if (along > 0 && along < len2 && aside * aside <= r * r * len2)
            best = (u8)imax(best, shelter_of(s, target, o));
    }
    return best;
}

static u8 cover_on_cells(session *s, point from, ent_id from_ent, ent *target)
{
    const enum grid_kind g = grid_at(s, from);
    const outline *o = outline_of(g);
    ent *shooter = E(s, from_ent);
    const i32 n = space_of(s, target), fn = shooter != nullptr ? space_of(s, shooter) : 1;
    ray r = {.grid = g, .map = from.map, .z = from.z, .dz = target->pos.z - from.z,
             .zones = any_blocking_zone(s, false)};
    u8 best = 3;
    // The attacker uses its most favorable cell and corner; the target its most exposed cell.
    for (u32 i = 0; i < space_size(g, fn) && best > 0; i++) {
        const point f = space_cell(g, from, fn, i);
        for (u32 j = 0; j < space_size(g, n) && best > 0; j++) {
            const point t = space_cell(g, target->pos, n, j);
            if (f.x == t.x && f.y == t.y) {
                best = 0;
                break;
            }
            const spot a = spot_of(g, f), b = spot_of(g, t);
            u32 fewest = o->corners;
            for (u32 c = 0; c < o->corners && fewest > 0; c++) {
                u32 blocked = 0;
                r.a = (spot){a.x + o->corner[c][0], a.y + o->corner[c][1]};
                for (u32 k = 0; k < o->corners && blocked < fewest; k++) {
                    r.b = (spot){b.x + o->corner[k][0], b.y + o->corner[k][1]};
                    blocked += !trace(s, &r, f, t);
                }
                fewest = umin(fewest, blocked);
            }
            u8 cover = fewest == 0 ? 0 : fewest <= o->corners / 2 ? 1 : fewest < o->corners ? 2 : 3;
            if (cover == 3 && line_clear(s, f, t, false))
                cover = 2;
            if (cover < 2)
                cover = (u8)imax(cover, creature_cover(s, f, from_ent, target, t));
            best = (u8)imin(best, cover);
        }
    }
    return best;
}

u8 cover_between(session *s, point from, ent_id from_ent, ent *target)
{
    if (from.map != target->pos.map || from.map == MAP_ELSEWHERE)
        return 3;
    if (from.map == 0)
        return 0;
    u8 best = grid_at(s, from) == GRID_FREE ? cover_in_the_open(s, from, from_ent, target)
                                            : cover_on_cells(s, from, from_ent, target);
    const terrain_def *own = terrain_at(s, target->pos);
    if (own != nullptr && own->cover > best && own->cover < 3 && point_distance(s, from, target->pos) > CLOSE)
        best = own->cover;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if (d->cover > best && zone_covers(s, z, target)) {
            const area_inst a = zone_area(s, z);
            if (!area_has_cell(s, &a, from))
                best = d->cover;
        }
    }
    if (best < 3 && (target->section_of != 0 || option(s, "cover") == 0))
        return 0; // the rest of the wall doesn't shelter a piece of it
    return best == 3 ? 3 : (u8)iclamp(stat_value(s, target, ST_COVER, 0, best, nullptr, nullptr), best, 2);
}

// --- areas of effect -------------------------------------------------------------------------------------------------
// Cells belong to an area if their middles do. A cone is as wide as it is long at every point; on hexagons that is all
// within a sixth of a circle, counted in steps, and on free maps it ends in an arc.
bool area_has_cell(session *s, const area_inst *a, point p)
{
    if (a->pool != 0) {
        const cell *c = map_cell(&s->w, p.map, p.x, p.y);
        return c != nullptr && c->pool == a->pool && a->origin.map == p.map && p.z <= c->height;
    }
    if (a->shape == AREA_MAP)
        return a->origin.map == p.map;
    if (a->origin.map == 0 || a->origin.map != p.map)
        return false;
    for (u32 i = 0; a->gaps != nullptr && i < a->gaps->n_gaps; i++)
        if (gap_has_cell(s, a->gaps, a->gaps->gaps[i], p))
            return false;
    const point o = a->origin;
    const enum grid_kind g = grid_at(s, o);
    // From the point of origin to the middle of the cell, and the way the area points; lengths are in half cells.
    const spot v = from_to(spot_of(g, o), middle_of(g, p)), d = bearing(g, a->dir_x, a->dir_y);
    const i32 ft = cell_ft(g), r = 2 * a->size / ft, vz = 2 * (p.z - o.z), up = (p.z - o.z) * ft; // feet
    const i64 unit = unit2(g), v2 = dot(g, v, v), d2 = dot(g, d, d), along = dot(g, v, d), aside = cross(v, d);
    switch (a->shape) {
    case AREA_NONE: return p.x == o.x && p.y == o.y;
    case AREA_MAP: return true;
    case AREA_SPHERE: return v2 + unit * vz * vz <= unit * r * r;
    case AREA_CYLINDER: return v2 <= unit * r * r && up >= -5 && up < imax(a->width, 5);
    case AREA_CUBE: {
        const i32 n = imax(a->size / ft, 1);
        if (p.z < o.z - (n - 1) / 2 || p.z > o.z + n)
            return false;
        if (d2 == 0)
            return block_has(g, o, n, p);
        // The origin lies on a face: the cube extends away from it, centered sideways.
        if (g != GRID_SQUARE)
            return along > 0 && along * along <= unit * 4 * n * n * d2 && aside * aside <= n * n * d2;
        const i32 x0 = a->dir_x > 0 ? o.x + 1 : a->dir_x < 0 ? o.x - n : o.x - n / 2;
        const i32 y0 = a->dir_y > 0 ? o.y + 1 : a->dir_y < 0 ? o.y - n : o.y - n / 2;
        return p.x >= x0 && p.x < x0 + n && p.y >= y0 && p.y < y0 + n;
    }
    case AREA_CONE: {
        const i64 side = aside < 0 ? -aside : aside;
        if (along <= 0 || iabs(vz) * 2 > (i32)isqrt((u32)(v2 / unit)) + 10 / ft)
            return false;
        if (g == GRID_FREE)
            return v2 <= (i64)r * r && 2 * side <= along;
        if (g != GRID_SQUARE)
            return sixths(v) <= 3 * r && 3 * side <= along;
        // Width equals distance: |perpendicular| <= along / 2, with a quarter-cell of tolerance.
        return along * along <= (i64)r * r * d2 && 2 * side <= along + (i64)isqrt((u32)d2) / 2;
    }
    case AREA_LINE: {
        const i64 w = imax(a->width, ft) / ft; // half the width
        return along > 0 && along * along <= unit * r * r * d2 && aside * aside <= w * w * d2 && up >= -5 && up <= 5;
    }
    case AREA_WALL: { // from the origin along the direction
        const i64 w = imax(a->thick, ft) / ft, len2 = i64_max(d2, 1); // half the thickness
        return along >= 0 && along * along < unit * r * r * len2 && aside * aside <= w * w * len2 && up >= 0 &&
               up < imax(a->width, 5);
    }
    case AREA_RING: { // the outermost cells of a circle
        const i64 inner = imax(r - 2 * ceil_div(imax(a->thick, ft), ft), 0);
        return v2 <= unit * r * r && v2 > unit * inner * inner && up >= 0 && up < imax(a->width, 5);
    }
    case AREA_EMANATION: {
        ent *h = E(s, a->host);
        return steps_apart(g, o, h != nullptr ? space_of(s, h) : one_cell(g), p, one_cell(g)) * ft <= a->size;
    }
    }
    return false;
}

// Total Cover from the point of origin excludes a location.
bool area_gets_to(session *s, const area_inst *a, point p)
{
    return a->shape == AREA_WALL || a->shape == AREA_RING || a->shape == AREA_MAP || a->pool != 0 ||
           line_clear(s, a->origin, p, false);
}

// With both feet on the ground, and that in a surface.
static bool stands_in(session *s, const area_inst *a, ent *e)
{
    const enum grid_kind g = grid_at(s, e->pos);
    const i32 n = space_of(s, e);
    if (e->flying || in_the_air(s, e->pos))
        return false;
    for (u32 i = 0; i < footing(g, n); i++) {
        point p = space_cell(g, e->pos, n, i);
        p.z = (i16)imin(p.z, height_at(s, p));
        if (area_has_cell(s, a, p))
            return true;
    }
    return false;
}

bool area_has_entity(session *s, const area_inst *a, ent *e)
{
    if (e->pos.map != a->origin.map || e->pos.map == MAP_ELSEWHERE)
        return false;
    if (a->pool != 0)
        return stands_in(s, a, e);
    if (a->shape == AREA_MAP)
        return true;
    if (e->pos.map == 0) // areas without a grid: only what is attached to a creature is certain
        return a->shape == AREA_EMANATION && a->host != e->h.id && a->host != 0;
    const enum grid_kind g = grid_at(s, e->pos);
    const i32 n = space_of(s, e);
    if (g == GRID_FREE) { // there are many of them: only that part of the body counts that is level with the origin
        u32 tried = 0;
        for (u32 i = 0; i < space_size(g, n) && tried < 9; i++) {
            point p = space_cell(g, e->pos, n, i);
            p.z = (i16)iclamp(a->origin.z, p.z, p.z + tall(g, n) - 1);
            if (area_has_cell(s, a, p) && (tried++, area_gets_to(s, a, p)))
                return true;
        }
        return false;
    }
    for (i32 z = 0; z < n; z++)
        for (u32 i = 0; i < space_size(g, n); i++) {
            point p = space_cell(g, e->pos, n, i);
            p.z = (i16)(p.z + z);
            if (area_has_cell(s, a, p) && area_gets_to(s, a, p))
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

// --- light -----------------------------------------------------------------------------------------------------------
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
                    shine(point_distance(s, z->pos, p), d->light_bright, d->light_dim, &lit);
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
        if (bright + dim > 0 && point_distance(s, e->pos, p) <= bright + dim && line_clear(s, e->pos, p, false))
            shine(point_distance(s, e->pos, p), bright, dim, &level);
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
            if (area_has_entity(s, &a, e) || point_distance(s, z->pos, p) <= d->light_bright + d->light_dim)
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

// --- sight -----------------------------------------------------------------------------------------------------------
bool in_sight_line(session *s, ent *a, ent *b)
{
    if (!same_map(a, b))
        return false;
    const enum grid_kind g = grid_at(s, a->pos);
    const i32 an = space_of(s, a), bn = space_of(s, b);
    if (g == GRID_FREE) {
        const point eyes = eyes_of(s, a);
        const i32 high = tall(g, bn) - 1;
        return exact_line_clear(s, eyes, seen_from(s, eyes, b, 0, high), true) ||
               exact_line_clear(s, eyes, seen_from(s, eyes, b, -1, high), true) ||
               exact_line_clear(s, eyes, seen_from(s, eyes, b, 1, high), true) ||
               exact_line_clear(s, eyes, seen_from(s, eyes, b, 0, 1), true);
    }
    for (u32 i = 0; i < space_size(g, an); i++) {
        point p = space_cell(g, a->pos, an, i);
        p.z = (i16)(p.z + an - 1);
        for (u32 k = 0; k < space_size(g, bn); k++) {
            point q = space_cell(g, b->pos, bn, k);
            q.z = (i16)(q.z + bn - 1);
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

static bool truly_invisible(session *s, ent *e) // not just because it hides
{
    const def_id unseen = db_find(s->db, K_EFFECT, "invisible");
    effect *f;
    def_id def;
    for (eff_iter it = eff_begin(s, e); eff_next(&it, &f, &def) != nullptr;)
        if (def == unseen && f->def != s->db->wk.hidden)
            return true;
    return false;
}

i32 watches(session *s, ent *viewer, ent *t)
{
    if (!same_map(viewer, t) || viewer->dead || has_flag(s, viewer, FL_UNAWARE) || has_flag(s, viewer, FL_CANT_ACT) ||
        on_other_plane(s, viewer, t))
        return 0;
    const i32 d = distance_ft(s, viewer, t), cone = option(s, "sight_cones");
    if (d <= sense_range(s, viewer, ST_BLINDSIGHT) || d <= sense_range(s, viewer, ST_TRUESIGHT))
        return in_sight_line(s, viewer, t) ? 2 : 0;
    if (cone > 0 && cone < 360 && d > 0) {
        const i32 off = iabs(angle_between(grid_at(s, t->pos), viewer->pos, t->pos) - viewer->facing);
        if (imin(off, FULL_TURN - off) > FULL_TURN / 720 * cone)
            return 0; // behind its back
    }
    if (has_flag(s, viewer, FL_CANT_SEE) || !in_sight_line(s, viewer, t) ||
        (truly_invisible(s, t) && !has_flag(s, viewer, FL_SEES_INVISIBLE)))
        return 0;
    const u8 fog = obscurement_at(s, t->pos), light = light_at(s, t->pos);
    const bool in_the_dark = d <= sense_range(s, viewer, ST_DARKVISION);
    if (fog == 2 || obscurement_at(s, viewer->pos) == 2 || light == 0 || (light == 1 && !in_the_dark))
        return 0;
    return fog == 1 || light == 1 || (light == 2 && !in_the_dark) ? 1 : 2;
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

// --- occupancy -------------------------------------------------------------------------------------------------------
static bool overlaps(session *s, ent *o, point p, i32 n)
{
    return steps_apart(grid_at(s, p), o->pos, space_of(s, o), p, n) == 0;
}

ent_id entity_at(session *s, point p, ent_id except)
{
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->h.id != except && !o->dead && o->pos.map == p.map && o->carrier == 0 &&
            overlaps(s, o, p, one_cell(grid_at(s, p))))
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
    const enum grid_kind g = grid_at(s, p);
    const i32 n = space_of(s, e), arm = g == GRID_FREE ? 2 : 1, wide = g == GRID_FREE ? GIRTH[n] / 2 + arm : n + 1;
    for (i32 y = -wide; y <= wide; y++) // all around its space
        for (i32 x = -wide; x <= wide; x++) {
            const point q = {.x = (i16)(p.x + x), .y = (i16)(p.y + y), .z = p.z, .map = p.map};
            const i32 gap = steps_between(g, p, n, q, one_cell(g));
            if (gap == 0 || gap > arm)
                continue;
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
    return t != nullptr && t->liquid && !e->flying && e->pos.z <= height_at(s, e->pos) &&
        !has_flag(s, e, FL_WATER_WALK);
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
    if (from.x == to.x || from.y == to.y || grid_at(s, from) != GRID_SQUARE) // hexagons share sides with all neighbors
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

// How much higher than where a creature stands the ground may be in the i-th cell of its space. On free maps, where it
// goes up and down everywhere, a body may well lean over a ledge that can be stepped onto.
i32 rim_room(enum grid_kind g, u32 i) { return g == GRID_FREE && i > 0 ? LEDGE : 0; }

bool can_stand(session *s, ent *e, point p, bool ignore_creatures)
{
    if (p.map == 0 || p.map == MAP_ELSEWHERE)
        return true;
    const enum grid_kind g = grid_at(s, p);
    const i32 n = space_of(s, e);
    const bool ghost = has_flag(s, e, FL_INCORPOREAL), glides = has_tagged_effect(s, e, "earth_glide");
    for (u32 i = 0; i < space_size(g, n); i++) {
        const point q = space_cell(g, p, n, i);
        const cell *c = map_cell(&s->w, q.map, q.x, q.y);
        if (c == nullptr)
            return false;
        const terrain_def *t = DB_GET(s->db, terrain, s->db->enum_def[K_TERRAIN][c->terrain]);
        if ((t->blocks_move && !ghost && !(t->earth && glides)) || c->height > p.z + rim_room(g, i))
            return false;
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
        if (!overlaps(s, o, p, n) || on_other_plane(s, e, o))
            continue;
        if (tiny && size_of(s, o) == SZ_TINY)
            continue; // four Tiny creatures share a cell
        if (has_flag(s, o, FL_SHARED_SPACE) || has_flag(s, e, FL_SHARED_SPACE))
            continue;
        return false;
    }
    return true;
}

point nearest_free(session *s, ent *e, point p)
{
    const enum grid_kind g = grid_at(s, p);
    for (i32 r = 0; r <= 60 / cell_ft(g); r++) {
        point best = p;
        i32 least = INT32_MAX;
        for (i32 dy = -r; dy <= r; dy++)
            for (i32 dx = -r; dx <= r; dx += g == GRID_FREE && iabs(dy) < r ? 2 * r : 1) { // around the edge
                point q = {.x = (i16)(p.x + dx), .y = (i16)(p.y + dy), .z = p.z, .map = p.map};
                const i32 away = g == GRID_FREE ? dx * dx + dy * dy : 0; // elsewhere all of them are as close
                if (cells_apart(g, p, q) != r || away >= least)
                    continue;
                q.z = (i16)imax(q.z, height_at(s, q));
                if (!can_stand(s, e, q, false))
                    continue;
                if (g != GRID_FREE)
                    return q;
                best = q;
                least = away;
            }
        if (least != INT32_MAX)
            return best;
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
