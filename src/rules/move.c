// Movement: Opportunity Attacks, forced movement, falling, teleportation, mounts.
#include "engine/session.h"

constexpr i32 STEP = 5;

// --- movement left ---------------------------------------------------------------------------------------------------
i32 movement_left(session *s, ent *e, enum move_mode m)
{
    const i32 speed = speed_of(s, e, m);
    return speed <= 0 ? 0 : imax(speed + e->turn.extra_move - e->turn.moved, 0);
}

static bool counts_movement(session *s, const ent *e) { return s->w.hdr->combat.active && e->in_combat; }

// Outside combat time doesn't matter, but nobody walks with a Speed of 0.
static bool can_afford(session *s, ent *e, enum move_mode m, i32 cost)
{
    return counts_movement(s, e) ? movement_left(s, e, m) >= cost : speed_of(s, e, m) > 0;
}

// --- grapples --------------------------------------------------------------------------------------------------------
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

// --- opportunity attacks ---------------------------------------------------------------------------------------------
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
        if (point_distance(s, src->pos, to) < point_distance(s, src->pos, e->pos))
            return true;
    }
    return false;
}

// How many sixths of a circle lie between two of the ways to go on hexagons, numbered from 1. Straight up or down is 7.
static i32 turns_between(i32 a, i32 b)
{
    const i32 d = iabs(a - b);
    return a == b ? 0 : a == 7 || b == 7 ? 3 : imin(d, 6 - d);
}

static void track_straight(turn_state *t, enum grid_kind g, point from, point to)
{
    if (g != GRID_SQUARE) {
        // Between two of the six ways lies another straight one, along which every second step turns by a sixth and
        // back. `dir_x` is the way of the last step and `dir_y` that of the one before, from 1.
        const i32 way = from.x == to.x && from.y == to.y ? 7 : side_crossed(g, from, to) + 1;
        const bool goes_on = t->straight >= 2 * STEP && way == t->dir_y;
        const bool second = t->straight >= STEP && t->dir_x > 0 && turns_between(way, t->dir_x) <= 1;
        t->straight = (i16)(goes_on ? t->straight + STEP : second ? 2 * STEP : STEP);
        t->dir_y = t->dir_x;
        t->dir_x = (i8)way;
        return;
    }
    const i32 dx = to.x - from.x, dy = to.y - from.y;
    if (t->dir_x == dx && t->dir_y == dy) {
        t->straight += STEP;
    } else {
        t->dir_x = (i8)dx;
        t->dir_y = (i8)dy;
        t->straight = STEP;
    }
}

