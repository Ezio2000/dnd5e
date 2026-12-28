// Finding a way on free maps, where creatures go straight on in any direction.
//
// The search spreads from cell to cell like any other, but every place remembers where the last bend on the way to it
// was: from there on the way is a straight line (Theta*). So a way is a list of bends, and what it costs is what the
// lines between them cost when somebody walks them, foot by foot and by the rules of step_cost().
#include "rules/walker.h"

constexpr u8 BLOCKED = UINT8_MAX;
constexpr i32 AMPLE = 200;         // cells by which a way may lead around everything that lies between
constexpr i32 FARTHEST = 100'000; // feet: no map is as large as that

// --- straight on -----------------------------------------------------------------------------------------------------
stretch stretch_to(point from, point to, bool on_foot)
{
    const i64 dx = to.x - from.x, dy = to.y - from.y, dz = on_foot ? 0 : to.z - from.z;
    return (stretch){.from = from, .to = to, .steps = imax(cells_apart(GRID_FREE, from, to), iabs((i32)dz)),
                     .length = (i32)isqrt64((u64)(dx * dx + dy * dy + dz * dz) * FINE * FINE)};
}

point stretch_at(const stretch *t, i32 i)
{
    point p = on_the_way(GRID_FREE, t->from, t->to, i, t->steps);
    p.z = (i16)(t->from.z + floor_div(2 * (t->to.z - t->from.z) * i + t->steps, 2 * t->steps));
    return p;
}

i32 stretch_step(const stretch *t, i32 i)
{
    return (i32)((i64)t->length * i / t->steps - (i64)t->length * (i - 1) / t->steps);
}

// Both of them for one step after the other, without dividing: searches take many.
typedef struct stroll {
    i32 twice, dx, dy, dz, x, y, z, part, rest, owed; // what is left over from rounding, in halves of a step
    point at;
    i32 piece;
} stroll;

static stroll stroll_along(const stretch *t)
{
    const i32 n = imax(t->steps, 1), on_foot = t->steps < iabs(t->to.z - t->from.z);
    return (stroll){.twice = 2 * n, .dx = 2 * (t->to.x - t->from.x), .dy = 2 * (t->to.y - t->from.y),
                    .dz = on_foot ? 0 : 2 * (t->to.z - t->from.z), .x = n, .y = n, .z = n, .part = t->length / n,
                    .rest = t->length % n, .at = t->from};
}

static i32 roll_over(i32 *left, i32 more, i32 twice)
{
    *left += more;
    const i32 on = *left >= twice ? 1 : *left < 0 ? -1 : 0;
    *left -= on * twice;
    return on;
}

static void stroll_on(stroll *w)
{
    w->at.x = (i16)(w->at.x + roll_over(&w->x, w->dx, w->twice));
    w->at.y = (i16)(w->at.y + roll_over(&w->y, w->dy, w->twice));
    w->at.z = (i16)(w->at.z + roll_over(&w->z, w->dz, w->twice));
    w->owed += 2 * w->rest;
    const i32 more = w->owed >= w->twice;
    w->owed -= more * w->twice;
    w->piece = w->part + more;
}

// --- the part of the map that is searched ----------------------------------------------------------------------------
typedef struct roam {
    session *s;
    ent *e;
    walker w;
    enum move_mode mode;
    bool afloat;            // in the air or under water, at one height
    bool rises;             // ... but over hills as well
    point origin;
    i32 x0, y0, wide, deep;
    u32 nodes, start;
    i32 *cost;              // the cheapest way found so far
    u32 *bend;              // where its last stretch begins
    i16 *ground;            // how high it is there
    u8 *ease;               // feet of movement for every foot there; 0: nobody has looked yet
    frontier next;
    void *mem;
    usize bytes;
} roam;

static u32 node_at(const roam *v, point p) { return (u32)((p.y - v->y0) * v->wide + (p.x - v->x0)); }
static bool within_view(const roam *v, point p)
{
    return p.x >= v->x0 && p.x < v->x0 + v->wide && p.y >= v->y0 && p.y < v->y0 + v->deep;
}

static point grounded(const roam *v, point p) // or at the height that is kept
{
    const i16 ground = v->ground[node_at(v, p)];
    p.z = !v->afloat ? ground : v->rises && ground > v->origin.z ? ground : v->origin.z;
    return p;
}

static point place_of(const roam *v, u32 node)
{
    const point p = {.x = (i16)(v->x0 + (i32)node % v->wide), .y = (i16)(v->y0 + (i32)node / v->wide),
                     .map = v->origin.map};
    return node == v->start ? v->origin : grounded(v, p);
}

