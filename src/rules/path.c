// Where a creature can go and what it costs. Whoever walks keeps to the ground; whoever flies, climbs or swims under
// water chooses its height as well.
#include "engine/session.h"

constexpr i32 STEP = 5;

// --- costs -----------------------------------------------------------------------------------------------------------
// What a creature brings to every step it takes and whatever could be in its way, looked up once.
typedef struct obstacle {
    point pos;
    i32 n;        // cells across
    bool solid;   // can't be passed
    bool slows;
    bool perilous; // can be entered, but nobody would unless told to
} obstacle;
typedef struct zone_edge {
    area_inst area;
    i32 difficult;
    bool blocks, confines, inside;
} zone_edge;
typedef struct walker {
    enum grid_kind grid;
    i32 n;        // cells across
    u32 cells;    // that it takes up
    bool ghost, water_walk, fast_climb, sure_footed, crawls, ice_walk, earth_glide;
    bool swims, climbs;
    bool careful; // looks for a way on its own
    i32 drag;     // extra feet per step for a creature held in a grapple
    obstacle *obst;
    zone_edge *edges;
    u32 n_obst, n_edges;
    void *mem;
    usize bytes;
} walker;

static bool may_pass(session *s, ent *e, ent *o)
{
    return is_ally(s, e, o) || has_flag(s, o, FL_CANT_ACT) || size_of(s, o) == SZ_TINY ||
           iabs(size_of(s, o) - size_of(s, e)) >= 2 || has_flag(s, e, FL_INCORPOREAL) ||
           (size_of(s, o) > size_of(s, e) && has_tagged_effect(s, e, "slips_past_larger")) ||
           has_flag(s, e, FL_SHARED_SPACE) || has_flag(s, o, FL_SHARED_SPACE) || has_flag(s, o, FL_ENTERABLE) ||
           size_of(s, o) <= stat_value(s, e, ST_OVERRUNS, 0, SZ_TINY, nullptr, nullptr);
}

static i32 grapple_drag(session *s, ent *e)
{
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->def == s->db->wk.grappled && f->source == e->h.id && f->owner != e->h.id) {
            ent *held = E(s, f->owner);
            if (held != nullptr && size_of(s, held) != SZ_TINY && size_of(s, e) - size_of(s, held) < 2 &&
                !(size_of(s, held) <= size_of(s, e) && has_tagged_effect(s, e, "fast_wrestler")))
                return STEP;
        }
    return 0;
}

static status walker_open(session *s, ent *e, walker *w)
{
    *w = (walker){
        .grid = grid_of(&s->w, e->pos.map),
        .n = space_of(s, e),
        .ghost = has_flag(s, e, FL_INCORPOREAL),
        .water_walk = has_flag(s, e, FL_WATER_WALK),
        .fast_climb = has_flag(s, e, FL_FAST_CLIMB),
        .sure_footed = has_flag(s, e, FL_IGNORE_DIFFICULT) || has_flag(s, e, FL_FREE_MOVE),
        .crawls = has_flag(s, e, FL_CRAWL),
        .ice_walk = has_tagged_effect(s, e, "ice_walk"),
        .earth_glide = has_tagged_effect(s, e, "earth_glide"),
        .swims = speed_of(s, e, MM_SWIM) > 0,
        .climbs = speed_of(s, e, MM_CLIMB) > 0,
        .drag = grapple_drag(s, e),
    };
    w->cells = space_size(w->grid, w->n);
    const table_state *t = s->w.hdr->t;
    w->bytes = t[TB_ZONE].live * sizeof(zone_edge) + t[TB_ENT].live * sizeof(obstacle) + 1;
    w->mem = mem_realloc(&s->alloc, nullptr, 0, w->bytes);
    if (w->mem == nullptr)
        return DND_E_NOMEM;
    w->edges = w->mem;
    w->obst = (obstacle *)(void *)(w->edges + t[TB_ZONE].live);
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        // Proof against planar travel: there is no way in or out through the Ethereal Plane either.
        const bool proof = d->bars_teleport && has_flag(s, e, FL_ETHEREAL);
        if (proof || ((d->difficult > 1 || d->blocks_move || d->confines) && zone_affects(s, z, e))) {
            const area_inst a = zone_barrier(s, z);
            w->edges[w->n_edges++] = (zone_edge){.area = a, .difficult = proof ? 1 : d->difficult,
                                                 .blocks = proof || d->blocks_move, .confines = d->confines,
                                                 .inside = area_has_entity(s, &a, e)};
        }
    }
    FOR_ROWS(&s->w, TB_ENT, ent, o) {
        if (o->h.id == e->h.id || o->dead || o->pos.map != e->pos.map || o->h.id == e->mount ||
            o->h.id == e->rider || o->carrier != 0 || on_other_plane(s, e, o))
            continue;
        const bool pass = may_pass(s, e, o), slows = size_of(s, o) != SZ_TINY && !is_ally(s, e, o);
        if (!pass || slows)
            w->obst[w->n_obst++] = (obstacle){.pos = o->pos, .n = space_of(s, o), .solid = !pass, .slows = slows,
                                              .perilous = has_flag(s, o, FL_ENTERABLE) && !is_ally(s, e, o)};
    }
    return DND_OK;
}
static void walker_close(session *s, walker *w) { mem_free(&s->alloc, w->mem, w->bytes); }

