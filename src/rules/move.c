// Movement: costs, paths, Opportunity Attacks, forced movement, falling, teleportation, mounts.
#include "engine/session.h"

constexpr i32 STEP = 5;

// --- costs ------------------------------------------------------------------------------------------------
// What a creature brings to every step it takes and whatever could be in its way, looked up once.
typedef struct obstacle {
    point pos;
    i32 n;        // cells per side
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
    i32 n;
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
        if (proof || ((d->difficult > 1 || d->blocks_move || d->confines) && zone_affects(s, z, e)))
            w->edges[w->n_edges++] = (zone_edge){.area = zone_area(s, z), .difficult = proof ? 1 : d->difficult,
                                                 .blocks = proof || d->blocks_move, .confines = d->confines,
                                                 .inside = zone_covers(s, z, e)};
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

typedef struct step_info {
    bool ok;
    i32 cost;
    enum move_mode mode; // speed that pays for the step
} step_info;

static bool footprint_clear(session *s, const walker *w, point to, bool *difficult)
{
    for (i32 y = 0; y < w->n; y++)
        for (i32 x = 0; x < w->n; x++) {
            const point q = {.x = (i16)(to.x + x), .y = (i16)(to.y + y), .z = to.z, .map = to.map};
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
        if (!(o->pos.x < to.x + w->n && to.x < o->pos.x + o->n && o->pos.y < to.y + w->n &&
              to.y < o->pos.y + o->n && o->pos.z < to.z + w->n && to.z < o->pos.z + o->n))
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
    // Climbing is every vertical step, and every step that ends hanging on the wall.
    const bool flying = mode == MM_FLY, aloft = mode == MM_CLIMB && (to.z != from.z || to.z > height_at(s, to));

    step_info r = {.cost = STEP, .mode = MM_WALK};
    const i32 dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    if (from.map != to.map || imax(imax(iabs(dx), iabs(dy)), iabs(dz)) != 1)
        return r;
    bool difficult = false;
    if (!footprint_clear(s, w, to, &difficult))
        return r;
    // Diagonal movement can't cut the corner of something that fills its space.
    if (dx != 0 && dy != 0 && !w->ghost) {
        const point a = {.x = (i16)(from.x + dx), .y = from.y, .z = from.z, .map = from.map};
        const point b = {.x = from.x, .y = (i16)(from.y + dy), .z = from.z, .map = from.map};
        const terrain_def *ta = terrain_at(s, a), *tb = terrain_at(s, b);
        if (ta == nullptr || tb == nullptr || ta->blocks_move || tb->blocks_move)
            return r;
    }
    const terrain_def *t = terrain_at(s, to);
    const bool liquid = t->liquid || map_info(&s->w, to.map)->underwater;
    if (flying) {
        r.mode = MM_FLY;
    } else if (liquid && t->deep) {
        r.mode = w->swims ? MM_SWIM : MM_WALK;
        if (r.mode == MM_WALK && !w->water_walk)
            r.cost += STEP;
    } else if (t->climb || dz > 0 || aloft) {
        r.mode = w->climbs ? MM_CLIMB : MM_WALK;
        if (r.mode == MM_WALK && !w->fast_climb)
            r.cost += STEP;
    } else if (liquid && !w->water_walk && !w->swims) {
        difficult = true; // shin- to waist-deep
    }
    if (!flying && (t->difficult || t->ice) && !(t->ice && w->ice_walk) && !(t->earth && w->earth_glide))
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

i32 movement_left(session *s, ent *e, enum move_mode m)
{
    const i32 speed = speed_of(s, e, m);
    return speed <= 0 ? 0 : imax(speed + e->turn.extra_move - e->turn.moved, 0);
}

static bool counts_movement(session *s, const ent *e) { return s->w.hdr->combat.active && e->in_combat; }

// --- grapples ---------------------------------------------------------------------------------------------------
status check_grapples(session *s, ent_id who)
{
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        if (f->def != s->db->wk.grappled || (f->owner != who && f->source != who) || f->owner == f->source)
            continue;
        ent *a = E(s, f->source), *b = E(s, f->owner);
        const i32 range = f->vars[0] > 0 ? (i32)f->vars[0] : STEP;
        if (a == nullptr || b == nullptr || distance_ft(s, a, b) > range || on_other_plane(s, a, b))
            TRY(eff_remove(s, f->h.id));
    }
    return DND_OK;
}

static status drag_grappled(session *s, ent_id who, point from)
{
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        if (f->def != s->db->wk.grappled || f->source != who || f->owner == who)
            continue;
        ent *a = E(s, who), *b = E(s, f->owner);
        const i32 range = f->vars[0] > 0 ? (i32)f->vars[0] : STEP;
        if (b == nullptr || distance_ft(s, a, b) <= range)
            continue;
        point to = from;
        if (!can_stand(s, b, to, false))
            to = nearest_free(s, b, from);
        EMIT(s, PUSHED, pushed, f->def, .who = f->owner,
             .from = {b->pos.x, b->pos.y, b->pos.z, b->pos.map, 0},
             .to = {to.x, to.y, to.z, to.map, 0});
        TRY(relocate(s, f->owner, to, true));
    }
    return DND_OK;
}

static dnd_point pub(point p) { return (dnd_point){p.x, p.y, p.z, p.map, 0}; }

// --- position changes ------------------------------------------------------------------------------------------------
// Slippery ice: DC 10 Dexterity or fall, the first time on a turn that somebody steps onto it and at the start of a
// turn there.
status ice_underfoot(session *s, ent_id who, bool turn_begins)
{
    ent *e = E(s, who);
    const terrain_def *t = e != nullptr ? terrain_at(s, e->pos) : nullptr;
    if (t == nullptr || !t->ice || e->dead || e->kind == ENT_OBJECT || e->flying || e->mount != 0 || e->carrier != 0 ||
        e->pos.z > height_at(s, e->pos) || has_tagged_effect(s, e, "ice_walk"))
        return DND_OK;
    const world_hdr *h = s->w.hdr;
    const i64 stamp = h->combat.active ? (i64)h->turn_no : -1 - h->time;
    if (!turn_begins && e->ice_stamp == stamp)
        return DND_OK;
    e->ice_stamp = stamp;
    bool ok = false;
    const def_id cause = s->db->enum_def[K_TERRAIN][map_cell(&s->w, e->pos.map, e->pos.x, e->pos.y)->terrain];
    TRY(saving_throw(s, &(save_req){.who = who, .ability = 1, .dc = 10, .cause = cause,
                                    .against = bit64(db_index(s->db, s->db->wk.prone))}, &ok, nullptr));
    const apply_args a = {.def = s->db->wk.prone, .source = who, .no_cast = true};
    return ok ? DND_OK : eff_apply(s, who, &a, nullptr);
}

static bool same_place(point a, dnd_point b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.map == b.map; }

// Whether the latest news about a creature is that it has got there.
static bool told_of(const session *s, ent_id who, point to)
{
    for (u32 i = s->events.len; i > 0; i--) {
        const dnd_event *e = &s->events.data[i - 1].ev;
        if (e->type == DND_EV_MOVED && e->u.moved.who == who)
            return same_place(to, e->u.moved.to);
        if (e->type == DND_EV_TELEPORTED && e->u.teleported.who == who)
            return same_place(to, e->u.teleported.to);
        if (e->type == DND_EV_PUSHED && e->u.pushed.who == who)
            return same_place(to, e->u.pushed.to);
        if (e->type == DND_EV_ENTITY_ADDED && e->u.entity_added.who == who)
            return same_place(to, e->u.entity_added.at);
    }
    return false;
}

static void taken_along(session *s, ent *e, point to)
{
    if (same_place(e->pos, pub(to)))
        return;
    EMIT(s, MOVED, moved, 0, .who = e->h.id, .from = pub(e->pos), .to = pub(to), .mode = "carried");
    e->pos = to;
}

// Those who follow the events know where everybody is: a change of place that nobody has told about is told here.
status relocate(session *s, ent_id who, point to, bool forced)
{
    ent *e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    const point from = e->pos;
    to.corner = 0;
    if (!same_place(from, pub(to)) && !told_of(s, who, to)) {
        if ((from.map == MAP_ELSEWHERE) != (to.map == MAP_ELSEWHERE)) // leaves the scene or comes back
            EMIT(s, TELEPORTED, teleported, 0, .who = who, .from = pub(from), .to = pub(to));
        else
            EMIT(s, PUSHED, pushed, 0, .who = who, .from = pub(from), .to = pub(to));
    }
    e->pos = to;
    s->changes++;
    if (e->rider != 0 && E(s, e->rider) != nullptr)
        taken_along(s, E(s, e->rider), to);
    bool carries = false;
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->carrier == who) {
            taken_along(s, o, to);
            carries = true;
        }
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->host == who)
            z->pos = e->pos;
    TRY(zones_after_move(s, who, from));
    TRY(ice_underfoot(s, who, false));
    e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    if (e->rider != 0)
        TRY(zones_after_move(s, e->rider, from));
    if (carries)
        FOR_ROWS(&s->w, TB_ENT, ent, o)
            if (o->carrier == who)
                TRY(zones_after_move(s, o->h.id, from));
    if (forced)
        TRY(check_grapples(s, who));
    return DND_OK;
}