static status roam_open(session *s, ent *e, point origin, enum move_mode mode, i32 far, bool wary, roam *v)
{
    const map_rec *m = map_info(&s->w, origin.map);
    *v = (roam){.s = s, .e = e, .mode = mode, .origin = origin,
                .afloat = mode == MM_FLY || (m->underwater && mode != MM_BURROW)};
    v->x0 = imax(origin.x - far, 0);
    v->y0 = imax(origin.y - far, 0);
    v->wide = imin(origin.x + far, m->w - 1) - v->x0 + 1;
    v->deep = imin(origin.y + far, m->h - 1) - v->y0 + 1;
    v->nodes = (u32)v->wide * (u32)v->deep;
    v->start = node_at(v, origin);
    v->bytes = (usize)v->nodes * (2 * sizeof(i32) + 3 * sizeof(u32) + sizeof(i16) + 1);
    v->mem = mem_realloc(&s->alloc, nullptr, 0, v->bytes);
    if (v->mem == nullptr)
        return DND_E_NOMEM;
    const status opened = walker_open(s, e, &v->w);
    if (opened != DND_OK) {
        mem_free(&s->alloc, v->mem, v->bytes);
        return opened;
    }
    v->w.careful = true;
    v->w.wary = wary;
    v->cost = v->mem;
    v->next.rank = v->cost + v->nodes;
    v->bend = (u32 *)(void *)(v->next.rank + v->nodes);
    v->next.heap = v->bend + v->nodes;
    v->next.slot = v->next.heap + v->nodes;
    v->ground = (i16 *)(void *)(v->next.slot + v->nodes);
    v->ease = (u8 *)(v->ground + v->nodes);
    for (u32 i = 0; i < v->nodes; i++) {
        v->cost[i] = INT32_MAX;
        v->next.slot[i] = 0;
        v->ground[i] = (i16)height_at(s, (point){.x = (i16)(v->x0 + (i32)i % v->wide), .map = origin.map,
                                                 .y = (i16)(v->y0 + (i32)i / v->wide)});
        v->ease[i] = 0;
    }
    return DND_OK;
}

static void roam_close(roam *v)
{
    walker_close(v->s, &v->w);
    mem_free(&v->s->alloc, v->mem, v->bytes);
}

static enum move_mode gait_of(const roam *v) { return v->mode == MM_FLY || v->mode == MM_CLIMB ? v->mode : MM_WALK; }

// Whether the body fits there and how hard the going is, looked up once: it doesn't matter where one comes from.
static u8 ease_of(roam *v, point p)
{
    u8 *k = &v->ease[node_at(v, p)];
    if (*k == 0) {
        const step_info st = step_cost(v->s, &v->w, p, p, gait_of(v), FINE);
        *k = st.ok ? (u8)imin(st.cost / FINE, BLOCKED - 1) : BLOCKED;
    }
    return *k;
}

// What it costs to go straight from one place to another; INT32_MAX if that is no way or takes more than `most`.
static i32 way(roam *v, point a, point b, i32 most)
{
    session *s = v->s;
    const stretch t = stretch_to(a, b, !v->afloat);
    if (t.length > most)
        return INT32_MAX;
    const bool even = !v->afloat || a.z == b.z;
    const i32 hard = !v->w.climbs && !v->w.fast_climb;
    i32 cost = 0;
    point p = a;
    stroll on = stroll_along(&t);
    for (i32 i = 1; i <= t.steps; i++) {
        stroll_on(&on);
        point q = on.at;
        const i32 piece = on.piece;
        if (!v->afloat)
            q = i == t.steps ? b : grounded(v, q);
        else if (v->rises)
            q.z = (i16)imax(q.z, v->ground[node_at(v, q)]);
        if (even && (!v->afloat || q.z == v->origin.z)) {
            const i32 ease = ease_of(v, q), rise = q.z - p.z;
            if (ease == BLOCKED || iabs(rise) > (v->afloat ? 1 : LEDGE))
                return INT32_MAX;
            cost += piece * ease;
            if (rise > 1)
                cost += rise * FINE * (ease + (terrain_at(s, q)->climb ? 0 : hard));
        } else {
            const step_info st = step_cost(s, &v->w, v->rises ? q : p, q, gait_of(v), piece);
            if (!st.ok)
                return INT32_MAX;
            cost += st.cost;
        }
        if (cost > most)
            return INT32_MAX;
        p = q;
    }
    return cost;
}