static bool footprint_clear(session *s, const walker *w, point to, bool *difficult)
{
    for (u32 k = 0; k < w->cells; k++) {
        const point q = space_cell(w->grid, to, w->n, k);
        const terrain_def *t = terrain_at(s, q);
        if (t == nullptr || (t->blocks_move && !w->ghost && !(t->earth && w->earth_glide)) || q.z < height_at(s, q))
            return false;
        for (u32 i = 0; i < w->n_edges; i++) {
            const zone_edge *z = &w->edges[i];
            if ((z->blocks || z->confines) && area_has_cell(s, &z->area, q) != z->inside &&
                (z->inside ? z->confines : z->blocks))
                return false;
        }
    }
    for (u32 i = 0; i < w->n_obst; i++) {
        const obstacle *o = &w->obst[i];
        if (!spaces_meet(w->grid, o->pos, o->n, to, w->n) || o->pos.z >= to.z + w->n || to.z >= o->pos.z + o->n)
            continue;
        if (o->solid || (o->perilous && w->careful))
            return false;
        *difficult |= o->slows;
    }
    return true;
}

// `mode` is how the creature wants to move; the step may have to be paid with another speed.
static step_info step_cost(session *s, const walker *w, point from, point to, enum move_mode mode)
{
    // Climbing is every step that ends hanging on the wall, and every way down from there.
    const bool flying = mode == MM_FLY;
    const bool aloft = mode == MM_CLIMB &&
                       (to.z > height_at(s, to) || (to.z != from.z && from.z > height_at(s, from)));
    step_info r = {.cost = STEP, .mode = MM_WALK};
    const i32 dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    if (from.map != to.map || imax(cells_apart(w->grid, from, to), iabs(dz)) != 1)
        return r;
    bool difficult = false;
    if (!footprint_clear(s, w, to, &difficult))
        return r;
    // Diagonal movement can't cut the corner of something that fills its space. Hexagons know no diagonals.
    if (dx != 0 && dy != 0 && !w->ghost && w->grid == GRID_SQUARE) {
        const point a = {.x = (i16)(from.x + dx), .y = from.y, .z = from.z, .map = from.map};
        const point b = {.x = from.x, .y = (i16)(from.y + dy), .z = from.z, .map = from.map};
        const terrain_def *ta = terrain_at(s, a), *tb = terrain_at(s, b);
        if (ta == nullptr || tb == nullptr || ta->blocks_move || tb->blocks_move)
            return r;
        for (u32 i = 0; i < w->n_edges; i++) { // nor slip through a wall of magic where two of its cells meet
            const zone_edge *z = &w->edges[i];
            if ((z->inside ? z->confines : z->blocks) && area_has_cell(s, &z->area, a) != z->inside &&
                area_has_cell(s, &z->area, b) != z->inside)
                return r;
        }
    }
    const terrain_def *t = terrain_at(s, to);
    const bool below = map_info(&s->w, to.map)->underwater, grounded = !flying && (!below || to.z <= height_at(s, to));
    if (flying) {
        r.mode = MM_FLY;
    } else if (below || t->deep) {
        r.mode = w->swims ? MM_SWIM : MM_WALK;
        if (r.mode == MM_WALK && (below || !w->water_walk))
            r.cost += STEP;
    } else if (t->climb || dz > 0 || aloft) {
        r.mode = w->climbs ? MM_CLIMB : MM_WALK;
        if (r.mode == MM_WALK && !w->fast_climb)
            r.cost += STEP;
    } else if (t->liquid && !w->water_walk && !w->swims) {
        difficult = true; // shin- to waist-deep
    }
    if (grounded && (t->difficult || t->ice) && !(t->ice && w->ice_walk) && !(t->earth && w->earth_glide))
        difficult = true;
    if (t->blocks_move) // walking through walls
        difficult = true;
    if (!w->sure_footed) {
        i32 factor = difficult ? 2 : 1;
        for (u32 i = 0; i < w->n_edges; i++)
            if (w->edges[i].difficult > factor && area_has_cell(s, &w->edges[i].area, to))
                factor = w->edges[i].difficult;
        r.cost += STEP * (factor - 1);
    }
    if (w->crawls && !flying)
        r.cost += STEP;
    r.cost += w->drag;
    r.ok = true;
    return r;
}