// --- opportunity attacks ----------------------------------------------------------------------------------------------------
static status provoke(session *s, ent_id mover, point to)
{
    ent *m = E(s, mover);
    if (has_flag(s, m, FL_NO_OPPORTUNITY) || !s->w.hdr->combat.active)
        return DND_OK;
    FOR_ROWS(&s->w, TB_ENT, ent, o) {
        m = E(s, mover);
        if (m == nullptr || m->dead || speed_of(s, m, MM_WALK) + speed_of(s, m, MM_FLY) == 0)
            return DND_OK;
        if (o->h.id == mover || o->dead || !o->in_combat || !is_enemy(s, o, m) ||
            (o->turn.reaction_used && o->turn.spare_reactions == 0) || o->carrier != 0 ||
            has_flag(s, o, FL_CANT_ACT) || has_flag(s, o, FL_NO_REACTION) || has_flag(s, o, FL_CANT_OPPORTUNITY) ||
            eff_find(s, o, s->db->wk.grappled, mover) != 0 || // it is dragged along
            !can_see(s, o, m))
            continue;
        const i32 reach = reach_of(s, o);
        const point here = m->pos;
        if (reach <= 0 || distance_ft(s, o, m) > reach)
            continue;
        m->pos = to;
        const i32 after = distance_ft(s, o, m);
        m->pos = here;
        if (after <= reach)
            continue;
        bool made = false;
        TRY(opportunity_attack(s, o->h.id, mover, &made));
    }
    return DND_OK;
}