// --- cliffs ----------------------------------------------------------------------------------------------------------
// Up or down along a wall, or over its edge.
static i32 climb(roam *v, point a, point b)
{
    const stretch t = stretch_to(a, b, false);
    i32 cost = 0;
    point p = a;
    for (i32 i = 1; i <= t.steps; i++) {
        const point q = stretch_at(&t, i);
        const step_info st = step_cost(v->s, &v->w, p, q, MM_CLIMB, stretch_step(&t, i));
        if (!st.ok || (q.z > height_at(v->s, q) && !has_hold(v->s, v->e, q)))
            return INT32_MAX;
        cost += st.cost;
        p = q;
    }
    return cost;
}

// Whoever climbs goes straight up or down beside the cliff and over its edge at the top.
static point turning_point(point a, point b)
{
    point p = a.z < b.z ? a : b;
    p.z = (i16)imax(a.z, b.z);
    return p;
}

static i32 climb_over(roam *v, point a, point b)
{
    const point c = turning_point(a, b);
    const i32 first = climb(v, a, c);
    const i32 then = first != INT32_MAX ? climb(v, c, b) : INT32_MAX;
    return then != INT32_MAX ? first + then : INT32_MAX;
}

// --- searching -------------------------------------------------------------------------------------------------------
static bool there(const roam *v, point p, const goal *g)
{
    if (g->within == 0)
        return p.x == g->at.x && p.y == g->at.y;
    return (g->n > 0 ? steps_apart(GRID_FREE, p, v->w.n, g->at, g->n) // on a ledge one is out of reach from below
                     : steps_between(GRID_FREE, p, v->w.n, g->at, 0)) <= g->within;
}

static i32 still_to_go(const roam *v, point p, const goal *g) // at least
{
    if (g == nullptr)
        return 0;
    const i64 dx = g->at.x - p.x, dy = g->at.y - p.y;
    const i32 spared = g->within > 0 ? (g->within + 1) * FINE + (GIRTH[v->w.n] + GIRTH[g->n]) * FINE / 2 : 0;
    return imax((i32)isqrt64((u64)(dx * dx + dy * dy) * FINE * FINE) - spared, 0);
}

static void found(roam *v, point p, i32 cost, u32 bend, const goal *g)
{
    const u32 node = node_at(v, p);
    v->cost[node] = cost;
    v->bend[node] = bend;
    v->next.rank[node] = cost + still_to_go(v, p, g);
    frontier_put(&v->next, node);
}

// Searches until the goal is reached, or all there is at a price up to `most`. Returns the goal's node, or `nodes`.
static u32 explore(roam *v, const goal *g, i32 most)
{
    found(v, v->origin, 0, v->start, g);
    while (v->next.n > 0) {
        const u32 here = frontier_take(&v->next), last = v->bend[here];
        const point p = place_of(v, here), from = place_of(v, last);
        if (g != nullptr && there(v, p, g) && (here == v->start || can_stand(v->s, v->e, p, false)))
            return here;
        for (i32 k = 0; k < 9; k++) {
            point q = {.x = (i16)(p.x + k % 3 - 1), .y = (i16)(p.y + k / 3 - 1), .map = p.map};
            if (k == 4 || !within_view(v, q))
                continue;
            q = grounded(v, q);
            const u32 node = node_at(v, q);
            const bool settled = v->cost[node] != INT32_MAX && v->next.slot[node] == 0; // its turn has been before
            if (settled || ease_of(v, q) == BLOCKED)
                continue;
            // Straight on from the last bend, or around another one here
            i32 best = imin(v->cost[node] - 1, most);
            u32 bend = v->nodes;
            const i32 on = last != here && best >= v->cost[last] ? way(v, from, q, best - v->cost[last]) : INT32_MAX;
            if (on != INT32_MAX) {
                best = v->cost[last] + on - 1;
                bend = last;
            }
            const i32 off = best >= v->cost[here] ? way(v, p, q, best - v->cost[here]) : INT32_MAX;
            if (off != INT32_MAX) {
                best = v->cost[here] + off - 1;
                bend = here;
            }
            if (bend != v->nodes)
                found(v, q, best + 1, bend, g);
        }
        for (i32 k = 0; v->mode == MM_CLIMB && k < 8; k++)
            for (i32 far = 2; far <= GIRTH[v->w.n] / 2 + 2; far++) {
                point q = {.x = (i16)(p.x + COMPASS[k][0] * far), .y = (i16)(p.y + COMPASS[k][1] * far), .map = p.map};
                if (!within_view(v, q))
                    break;
                q = grounded(v, q);
                if (iabs(q.z - p.z) <= 1 || ease_of(v, q) == BLOCKED)
                    continue;
                const i32 cost = climb_over(v, p, q);
                if (cost != INT32_MAX && v->cost[here] + cost < v->cost[node_at(v, q)] && v->cost[here] + cost <= most)
                    found(v, q, v->cost[here] + cost, here, g);
                if (cost != INT32_MAX)
                    break;
            }
    }
    return v->nodes;
}