status step_price(session *s, ent *e, point from, point to, enum move_mode mode, step_info *out)
{
    walker w;
    TRY(walker_open(s, e, &w));
    *out = step_cost(s, &w, from, to, mode);
    walker_close(s, &w);
    return DND_OK;
}

// Under water everybody swims, in the air everybody flies. Left to itself, a creature takes off if the goal is in the
// air.
enum move_mode way_to(session *s, ent *e, point to, enum move_mode wish)
{
    if (map_info(&s->w, e->pos.map)->underwater)
        return wish == MM_BURROW ? MM_BURROW : MM_SWIM;
    if (e->flying && wish != MM_WALK)
        return MM_FLY;
    if (wish != MM_ANY)
        return wish;
    return to.z > height_at(s, to) && speed_of(s, e, MM_FLY) > 0 ? MM_FLY : MM_WALK;
}

// --- searching: A* over cells, with the cost function of real movement -----------------------------------------------
// Costs are kept in fractions of a foot so that of two equally long ways the straighter one wins.
constexpr i32 PATH_SCALE = 1'024;
constexpr i32 HEADROOM = 4;   // how much higher than everything else a flight may lead: over the heads of giants
constexpr i32 MAX_LAYERS = 320;
constexpr i32 DETOUR = 32;    // cells by which a flight or a climb may stray from the direct way

typedef struct goal {
    point at;
    i32 within; // cells
} goal;

typedef struct survey {
    session *s;
    ent *e;
    walker w;
    enum move_mode mode;
    bool layered;           // it chooses its height
    i32 x0, y0, wide, deep; // the part of the map that is searched ...
    i32 low, layers;        // ... and the heights, for those who choose
    u32 cells, nodes, start;
    i32 *cost;              // the cheapest way found so far
    i32 *rank;              // the same plus what is still to come at least
    u32 *heap, *slot, n;    // nodes by rank, and where in the heap each of them is, counted from 1
    u8 *from;               // the step that led there
    void *mem;
    usize bytes;
} survey;

static u32 node_at(const survey *v, point p)
{
    const u32 cell = (u32)((p.y - v->y0) * v->wide + (p.x - v->x0));
    return v->layered ? (u32)(p.z - v->low) * v->cells + cell : cell;
}

static point place_of(const survey *v, u32 node)
{
    const i32 cell = (i32)(node % v->cells);
    point p = {.x = (i16)(v->x0 + cell % v->wide), .y = (i16)(v->y0 + cell / v->wide), .map = v->e->pos.map};
    p.z = (i16)(v->layered ? v->low + (i32)(node / v->cells) : node == v->start ? v->e->pos.z : height_at(v->s, p));
    return p;
}

static void put(survey *v, u32 at, u32 node)
{
    v->heap[at] = node;
    v->slot[node] = at + 1;
}