static bool approaches_fear(session *s, ent *e, point to)
{
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
        if (!flag_in(d->flags, FL_CANT_APPROACH))
            continue;
        ent *src = E(s, f->source);
        if (src == nullptr || src->h.id == e->h.id || !same_map(src, e))
            continue;
        if (point_distance(src->pos, to) < point_distance(src->pos, e->pos))
            return true;
    }
    return false;
}

static void track_straight(ent *e, i32 dx, i32 dy)
{
    if (e->turn.dir_x == dx && e->turn.dir_y == dy) {
        e->turn.straight += STEP;
    } else {
        e->turn.dir_x = (i8)dx;
        e->turn.dir_y = (i8)dy;
        e->turn.straight = STEP;
    }
}

status move_along(session *s, ent_id who, const point *path, u32 n, enum move_mode mode, bool jump)
{
    static const char *const names[] = {"walk", "climb", "swim", "fly", "burrow"};
    ent *e = E(s, who);
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE)
        return refuse(s, DND_E_TARGET, "not_on_a_map", 0, who, 0);
    if (e->dead || has_flag(s, e, FL_CANT_ACT) || has_flag(s, e, FL_CANT_MOVE_WILLINGLY))
        return refuse(s, DND_E_INCAPACITATED, "cannot_move", 0, who, 0);
    if (e->carrier != 0) // it goes where its victim or its captor goes
        return refuse(s, DND_E_STATE, "attached_to_somebody", 0, e->carrier, 0);
    const bool in_combat = counts_movement(s, e);
    point room = e->pos; // the last place on the way where it could stop
    bool moved = false;
    if (mode == MM_FLY && speed_of(s, e, MM_FLY) == 0)
        return refuse(s, DND_E_NO_MOVEMENT, "no_fly_speed", 0, who, 0);
    if (in_combat && has_flag(s, e, FL_MOVE_OR_ACT) && (e->turn.action_used || e->turn.bonus_used))
        return refuse(s, DND_E_NO_MOVEMENT, "may_only_move_or_act", 0, who, 0);
    for (u32 i = 0; i < n; i++) {
        e = E(s, who);
        if (e == nullptr || e->dead || has_flag(s, e, FL_CANT_ACT))
            break; // something on the way stopped the creature
        const point from = e->pos;
        point to = path[i];
        if (e->carrier != 0 || (i > 0 && !same_place(from, pub(path[i - 1]))))
            break; // ... or took it elsewhere
        if (to.x == from.x && to.y == from.y && to.z == from.z)
            continue;
        const bool fly = mode == MM_FLY || (e->flying && mode != MM_WALK);
        walker w;
        TRY(walker_open(s, e, &w));
        const bool climb = mode == MM_CLIMB && !fly;
        const step_info st = step_cost(s, &w, from, to, fly || jump ? MM_FLY : climb ? MM_CLIMB : MM_WALK);
        walker_close(s, &w);
        if (climb && to.z > height_at(s, to) && !has_hold(s, e, to))
            return refuse(s, DND_E_BLOCKED, "nothing_to_climb", 0, who, (i32)i);
        if (!st.ok)
            return refuse(s, DND_E_BLOCKED, "path_blocked", 0, who, (i32)i);
        const enum move_mode pay = mode == MM_BURROW ? MM_BURROW : jump ? MM_WALK : st.mode;
        const i32 cost = jump ? STEP : st.cost;
        if (in_combat && movement_left(s, e, pay) < cost) {
            if (i == 0)
                return refuse(s, DND_E_NO_MOVEMENT, "not_enough_movement", 0, who, cost);
            break;
        }
        if (approaches_fear(s, e, to))
            return refuse(s, DND_E_BLOCKED, "frightened_of_going_closer", 0, who, 0);
        TRY(provoke(s, who, to));
        e = E(s, who);
        if (e == nullptr || e->dead || has_flag(s, e, FL_CANT_ACT) ||
            (in_combat && movement_left(s, e, pay) < cost))
            break;
        if (in_combat)
            e->turn.moved = (i16)(e->turn.moved + cost);
        track_straight(e, to.x - from.x, to.y - from.y);
        e->flying = fly;
        e->climbing = climb && to.z > height_at(s, to);
        EMIT(s, MOVED, moved, 0, .who = who, .from = pub(from), .to = pub(to), .cost = cost,
             .mode = jump ? "jump" : names[pay]);
        moved = true;
        TRY(relocate(s, who, to, false));
        TRY(drag_grappled(s, who, from));
        fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who}, .observers = true, .reactions = true};
        TRY(fire(s, EV_MOVED, &a));
        e = E(s, who);
        if (e != nullptr && e->carrier == 0 && can_stand(s, e, e->pos, false))
            room = e->pos;
    }
    e = E(s, who);
    if (e == nullptr || e->dead)
        return DND_OK;
    // Nobody may choose to end a move in another creature's space; whoever is stopped there stays there.
    const bool held = has_flag(s, e, FL_CANT_ACT) || speed_of(s, e, e->flying ? MM_FLY : MM_WALK) == 0;
    if (!held && e->carrier == 0 && e->pos.map != MAP_ELSEWHERE && !can_stand(s, e, e->pos, false)) {
        const point to = can_stand(s, e, room, false) ? room : nearest_free(s, e, e->pos);
        EMIT(s, MOVED, moved, 0, .who = who, .from = pub(e->pos), .to = pub(to), .mode = names[mode]);
        TRY(relocate(s, who, to, true));
    }
    e = E(s, who);
    if (e->flying && e->pos.z <= height_at(s, e->pos))
        e->flying = false;
    TRY(settle(s, who));
    if (!moved || E(s, who) == nullptr)
        return DND_OK;
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who}, .observers = true, .reactions = true};
    return fire(s, EV_MOVE_END, &a);
}