// --- the way as a list of points -------------------------------------------------------------------------------------
constexpr u32 MAX_BENDS = 256;
typedef struct trail {
    point at[MAX_BENDS]; // the first is where it begins
    u32 n;
    i32 cost;
} trail;

static bool trail_add(trail *t, point p)
{
    if (t->n == MAX_BENDS)
        return false;
    t->at[t->n++] = p;
    return true;
}

static bool trail_from(roam *v, u32 end, trail *t) // appends the way to `end`
{
    const u32 first = t->n;
    for (u32 at = end; at != v->start; at = v->bend[at]) {
        const point p = place_of(v, at), q = place_of(v, v->bend[at]);
        if (!trail_add(t, p) ||
            (v->mode == MM_CLIMB && way(v, q, p, INT32_MAX) == INT32_MAX && !trail_add(t, turning_point(q, p))))
            return false;
    }
    for (u32 i = first, k = t->n; i + 1 < k; i++) { // it has been followed backwards
        const point p = t->at[i];
        t->at[i] = t->at[--k];
        t->at[k] = p;
    }
    t->cost += v->cost[end];
    return true;
}

static bool hangs(const roam *v, point p) { return !v->afloat && p.z != height_at(v->s, p); }

// Leaves out bends that a straight line makes superfluous.
static void tighten(roam *v, trail *t)
{
    for (u32 i = 0; i + 2 < t->n;) {
        const bool climbs = hangs(v, t->at[i]) || hangs(v, t->at[i + 1]) || hangs(v, t->at[i + 2]);
        const i32 a = climbs ? INT32_MAX : way(v, t->at[i], t->at[i + 1], INT32_MAX);
        const i32 b = climbs ? INT32_MAX : way(v, t->at[i + 1], t->at[i + 2], INT32_MAX);
        const i32 straight = a != INT32_MAX && b != INT32_MAX ? way(v, t->at[i], t->at[i + 2], a + b) : INT32_MAX;
        if (straight == INT32_MAX) {
            i++;
            continue;
        }
        t->cost += straight - a - b;
        t->n--;
        for (u32 k = i + 1; k < t->n; k++)
            t->at[k] = t->at[k + 1];
        i = i > 0 ? i - 1 : 0;
    }
}

// On foot or along walls. Somebody who hangs there may have to go down first.
static status walk(session *s, ent *e, const goal *g, enum move_mode mode, i32 most, i32 far, bool wary, trail *t)
{
    const i32 ground = height_at(s, g->at);
    point origin = e->pos;
    i32 before = 0;
    trail best = {};
    for (u32 pass = 0; pass < 2; pass++) {
        roam v;
        TRY(roam_open(s, e, origin, mode, far, wary, &v));
        *t = (trail){.at = {e->pos}, .n = 1};
        bool ok = true;
        if (pass > 0) {
            t->cost = before = climb(&v, e->pos, origin);
            ok = before != INT32_MAX && trail_add(t, origin);
        }
        const u32 end = ok ? explore(&v, g, most - before) : v.nodes;
        ok = ok && end != v.nodes && trail_from(&v, end, t);
        if (ok)
            tighten(&v, t);
        if (ok && mode == MM_CLIMB && g->within == 0 && g->at.z > ground) { // up to where it wants to hang
            const i32 up = climb(&v, t->at[t->n - 1], g->at);
            ok = up != INT32_MAX && trail_add(t, g->at);
            t->cost = ok ? t->cost + up : 0;
        }
        roam_close(&v);
        if (ok && (best.n == 0 || t->cost < best.cost))
            best = *t;
        origin.z = (i16)height_at(s, origin);
        if (mode != MM_CLIMB || origin.z == e->pos.z)
            break;
    }
    *t = best;
    return DND_OK;
}