static void enqueue(survey *v, u32 node) // a new one, or one that has moved up in rank
{
    u32 i = v->slot[node] != 0 ? v->slot[node] - 1 : v->n++;
    for (; i > 0 && v->rank[v->heap[(i - 1) / 2]] > v->rank[node]; i = (i - 1) / 2)
        put(v, i, v->heap[(i - 1) / 2]);
    put(v, i, node);
}

static u32 dequeue(survey *v)
{
    const u32 top = v->heap[0], last = v->heap[--v->n];
    v->slot[top] = 0;
    u32 i = 0;
    for (u32 c; (c = 2 * i + 1) < v->n; i = c) {
        if (c + 1 < v->n && v->rank[v->heap[c + 1]] < v->rank[v->heap[c]])
            c++;
        if (v->rank[v->heap[c]] >= v->rank[last])
            break;
        put(v, i, v->heap[c]);
    }
    if (v->n > 0)
        put(v, i, last);
    return top;
}

static void survey_close(survey *v)
{
    walker_close(v->s, &v->w);
    mem_free(&v->s->alloc, v->mem, v->bytes);
}

// `dest` may be missing, `feet` negative (no limit).
static status survey_open(session *s, ent *e, const point *dest, enum move_mode mode, i32 feet, survey *v)
{
    const map_rec *m = map_info(&s->w, e->pos.map);
    *v = (survey){.s = s, .e = e, .mode = mode, .low = e->pos.z, .layers = 1,
                  .layered = mode == MM_FLY || mode == MM_CLIMB || (m->underwater && mode != MM_BURROW)};
    const i32 away = dest != nullptr ? imax(iabs(dest->x - e->pos.x), iabs(dest->y - e->pos.y)) : 0;
    const i32 r = feet >= 0 ? feet / STEP : v->layered ? away + DETOUR : imax(m->w, m->h);
    v->x0 = imax(e->pos.x - r, 0);
    v->y0 = imax(e->pos.y - r, 0);
    v->wide = imin(e->pos.x + r, m->w - 1) - v->x0 + 1;
    v->deep = imin(e->pos.y + r, m->h - 1) - v->y0 + 1;
    v->cells = (u32)v->wide * (u32)v->deep;
    if (v->layered) {
        i32 top = e->pos.z;
        if (dest != nullptr) {
            v->low = imin(v->low, dest->z);
            top = imax(top, dest->z);
        }
        for (u32 i = 0; i < v->cells; i++) {
            const point p = {.x = (i16)(v->x0 + (i32)i % v->wide), .y = (i16)(v->y0 + (i32)i / v->wide),
                             .map = e->pos.map};
            const i32 h = height_at(s, p);
            top = imax(top, h);
            if (mode == MM_CLIMB)
                v->low = imin(v->low, h);
        }
        if (mode != MM_CLIMB)
            top += HEADROOM;
        if (feet >= 0) {
            v->low = imax(v->low, e->pos.z - r);
            top = imin(top, e->pos.z + r);
        }
        v->layers = imin(top - v->low + 1, MAX_LAYERS);
    }
    v->nodes = v->cells * (u32)v->layers;
    v->bytes = (usize)v->nodes * (2 * sizeof(i32) + 2 * sizeof(u32) + 1);
    v->mem = mem_realloc(&s->alloc, nullptr, 0, v->bytes);
    if (v->mem == nullptr)
        return DND_E_NOMEM;
    const status opened = walker_open(s, e, &v->w);
    if (opened != DND_OK) {
        mem_free(&s->alloc, v->mem, v->bytes);
        return opened;
    }
    v->w.careful = true;
    v->cost = v->mem;
    v->rank = v->cost + v->nodes;
    v->heap = (u32 *)(void *)(v->rank + v->nodes);
    v->slot = v->heap + v->nodes;
    v->from = (u8 *)(v->slot + v->nodes);
    for (u32 i = 0; i < v->nodes; i++) {
        v->cost[i] = INT32_MAX;
        v->slot[i] = 0;
    }
    return DND_OK;
}

// Steps to the goal if nothing were in the way; 0 = there.
static i32 steps_left(const survey *v, point p, const goal *g)
{
    if (g == nullptr)
        return 0;
    const i32 n = g->within > 0 ? v->w.n : 1;
    i32 gap = steps_between(v->w.grid, p, n, g->at, 1);
    if (v->layered)
        gap = imax(gap, gap_between(p.z, n, g->at.z, 1));
    return imax(gap - g->within, 0);
}