status move_to(session *s, ent_id who, point dest, enum move_mode mode)
{
    point path[256];
    u32 n = 0;
    i32 cost = 0;
    ent *e = E(s, who);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, who, 0);
    TRY(find_path(s, e, dest, 0, mode, -1, path, countof(path), &n, &cost));
    if (n == 0)
        return refuse(s, DND_E_BLOCKED, "no_path", 0, who, 0);
    return move_along(s, who, path, n, mode, false);
}

// --- forced movement -----------------------------------------------------------------------------------------------------------
status teleport(session *s, ent_id who, point to)
{
    bool ok = false;
    TRY(may_teleport(s, who, to, &ok));
    if (!ok)
        return DND_OK;
    ent *e = E(s, who);
    const point from = e->pos;
    to.z = (i16)imax(to.z, height_at(s, to));
    if (to.map != 0 && !can_stand(s, e, to, false))
        to = nearest_free(s, e, to);
    if (e->mount != 0)
        TRY(leave_mount(s, who, false));
    EMIT(s, TELEPORTED, teleported, 0, .who = who, .from = pub(from), .to = pub(to));
    TRY(relocate(s, who, to, true));
    return to.map != 0 ? settle(s, who) : DND_OK;
}

status keep_saddle(session *s, ent_id rider, bool gone, bool *stays)
{
    ent *r = E(s, rider);
    *stays = false;
    if (r == nullptr || r->mount == 0)
        return DND_OK;
    const ent *m = E(s, r->mount);
    TRY(saving_throw(s, &(save_req){.who = rider, .ability = 1, .dc = 10, .cause = s->db->wk.mounted,
                                    .adv = m != nullptr && carries_tagged(s, m, "military_saddle") ? 1 : 0},
                     stays, nullptr));
    return *stays && !gone ? DND_OK : leave_mount(s, rider, !*stays);
}