// Through the air or the water: straight there if possible; otherwise up, around whatever is in the way at one height,
// and down again.
static status glide(session *s, ent *e, const goal *g, enum move_mode mode, i32 most, i32 far, bool wary, trail *t)
{
    i32 top = INT32_MIN;
    for (u32 pass = 0; pass < 3; pass++) {
        point origin = e->pos;
        origin.z = (i16)(pass == 0 ? e->pos.z : pass == 1 ? imax(e->pos.z, g->at.z) : top);
        roam v;
        TRY(roam_open(s, e, origin, mode, far, wary, &v));
        *t = (trail){.at = {e->pos}, .n = 1};
        bool ok = true;
        if (pass == 0) {
            const stretch line = stretch_to(e->pos, g->at, false);
            i32 i = 1;
            for (; g->within > 0 && i < line.steps; i++) // no further than need be
                if (steps_apart(GRID_FREE, stretch_at(&line, i), v.w.n, g->at, g->n) <= g->within &&
                    can_stand(s, e, stretch_at(&line, i), false))
                    break;
            const point stop = g->within > 0 ? stretch_at(&line, i) : g->at;
            t->cost = way(&v, e->pos, stop, most);
            ok = t->cost != INT32_MAX && can_stand(s, e, stop, false) && trail_add(t, stop);
        } else {
            for (u32 i = 0; pass == 1 && i < v.nodes; i++)
                top = imax(top, height_at(s, place_of(&v, i)));
            const i32 up = origin.z != e->pos.z ? way(&v, e->pos, origin, most) : 0;
            ok = up != INT32_MAX && (up == 0 || trail_add(t, origin));
            t->cost = ok ? up : 0;
            const u32 end = ok ? explore(&v, g, most - up) : v.nodes;
            ok = ok && end != v.nodes && trail_from(&v, end, t);
            point stop = ok ? t->at[t->n - 1] : origin;
            stop.z = (i16)imax(g->at.z, height_at(s, stop));
            if (ok && stop.z != origin.z) {
                const i32 down = way(&v, t->at[t->n - 1], stop, INT32_MAX);
                ok = down != INT32_MAX && can_stand(s, e, stop, false) && trail_add(t, stop);
                t->cost += ok ? down : 0;
            }
            if (ok)
                tighten(&v, t);
        }
        roam_close(&v);
        if (ok)
            return DND_OK;
        if (pass == 1 && top <= origin.z)
            break; // it is as high as that already
    }
    t->n = 0;
    return DND_OK;
}

status roam_search(session *s, ent *e, goal to, enum move_mode mode, i32 feet, bool wary, point *out, u32 cap, u32 *n,
                   i32 *cost)
{
    *n = 0;
    *cost = 0;
    feet = imin(feet, FARTHEST);
    if (to.within == 0 && mode != MM_FLY && mode != MM_CLIMB && !map_info(&s->w, e->pos.map)->underwater)
        to.at.z = (i16)height_at(s, to.at); // whoever walks gets no higher
    const i32 most = feet >= 0 ? feet * FINE : INT32_MAX / 2;
    const i32 away = cells_apart(GRID_FREE, e->pos, to.at), far = feet >= 0 ? feet : 2 * away + AMPLE;
    const bool afloat = mode == MM_FLY || (map_info(&s->w, e->pos.map)->underwater && mode != MM_BURROW);
    if ((feet >= 0 && away - to.within - 2 * GIRTH[4] > feet) || (away == 0 && e->pos.z == to.at.z) ||
        (to.within == 0 && !can_stand(s, e, to.at, false)) ||
        (to.within > 0 && steps_apart(GRID_FREE, e->pos, space_of(s, e), to.at, to.n) <= to.within))
        return DND_OK; // too far away, no room, or there already
    trail t;
    TRY(afloat ? glide(s, e, &to, mode, most, far, wary, &t) : walk(s, e, &to, mode, most, far, wary, &t));
    if (t.n < 2 || t.n - 1 > cap || t.cost > most)
        return DND_OK;
    copy_bytes(out, t.at + 1, (t.n - 1) * sizeof *out);
    *n = t.n - 1;
    *cost = ceil_div(t.cost, FINE);
    return DND_OK;
}

status roam_reach(session *s, ent *e, enum move_mode mode, i32 feet, reach_map *out)
{
    roam v;
    feet = imin(feet, FARTHEST);
    TRY(roam_open(s, e, e->pos, mode, feet >= 0 ? feet : INT16_MAX, false, &v));
    v.rises = v.afloat;
    (void)explore(&v, nullptr, feet >= 0 ? feet * FINE : INT32_MAX / 2);
    *out = (reach_map){.x0 = v.x0, .y0 = v.y0, .wide = v.wide, .deep = v.deep, .bytes = v.nodes * sizeof(i32)};
    out->cost = mem_realloc(&s->alloc, nullptr, 0, out->bytes);
    const status st = out->cost != nullptr ? DND_OK : DND_E_NOMEM;
    for (u32 i = 0; st == DND_OK && i < v.nodes; i++) {
        const bool fits = v.cost[i] != INT32_MAX && can_stand(s, e, place_of(&v, i), false);
        out->cost[i] = fits ? ceil_div(v.cost[i], FINE) : -1;
    }
    roam_close(&v);
    return st;
}