// What makes a step less straight than another one that is just as long: on squares every diagonal, on hexagons, where
// there are many ways of the same length, being more than half a cell off the direct line.
static i32 detour(const survey *v, point p, point q, const goal *g)
{
    const i32 aslant = (q.x != p.x) + (q.y != p.y), up = v->layered && q.z != p.z;
    if (v->w.grid == GRID_SQUARE)
        return aslant + up - 1;
    if (g == nullptr)
        return (aslant != 0) + up - 1;
    const spot from = spot_of(v->w.grid, v->e->pos);
    const spot way = from_to(from, spot_of(v->w.grid, g->at)), here = from_to(from, spot_of(v->w.grid, q));
    const i64 aside = cross(here, way);
    return (aslant != 0) + up - 1 + (aside * aside > dot(v->w.grid, way, way));
}

// Whether a creature that moves this way would take the step at all.
static bool conceivable(const survey *v, point p, point q)
{
    const i32 ground = height_at(v->s, q);
    if (!v->layered)
        return q.z >= p.z - 1; // nobody walks off a ledge
    if (q.z < ground)
        return false;
    if (v->mode != MM_CLIMB)
        return true;
    // Along the ground as on foot; straight up, straight down and sideways where there is something to hold on to.
    const bool on_foot = q.z == ground && p.z == height_at(v->s, p);
    return on_foot || ((q.z == p.z || (q.x == p.x && q.y == p.y)) && (q.z == ground || has_hold(v->s, v->e, q)));
}

// Searches until the goal is reached, or all there is within `feet`. Returns the goal's node, or `nodes`.
static u32 explore(survey *v, const goal *g, i32 feet)
{
    session *s = v->s;
    const enum move_mode gait = v->mode == MM_FLY || v->mode == MM_CLIMB ? v->mode : MM_WALK;
    v->start = node_at(v, v->e->pos);
    v->cost[v->start] = 0;
    v->rank[v->start] = steps_left(v, v->e->pos, g) * STEP * PATH_SCALE;
    enqueue(v, v->start);
    while (v->n > 0) {
        const u32 here = dequeue(v);
        const point p = place_of(v, here);
        if (g != nullptr && steps_left(v, p, g) == 0 && (here == v->start || can_stand(s, v->e, p, false)))
            return here;
        for (u32 k = v->layered ? 0 : 9; k < (v->layered ? 27u : 18u); k++) {
            const i32 dx = (i32)(k % 3) - 1, dy = (i32)(k / 3 % 3) - 1, dz = (i32)(k / 9) - 1;
            const i32 x = p.x + dx, y = p.y + dy;
            if ((dx | dy | dz) == 0 || x < v->x0 || x >= v->x0 + v->wide || y < v->y0 || y >= v->y0 + v->deep)
                continue;
            point q = {.x = (i16)x, .y = (i16)y, .z = (i16)(p.z + dz), .map = p.map};
            if (v->w.grid != GRID_SQUARE && cells_apart(v->w.grid, p, q) > 1)
                continue;
            if (!v->layered)
                q.z = (i16)height_at(s, q);
            else if (q.z < v->low || q.z >= v->low + v->layers)
                continue;
            if (!conceivable(v, p, q))
                continue;
            const step_info st = step_cost(s, &v->w, p, q, gait);
            const i32 cost = v->cost[here] + st.cost * PATH_SCALE + detour(v, p, q, g);
            const u32 there = node_at(v, q);
            if (!st.ok || cost >= v->cost[there] || (feet >= 0 && cost / PATH_SCALE > feet))
                continue;
            v->cost[there] = cost;
            v->rank[there] = cost + steps_left(v, q, g) * STEP * PATH_SCALE;
            v->from[there] = (u8)k;
            enqueue(v, there);
        }
    }
    return v->nodes;
}

static bool on_a_map(session *s, const ent *e)
{
    return e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE && map_cell(&s->w, e->pos.map, e->pos.x, e->pos.y) != nullptr;
}