status push_entity(session *s, ent_id who, point from, i32 feet, bool toward)
{
    ent *e = E(s, who);
    if (e == nullptr || e->pos.map == 0 || e->pos.map != from.map || has_flag(s, e, FL_CANT_BE_MOVED))
        return DND_OK;
    if (e->rider != 0) {
        bool stays;
        TRY(keep_saddle(s, e->rider, false, &stays));
    }
    e = E(s, who);
    if (has_tagged_effect(s, e, "stands_firm") && !e->turn.reaction_used && !has_flag(s, e, FL_NO_REACTION) &&
        !has_flag(s, e, FL_CANT_ACT) && !e->flying) { // Dwarven Plate
        bool firm = false;
        TRY(ask_confirm(s, who, "stand_firm", 0, 0, &firm));
        e = E(s, who);
        if (firm) {
            e->turn.reaction_used = e->in_combat;
            feet -= 10;
        }
    }
    for (i32 i = 0; i < feet / STEP; i++) {
        e = E(s, who);
        i32 dx = e->pos.x - from.x, dy = e->pos.y - from.y;
        if (toward) {
            if (imax(iabs(dx), iabs(dy)) <= 1)
                break;
            dx = -dx;
            dy = -dy;
        }
        if (dx == 0 && dy == 0)
            dx = 1; // same space: pick a direction
        if (iabs(dx) >= 2 * iabs(dy))
            dy = 0;
        else if (iabs(dy) >= 2 * iabs(dx))
            dx = 0;
        point to = {.x = (i16)(e->pos.x + isign(dx)), .y = (i16)(e->pos.y + isign(dy)), .z = e->pos.z,
                    .map = e->pos.map};
        const i32 ground = height_at(s, to);
        if (ground == to.z + 1)
            break; // a ledge stops the creature
        if (!can_stand(s, e, to, false))
            break;
        s->shoving++;
        const status moved = relocate(s, who, to, true);
        s->shoving--;
        TRY(moved);
        e = E(s, who);
        if (e == nullptr || e->dead)
            return DND_OK;
        e->climbing = false; // torn off
        if (!e->flying && e->pos.z > height_at(s, e->pos))
            break; // over the edge
    }
    return settle(s, who);
}

// --- falling ----------------------------------------------------------------------------------------------------------------------------
status settle(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE || e->mount != 0 || e->carrier != 0)
        return DND_OK;
    const i32 ground = height_at(s, e->pos);
    if (e->pos.z <= ground) {
        e->flying = e->climbing = false;
        return DND_OK;
    }
    if (e->climbing && !has_flag(s, e, FL_CANT_ACT) && !has_flag(s, e, FL_CRAWL) && has_hold(s, e, e->pos))
        return DND_OK; // clings to the wall
    e->climbing = false;
    if (e->flying) {
        const bool grounded = has_flag(s, e, FL_CANT_ACT) || has_flag(s, e, FL_CRAWL) ||
                              speed_of(s, e, MM_FLY) == 0;
        if (!grounded || (has_flag(s, e, FL_HOVER) && !e->dead))
            return DND_OK;
    }
    const i32 feet = (e->pos.z - ground) * STEP;
    e->flying = false;
    point to = e->pos;
    to.z = (i16)ground;
    if (!can_stand(s, e, to, false))
        to = nearest_free(s, e, to);
    EMIT(s, MOVED, moved, 0, .who = who, .from = pub(e->pos), .to = pub(to), .mode = "fall");
    TRY(relocate(s, who, to, true));
    return fall(s, who, feet);
}