status move_along(session *s, ent_id who, const point *path, u32 n, enum move_mode mode, bool jump)
{
    static const char *const names[] = {"walk", "climb", "swim", "fly", "burrow"};
    ent *e = E(s, who);
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE)
        return refuse(s, DND_E_TARGET, "not_on_a_map", 0, who, 0);
    if (e->dead || has_flag(s, e, FL_CANT_MOVE_WILLINGLY))
        return refuse(s, DND_E_INCAPACITATED, "cannot_move", 0, who, 0);
    if (e->carrier != 0) // it goes where its victim or its captor goes
        return refuse(s, DND_E_STATE, "attached_to_somebody", 0, e->carrier, 0);
    if (!jump && n > 0) {
        u32 high = n - 1; // a way through the air can only be flown
        for (u32 i = 0; i < n; i++)
            if (in_the_air(s, path[i]))
                high = i;
        mode = way_to(s, e, path[high], mode);
    }
    const bool in_combat = counts_movement(s, e);
    point room = e->pos; // the last place on the way where it could stop
    bool moved = false;
    if (mode == MM_FLY && speed_of(s, e, MM_FLY) == 0)
        return refuse(s, DND_E_NO_MOVEMENT, "no_fly_speed", 0, who, 0);
    if (in_combat && has_flag(s, e, FL_MOVE_OR_ACT) && (e->turn.action_used || e->turn.bonus_used))
        return refuse(s, DND_E_NO_MOVEMENT, "may_only_move_or_act", 0, who, 0);
    for (u32 i = 0; i < n; i++) {
        e = E(s, who);
        if (e == nullptr || e->dead)
            break; // something on the way stopped the creature
        const point from = e->pos;
        point to = path[i];
        if (e->carrier != 0 || (i > 0 && !same_place(from, pub(path[i - 1]))))
            break; // ... or took it elsewhere
        if (to.x == from.x && to.y == from.y && to.z == from.z)
            continue;
        const bool fly = mode == MM_FLY, climb = mode == MM_CLIMB;
        step_info st;
        TRY(step_price(s, e, from, to, fly || jump ? MM_FLY : climb ? MM_CLIMB : MM_WALK, &st));
        if (climb && to.z > height_at(s, to) && !has_hold(s, e, to))
            return refuse(s, DND_E_BLOCKED, "nothing_to_climb", 0, who, (i32)i);
        if (!st.ok)
            return refuse(s, DND_E_BLOCKED, "path_blocked", 0, who, (i32)i);
        const enum move_mode pay = mode == MM_BURROW ? MM_BURROW : jump ? MM_WALK : st.mode;
        const i32 cost = jump ? STEP : st.cost;
        if (!can_afford(s, e, pay, cost)) {
            if (i == 0)
                return refuse(s, DND_E_NO_MOVEMENT, speed_of(s, e, pay) == 0 ? "speed_is_zero"
                              : "not_enough_movement", 0,
                              who, cost);
            break;
        }
        if (approaches_fear(s, e, to))
            return refuse(s, DND_E_BLOCKED, "frightened_of_going_closer", 0, who, 0);
        if (fly && !e->flying) { // takes off, and needn't fear those it flies away from if it has the knack
            e->flying = true;
            mark_dirty(s, e);
        }
        TRY(provoke(s, who, to));
        e = E(s, who);
        if (e == nullptr || e->dead || !can_afford(s, e, pay, cost))
            break;
        if (in_combat)
            e->turn.moved = (i16)(e->turn.moved + cost);
        track_straight(&e->turn, grid_of(&s->w, to.map), from, to);
        e->flying = fly;
        e->climbing = climb && to.z > height_at(s, to);
        EMIT(s, MOVED, moved, 0, .who = who, .from = pub(from), .to = pub(to), .cost = cost,
             .mode = jump ? "jump" : names[pay]);
        moved = true;
        TRY(relocate(s, who, to, false));
        TRY(drag_grappled(s, who, from));
        fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who}};
        TRY(fire(s, EV_MOVED, &a));
        e = E(s, who);
        if (e != nullptr && e->carrier == 0 && can_stand(s, e, e->pos, false))
            room = e->pos;
    }
    e = E(s, who);
    if (e == nullptr || e->dead)
        return DND_OK;
    // Nobody may choose to end a move in another creature's space; whoever is stopped there stays there.
    const bool held = speed_of(s, e, e->flying ? MM_FLY : MM_WALK) == 0;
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
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who}};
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
    TRY(find_path(s, e, dest, 0, &mode, -1, path, countof(path), &n, &cost));
    if (n == 0)
        return refuse(s, DND_E_BLOCKED, "no_path", 0, who, 0);
    return move_along(s, who, path, n, mode, false);
}

// --- forced movement -------------------------------------------------------------------------------------------------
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

// The way straight away from a place; on squares one of eight.
static void away_from(enum grid_kind g, point from, point p, i32 *dx, i32 *dy)
{
    direction_to(g, from, 1, p, dx, dy);
    if (g == GRID_SQUARE && iabs(*dx) >= 2 * iabs(*dy))
        *dy = 0;
    else if (g == GRID_SQUARE && iabs(*dy) >= 2 * iabs(*dx))
        *dx = 0;
    if (*dx == 0 && *dy == 0)
        *dx = 1; // the same space: pick a direction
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
    const enum grid_kind g = grid_of(&s->w, from.map);
    point start = e->pos, to = start; // where its way begins, where it has got
    for (i32 i = 0, gone = 0; i < feet / STEP; i++) {
        e = E(s, who);
        if (toward && cells_apart(g, from, e->pos) <= 1)
            break;
        if (g == GRID_SQUARE || e->pos.x != to.x || e->pos.y != to.y) { // on squares every step is aimed anew
            start = e->pos;
            gone = 0;
        }
        i32 dx, dy;
        away_from(g, from, start, &dx, &dy);
        to = ahead(g, start, toward ? -dx : dx, toward ? -dy : dy, ++gone);
        to.z = e->pos.z;
        const i32 ground = height_at(s, to);
        if (ground == to.z + 1)
            break; // a ledge stops the creature
        if (!can_stand(s, e, to, false) || cuts_corner(s, e, to))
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

// --- falling ---------------------------------------------------------------------------------------------------------
status settle(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE || e->mount != 0 || e->carrier != 0)
        return DND_OK;
    const i32 ground = height_at(s, e->pos);
    if (!in_the_air(s, e->pos)) {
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
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who, .fallen = feet, .cancel = &safe}};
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

// --- mounts ----------------------------------------------------------------------------------------------------------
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