static status search(session *s, ent *e, point dest, i32 within, enum move_mode mode, i32 feet, point *out, u32 cap,
                     u32 *n, i32 *cost)
{
    *n = 0;
    *cost = 0;
    survey v;
    TRY(survey_open(s, e, &dest, mode, feet, &v));
    const goal g = {.at = dest, .within = within / STEP};
    const u32 end = explore(&v, &g, feet);
    if (end != v.nodes) {
        u32 len = 0;
        for (u32 pass = 0; pass < 2 && len <= cap; pass++) { // count the steps, then write them down
            u32 i = len;
            for (u32 at = end; at != v.start;) {
                const point p = place_of(&v, at);
                if (pass == 0)
                    len++;
                else
                    out[--i] = p;
                const i32 k = v.from[at];
                at = node_at(&v, (point){.x = (i16)(p.x - (k % 3 - 1)), .y = (i16)(p.y - (k / 3 % 3 - 1)),
                                         .z = (i16)(p.z - (k / 9 - 1)), .map = p.map});
            }
        }
        if (len <= cap) {
            *n = len;
            *cost = v.cost[end] / PATH_SCALE;
        }
    }
    survey_close(&v);
    return DND_OK;
}

// The cheapest way to a place, or to within some feet of it. Left to itself (MM_ANY), a creature takes to the air where
// its legs won't get it there; `mode` then says so.
status find_path(session *s, ent *e, point dest, i32 within, enum move_mode *mode, i32 feet, point *out, u32 cap,
                 u32 *n,
                 i32 *cost)
{
    *n = 0;
    *cost = 0;
    const bool free = *mode == MM_ANY;
    if (!on_a_map(s, e) || (dest.map != 0 && dest.map != e->pos.map))
        return DND_OK;
    dest.map = e->pos.map;
    dest.z = (i16)imax(dest.z, height_at(s, dest));
    *mode = way_to(s, e, dest, *mode);
    if ((*mode == MM_FLY || *mode == MM_BURROW) && speed_of(s, e, *mode) == 0)
        return DND_OK; // these can't be done with one's legs
    TRY(search(s, e, dest, within, *mode, feet, out, cap, n, cost));
    const bool counts = s->w.hdr->combat.active && e->in_combat && feet < 0;
    if (!free || *mode != MM_WALK || (*n > 0 && (!counts || *cost <= movement_left(s, e, MM_WALK))) ||
        speed_of(s, e, MM_FLY) <= (*n > 0 ? speed_of(s, e, MM_WALK) : 0))
        return DND_OK;
    *mode = MM_FLY;
    return search(s, e, dest, within, MM_FLY, feet, out, cap, n, cost);
}

// The movement it takes to end up in each cell around the creature, at its own height or on the ground; -1 = out of
// reach.
status survey_reach(session *s, ent *e, enum move_mode mode, i32 feet, reach_map *out)
{
    *out = (reach_map){};
    if (!on_a_map(s, e))
        return DND_OK;
    survey v;
    TRY(survey_open(s, e, nullptr, mode, feet, &v));
    (void)explore(&v, nullptr, feet);
    *out = (reach_map){.x0 = v.x0, .y0 = v.y0, .wide = v.wide, .deep = v.deep, .bytes = v.cells * sizeof(i32)};
    out->cost = mem_realloc(&s->alloc, nullptr, 0, out->bytes);
    const status st = out->cost != nullptr ? DND_OK : DND_E_NOMEM;
    for (u32 i = 0; st == DND_OK && i < v.cells; i++) {
        point p = {.x = (i16)(v.x0 + (i32)i % v.wide), .y = (i16)(v.y0 + (i32)i / v.wide), .map = e->pos.map};
        const i32 ground = height_at(s, p);
        p.z = (i16)(v.layered && mode != MM_CLIMB ? imax(e->pos.z, ground) : ground);
        const bool looked = !v.layered || (p.z >= v.low && p.z < v.low + v.layers);
        const i32 cost = looked ? v.cost[node_at(&v, p)] : INT32_MAX;
        out->cost[i] = cost != INT32_MAX && can_stand(s, e, p, false) ? cost / PATH_SCALE : -1;
    }
    survey_close(&v);
    return st;
}

void reach_free(session *s, reach_map *r) { mem_free(&s->alloc, r->cost, r->bytes); }