status fall(session *s, ent_id who, i32 feet)
{
    ent *e = E(s, who);
    if (e == nullptr || feet < 10)
        return DND_OK;
    EMIT(s, FELL, fell, 0, .who = who, .feet = feet);
    if (has_flag(s, e, FL_FALL_SAFE))
        return DND_OK;
    bool safe = false;
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who, .fallen = feet, .cancel = &safe},
                   .observers = true, .reactions = true};
    TRY(fire(s, EV_FALL, &a));
    e = E(s, who);
    if (safe || e == nullptr || e->dead)
        return DND_OK;
    i32 den = 1;
    const terrain_def *t = terrain_at(s, e->pos);
    if (t != nullptr && t->liquid && !e->turn.reaction_used && !has_flag(s, e, FL_CANT_ACT)) {
        // Hitting the surface head or feet first halves the damage.
        bool yes = false, ok = false;
        TRY(ask_confirm(s, who, "dive_into_water", 0, 0, &yes));
        if (yes) {
            E(s, who)->turn.reaction_used = true;
            const u32 ath = db_index(s->db, s->db->wk.athletics), acr = db_index(s->db, s->db->wk.acrobatics);
            e = E(s, who);
            const bool strong = check_bonus(s, e, 0, ath, 0, nullptr) > check_bonus(s, e, 1, acr, 0, nullptr);
            TRY(ability_check(s, who, strong ? 0 : 1, strong ? ath : acr, 0, 15, 0, 0, 0, &ok, nullptr));
            den = ok ? 2 : 1;
        }
    }
    dmg_ctx d = {.target = who, .falling = true};
    dmg_add(&d, dice_make(imin(feet / 10, 20), 6, 0), db_index(s->db, s->db->wk.bludgeoning), 0);
    TRY(dmg_roll_all(s, &d, nullptr));
    TRY(dmg_apply(s, &d, who, 1, den, nullptr));
    e = E(s, who);
    if (d.dealt > 0 && e != nullptr && !e->dead) {
        const apply_args p = {.def = s->db->wk.prone, .source = who, .no_cast = true};
        TRY(eff_apply(s, who, &p, nullptr));
    }
    return DND_OK;
}

// --- mounts --------------------------------------------------------------------------------------------------------
ent *steered_mount(session *s, const ent *rider)
{
    ent *m = rider != nullptr && rider->mount != 0 && !rider->dead ? E(s, rider->mount) : nullptr;
    return m != nullptr && !m->independent && !m->dead ? m : nullptr;
}

bool is_steered(session *s, const ent *mount)
{
    const ent *r = E(s, mount->rider);
    return r != nullptr && r->in_combat && steered_mount(s, r) == mount;
}

status leave_mount(session *s, ent_id rider, bool prone)
{
    ent *r = E(s, rider);
    if (r == nullptr || r->mount == 0)
        return DND_OK;
    ent *m = E(s, r->mount);
    r->mount = 0;
    if (m != nullptr)
        m->rider = 0;
    TRY(eff_remove_def(s, rider, s->db->wk.mounted, nullptr));
    r = E(s, rider);
    const point to = nearest_free(s, r, r->pos);
    EMIT(s, MOVED, moved, 0, .who = rider, .from = pub(r->pos), .to = pub(to), .mode = "dismount");
    TRY(relocate(s, rider, to, true));
    if (prone) {
        const apply_args p = {.def = s->db->wk.prone, .source = rider, .no_cast = true};
        TRY(eff_apply(s, rider, &p, nullptr));
    }
    return DND_OK;
}

// --- pathfinding: Dijkstra over cells, using the same cost function as real movement ---------------------------------------------------------
typedef struct heap_node {
    i32 cost;
    u32 cell;
} heap_node;

static void heap_push(heap_node *h, u32 *n, heap_node v)
{
    u32 i = (*n)++;
    while (i > 0 && h[(i - 1) / 2].cost > v.cost) {
        h[i] = h[(i - 1) / 2];
        i = (i - 1) / 2;
    }
    h[i] = v;
}

static heap_node heap_pop(heap_node *h, u32 *n)
{
    const heap_node top = h[0], last = h[--(*n)];
    u32 i = 0;
    for (;;) {
        u32 c = 2 * i + 1;
        if (c >= *n)
            break;
        if (c + 1 < *n && h[c + 1].cost < h[c].cost)
            c++;
        if (h[c].cost >= last.cost)
            break;
        h[i] = h[c];
        i = c;
    }
    h[i] = last;
    return top;
}

// Costs are kept in fractions of a foot so that of two equally long ways the straighter one wins.
constexpr i32 PATH_SCALE = 1'024;

static i32 gap_cells(i32 a, i32 n, i32 b) { return a + n <= b ? b - (a + n) + 1 : b < a ? a - b : 0; }

// Number of vertical steps between two neighbouring cells on a climbing path.
static u32 climb_legs(session *s, const map_rec *m, const ent *e, u32 from, u32 to, u32 start)
{
    const point p = {.x = (i16)(from % m->w), .y = (i16)(from / m->w), .map = e->pos.map};
    const point q = {.x = (i16)(to % m->w), .y = (i16)(to / m->w), .map = e->pos.map};
    const i32 rise = height_at(s, q) - (from == start ? e->pos.z : height_at(s, p));
    return iabs(rise) > 1 ? (u32)iabs(rise) : 0;
}

status find_path(session *s, ent *e, point dest, i32 stop_within, enum move_mode mode, i32 budget,
                 point *out, u32 cap, u32 *n_out, i32 *cost_out)
{
    *n_out = 0;
    *cost_out = 0;
    if (e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE || (dest.map != 0 && dest.map != e->pos.map))
        return DND_OK;
    const map_rec *m = &s->w.hdr->maps[e->pos.map];
    const u32 cells = (u32)m->w * m->h;
    const usize bytes = cells * (sizeof(i32) + 1) + (usize)cells * 8 * sizeof(heap_node);
    u8 *mem = mem_realloc(&s->alloc, nullptr, 0, bytes);
    if (mem == nullptr)
        return DND_E_NOMEM;
    walker w;
    const status opened = walker_open(s, e, &w);
    w.careful = true;
    if (opened != DND_OK) {
        mem_free(&s->alloc, mem, bytes);
        return opened;
    }
    heap_node *heap = (heap_node *)(void *)mem;
    i32 *best = (i32 *)(void *)(mem + (usize)cells * 8 * sizeof(heap_node));
    u8 *from = (u8 *)(best + cells);
    for (u32 i = 0; i < cells; i++)
        best[i] = INT32_MAX;
    const bool fly = mode == MM_FLY, climb = mode == MM_CLIMB;
    const i32 level = fly ? imax(e->pos.z, dest.z) : 0;
    const u32 start = (u32)e->pos.y * m->w + (u32)e->pos.x;
    u32 n = 0, goal = UINT32_MAX;
    best[start] = 0;
    heap_push(heap, &n, (heap_node){0, start});
    static const i8 dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    while (n > 0) {
        const heap_node cur = heap_pop(heap, &n);
        if (cur.cost > best[cur.cell])
            continue;
        const i32 cx = (i32)(cur.cell % m->w), cy = (i32)(cur.cell / m->w);
        point p = {.x = (i16)cx, .y = (i16)cy, .map = e->pos.map};
        p.z = (i16)(cur.cell == start ? e->pos.z : fly ? level : height_at(s, p));
        const i32 away = imax(iabs(p.x - dest.x), iabs(p.y - dest.y)) * STEP;
        const bool near = stop_within == 0 ? away == 0
                                           : imax(gap_cells(p.x, w.n, dest.x),
                                                  gap_cells(p.y, w.n, dest.y)) * STEP <= stop_within;
        if (near && (cur.cell == start || can_stand(s, e, p, false))) {
            goal = cur.cell;
            break;
        }
        for (u32 k = 0; k < 8; k++) {
            point q = {.x = (i16)(cx + dirs[k][0]), .y = (i16)(cy + dirs[k][1]), .map = p.map};
            if (map_cell(&s->w, q.map, q.x, q.y) == nullptr)
                continue;
            q.z = (i16)(fly ? level : height_at(s, q));
            point base = p;
            if (fly && iabs(q.z - base.z) > 1)
                base.z = q.z; // climbing to cruising altitude is charged when moving
            if (!fly && !climb && q.z < base.z - 1)
                continue; // don't walk off ledges
            i32 legs = 0; // straight up or down a cliff
            if (climb && iabs(q.z - p.z) > 1 && k < 4) {
                point side = q.z > p.z ? p : q; // the column next to it
                side.z = (i16)imin(p.z, q.z);
                if (!has_hold(s, e, side))
                    continue;
                const i32 each = w.climbs || w.fast_climb ? STEP : 2 * STEP;
                legs = iabs(q.z - p.z) * each + (q.z < p.z ? each - STEP : 0);
                base.z = q.z;
            }
            const step_info st = step_cost(s, &w, base, q, fly ? MM_FLY : MM_WALK);
            if (!st.ok)
                continue;
            const i32 cost = cur.cost + (st.cost + legs) * PATH_SCALE + (k >= 4); // straight when it's no longer
            const u32 id = (u32)q.y * m->w + (u32)q.x;
            if ((budget >= 0 && cost / PATH_SCALE > budget) || cost >= best[id] || n >= cells * 8 - 1)
                continue;
            best[id] = cost;
            from[id] = (u8)k;
            heap_push(heap, &n, (heap_node){cost, id});
        }
    }
    if (goal != UINT32_MAX) {
        u32 len = 0;
        for (u32 c = goal; c != start; len++) {
            const i8 *d = dirs[from[c]];
            c = (u32)((i32)c - d[1] * (i32)m->w - d[0]);
        }
        u32 rise = 0;
        // Vertical legs for flight: go up first, come down last.
        point up[64];
        if (fly)
            for (i32 z = e->pos.z + 1; z <= level && rise < countof(up); z++)
                up[rise++] = (point){.x = e->pos.x, .y = e->pos.y, .z = (i16)z, .map = e->pos.map};
        for (u32 c = goal; climb && c != start;) { // the legs add points
            const i8 *d = dirs[from[c]];
            const u32 before = (u32)((i32)c - d[1] * (i32)m->w - d[0]);
            len += climb_legs(s, m, e, before, c, start);
            c = before;
        }
        u32 at = rise + len;
        if (at <= cap) {
            for (u32 i = 0; i < rise; i++)
                out[i] = up[i];
            for (u32 c = goal; c != start;) {
                point p = {.x = (i16)(c % m->w), .y = (i16)(c / m->w), .map = e->pos.map};
                p.z = (i16)(fly ? level : height_at(s, p));
                const i8 *d = dirs[from[c]];
                const u32 before = (u32)((i32)c - d[1] * (i32)m->w - d[0]);
                const u32 legs = climb ? climb_legs(s, m, e, before, c, start) : 0;
                const point q = {.x = (i16)(before % m->w), .y = (i16)(before / m->w), .map = e->pos.map};
                const i32 z = before == start ? e->pos.z : height_at(s, q);
                if (legs > 0 && p.z < z) { // step out over the edge, then down
                    for (i32 k = 0; k < (i32)legs; k++) {
                        out[--at] = p;
                        out[at].z = (i16)(p.z + k);
                    }
                    p.z = (i16)z;
                }
                out[--at] = p;
                if (legs > 0 && p.z > z) // up along the wall, then over the edge
                    for (i32 k = 0; k < (i32)legs; k++) {
                        out[--at] = q;
                        out[at].z = (i16)(p.z - k);
                    }
                c = before;
            }
            u32 total = rise + len;
            if (fly) {
                const point over = total > 0 ? out[total - 1] : e->pos;
                for (i32 z = level - 1; z >= imax(dest.z, height_at(s, over)) && total < cap; z--) {
                    out[total] = over;
                    out[total++].z = (i16)z;
                }
            }
            u32 up_wall = 0; // ... and at last up the wall, for those who want to hang there
            for (i32 z = height_at(s, dest) + 1; climb && z <= dest.z && total < cap; z++, up_wall++) {
                out[total] = dest;
                out[total].map = e->pos.map;
                out[total++].z = (i16)z;
            }
            *n_out = total;
            *cost_out = best[goal] / PATH_SCALE + (i32)(total - len - up_wall) * STEP +
                        (i32)up_wall * (w.climbs || w.fast_climb ? STEP : 2 * STEP);
        }
    }
    walker_close(s, &w);
    mem_free(&s->alloc, mem, bytes);
    return DND_OK;
}
