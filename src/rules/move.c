// Movement: Opportunity Attacks, forced movement, falling, teleportation, mounts.
#include "rules/walker.h"

constexpr i32 STEP = 5;

// --- movement left ---------------------------------------------------------------------------------------------------
i32 movement_left(session *s, ent *e, enum move_mode m)
{
    const i32 speed = speed_of(s, e, m);
    return speed <= 0 ? 0 : imax(speed + e->turn.extra_move - e->turn.moved - (e->turn.moved_part > 0), 0);
}

static bool counts_movement(session *s, const ent *e) { return s->w.hdr->combat.active && e->in_combat; }

// Outside combat time doesn't matter, but nobody walks with a Speed of 0. `cost` is in parts of a foot.
static bool can_afford(session *s, ent *e, enum move_mode m, i32 cost)
{
    const i32 speed = speed_of(s, e, m);
    const turn_state *t = &e->turn;
    return speed > 0 &&
           (!counts_movement(s, e) || (speed + t->extra_move - t->moved) * FINE - t->moved_part >= cost);
}

// Adds to a number of feet and the parts of another one that come on top.
static void add_up(i16 *feet, u16 *part, i32 more)
{
    const i32 all = *part + more;
    *feet = (i16)imin(*feet + all / FINE, INT16_MAX);
    *part = (u16)(all % FINE);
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

static dnd_point pub(point p) { return (dnd_point){p.x, p.y, p.z, p.map, 0}; }
static bool same_place(point a, dnd_point b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.map == b.map; }

// --- telling about it ------------------------------------------------------------------------------------------------
// On free maps one moves foot by foot, but whoever follows the events hears of whole stretches: the latest news about a
// creature goes on as long as nothing but movement happens and nobody is asked anything.
static void stretch_begins(session *s)
{
    s->stretch_event = s->events.len + 1;
    s->stretch_decision = s->decision_no;
}
static void stretch_ends(session *s) { s->stretch_event = 0; }

static dnd_event *news_to_continue(session *s, u32 type, ent_id who, point from, def_id cause, const char *mode)
{
    if (s->stretch_event == 0)
        return nullptr;
    for (u32 i = s->events.len; s->stretch_decision == s->decision_no && i >= s->stretch_event; i--) {
        dnd_event *e = &s->events.data[i - 1].ev;
        if (e->type == DND_EV_MOVED) {
            if (e->u.moved.who == who)
                return type == e->type && cause == e->cause && same_place(from, e->u.moved.to) &&
                       sv_is(sv_from(mode), e->u.moved.mode) ? e : nullptr;
        } else if (e->type != DND_EV_PUSHED) {
            break;
        } else if (e->u.pushed.who == who) {
            return type == e->type && cause == e->cause && same_place(from, e->u.pushed.to) ? e : nullptr;
        }
        if (i == s->stretch_event)
            return nullptr;
    }
    stretch_begins(s); // something else has come in between
    return nullptr;
}

static void tell_moved(session *s, ent_id who, point from, point to, i32 cost, const char *mode)
{
    dnd_event *e = news_to_continue(s, DND_EV_MOVED, who, from, 0, mode);
    if (e == nullptr) {
        EMIT(s, MOVED, moved, 0, .who = who, .from = pub(from), .to = pub(to), .cost = cost, .mode = mode);
        return;
    }
    e->u.moved.to = pub(to);
    e->u.moved.cost += cost;
    s->changes++;
}

static void tell_pushed(session *s, ent_id who, point from, point to, def_id cause)
{
    dnd_event *e = news_to_continue(s, DND_EV_PUSHED, who, from, cause, "");
    if (e == nullptr) {
        EMIT(s, PUSHED, pushed, cause, .who = who, .from = pub(from), .to = pub(to));
        return;
    }
    e->u.pushed.to = pub(to);
    s->changes++;
}

// Free maps: just as far behind as whoever holds it can reach.
static point pulled_along(session *s, ent *a, ent *b, i32 range)
{
    const point was = b->pos;
    i32 dx, dy;
    direction_to(GRID_FREE, was, 0, a->pos, &dx, &dy);
    point to = was;
    for (i32 k = imax(distance_ft(s, a, b) - range, 1); distance_ft(s, a, b) > range && k < 1'000; k++) {
        to = ahead(GRID_FREE, was, dx, dy, k);
        to.z = (i16)height_at(s, to);
        if (in_the_air(s, a->pos))
            to.z = (i16)imax(to.z, a->pos.z);
        b->pos = to;
        if (dx == 0 && dy == 0)
            break;
    }
    b->pos = was;
    return to;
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
        const bool roams = grid_of(&s->w, from.map) == GRID_FREE && same_map(a, b);
        point to = roams ? pulled_along(s, a, b, range) : from;
        if (!can_stand(s, b, to, false))
            to = nearest_free(s, b, to);
        tell_pushed(s, f->owner, b->pos, to, f->def);
        TRY(relocate(s, f->owner, to, true));
    }
    return DND_OK;
}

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
    tell_moved(s, e->h.id, e->pos, to, 0, "carried");
    e->pos = to;
}

// Those who follow the events know where everybody is: a change of place that nobody has told about is told here.
// Pushed, hurled, fallen or brought by magic: it is somewhere else without having walked there.
static status hear_of_arrival(session *s, ent_id who, point from)
{
    const ent *e = E(s, who);
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE || same_place(e->pos, pub(from)))
        return DND_OK;
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who}};
    return fire(s, EV_DISPLACED, &a);
}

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
            tell_pushed(s, who, from, to, 0);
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
    return forced && s->shoving == 0 ? hear_of_arrival(s, who, from) : DND_OK;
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

// Free maps: how far somebody has come without turning much; `dir_x` and `dir_y` say where it was heading, in
// hundredths. A slight bend, by no more than a twentieth of a full turn altogether, doesn't break a run.
static void track_run(turn_state *t, const stretch *leg, i32 length)
{
    const i32 dx = leg->to.x - leg->from.x, dy = leg->to.y - leg->from.y;
    if (dx == 0 && dy == 0)
        return; // straight up or down
    const i32 far = (i32)isqrt_up((u64)((i64)dx * dx + (i64)dy * dy)), x = dx * 100 / far, y = dy * 100 / far;
    if (x * t->dir_x + y * t->dir_y < 9'500) {
        t->dir_x = (i8)x;
        t->dir_y = (i8)y;
        t->straight = 0;
        t->straight_part = 0;
    }
    add_up(&t->straight, &t->straight_part, length);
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

// The way along a path, step by step. On free maps its points may be far apart: in between it is a straight line.
typedef struct course {
    const point *path;
    u32 n, at;   // points, and the one it leads to at the moment
    enum grid_kind grid;
    enum move_mode mode;
    bool jump;
    point here;  // where whoever follows it should be by now
    stretch leg; // free maps: the way to that point,
    i32 done;    // how much of it is over,
    bool level;  // and whether it keeps to the ground
} course;

static void take_aim(session *s, course *c) // a new stretch
{
    point to = c->path[c->at];
    const i32 ground = height_at(s, to);
    const bool afloat = c->mode == MM_FLY || (map_info(&s->w, to.map)->underwater && c->mode != MM_BURROW);
    const bool clings = c->mode == MM_CLIMB && (to.z > ground || c->here.z > height_at(s, c->here));
    c->level = !afloat && !clings;
    to.z = (i16)(c->level ? ground : imax(to.z, ground));
    c->leg = stretch_to(c->here, to, c->level);
    stretch_begins(s);
}

static bool next_step(session *s, course *c, point *to, i32 *length)
{
    while (c->at < c->n) {
        if (c->grid != GRID_FREE) {
            *to = c->path[c->at++];
            *length = STEP * FINE;
        } else {
            if (c->done == 0)
                take_aim(s, c);
            if (c->leg.steps == 0) {
                c->at++;
                continue;
            }
            const i32 i = ++c->done, n = c->leg.steps;
            *length = stretch_step(&c->leg, i);
            *to = stretch_at(&c->leg, i);
            if (i == n)
                *to = c->leg.to;
            else if (c->jump) // in an arc that is a quarter as high as it is wide
                to->z = (i16)(imax(c->leg.from.z, c->leg.to.z) + (i64)c->leg.length / FINE * i * (n - i) / (n * n));
            else if (c->level)
                to->z = (i16)height_at(s, *to);
            if (i == n) {
                c->done = 0;
                c->at++;
            }
        }
        if (same_place(c->here, pub(*to)))
            continue;
        c->here = *to;
        return true;
    }
    return false;
}

static bool over_the_abyss(session *s, const ent *e)
{
    const terrain_def *t = terrain_at(s, e->pos);
    return t != nullptr && t->bottomless && !e->flying;
}

static status hear_of_steps(session *s, ent_id who, i32 feet)
{
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who, .walked = feet}};
    return fire(s, EV_MOVED, &a);
}

static status follow(session *s, ent_id who, const point *path, u32 n, enum move_mode mode, bool jump)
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
    const bool in_combat = counts_movement(s, e), roams = grid_of(&s->w, e->pos.map) == GRID_FREE;
    point room = e->pos; // the last place on the way where it could stop
    bool moved = false, unheard = false;
    if (mode == MM_FLY && speed_of(s, e, MM_FLY) == 0)
        return refuse(s, DND_E_NO_MOVEMENT, "no_fly_speed", 0, who, 0);
    if (in_combat && has_flag(s, e, FL_MOVE_OR_ACT) && (e->turn.action_used || e->turn.bonus_used))
        return refuse(s, DND_E_NO_MOVEMENT, "may_only_move_or_act", 0, who, 0);
    course c = {.path = path, .n = n, .grid = grid_of(&s->w, e->pos.map), .mode = mode, .jump = jump, .here = e->pos};
    i16 feet = 0; // what the way has cost so far, in the same measure as what counts against its Speed
    u16 part = in_combat ? e->turn.moved_part : 0;
    for (u32 i = 0;; i++) {
        e = E(s, who);
        if (e == nullptr || e->dead)
            break; // something on the way stopped the creature
        const point from = e->pos;
        if (e->carrier != 0 || !same_place(c.here, pub(from)))
            break; // ... or took it elsewhere
        point to;
        i32 length;
        if (!next_step(s, &c, &to, &length))
            break;
        const i32 no = (i32)c.at - (c.done == 0); // the point it leads to
        const bool fly = mode == MM_FLY, climb = mode == MM_CLIMB;
        point take_off = jump && roams ? to : from; // a leap may end far below
        take_off.z = jump ? to.z : from.z;
        step_info st;
        TRY(step_price(s, e, take_off, to, fly || jump ? MM_FLY : climb ? MM_CLIMB : MM_WALK, length, &st));
        if (climb && to.z > height_at(s, to) && !has_hold(s, e, to))
            return refuse(s, DND_E_BLOCKED, "nothing_to_climb", 0, who, no);
        if (!st.ok)
            return refuse(s, DND_E_BLOCKED, "path_blocked", 0, who, no);
        const enum move_mode pay = mode == MM_BURROW ? MM_BURROW : jump ? MM_WALK : st.mode;
        const i32 cost = jump ? length : st.cost;
        if (!can_afford(s, e, pay, cost)) {
            if (i == 0 && (roams || no == 0))
                return refuse(s, DND_E_NO_MOVEMENT, speed_of(s, e, pay) == 0 ? "speed_is_zero"
                              : "not_enough_movement", 0,
                              who, ceil_div(cost, FINE));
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
            add_up(&e->turn.moved, &e->turn.moved_part, cost);
        if (roams)
            track_run(&e->turn, &c.leg, length);
        else
            track_straight(&e->turn, c.grid, from, to);
        e->flying = fly;
        e->climbing = climb && to.z > height_at(s, to);
        turn_toward(s, who, to);
        const i32 before = feet;
        add_up(&feet, &part, cost);
        tell_moved(s, who, from, to, feet - before, jump ? "jump" : names[pay]);
        moved = true;
        TRY(relocate(s, who, to, false));
        TRY(drag_grappled(s, who, from));
        // Scripts hear of every 5 feet, wherever these end.
        e = E(s, who);
        const i32 since = !roams ? length : e != nullptr ? e->turn.stride + length : 0;
        unheard = since < STEP * FINE;
        if (roams && e != nullptr)
            e->turn.stride = (u16)(unheard ? since : since % FINE);
        if (!unheard)
            TRY(hear_of_steps(s, who, since / FINE));
        e = E(s, who);
        if (e != nullptr && !jump && over_the_abyss(s, e))
            break; // that was one step too many
        if (e != nullptr && e->carrier == 0 && can_stand(s, e, e->pos, false))
            room = e->pos;
    }
    e = E(s, who);
    if (unheard && e != nullptr && !e->dead) { // and of the rest
        const i32 since = e->turn.stride;
        e->turn.stride = (u16)(since % FINE);
        TRY(hear_of_steps(s, who, since / FINE));
        e = E(s, who);
    }
    if (e == nullptr || e->dead)
        return DND_OK;
    // Nobody may choose to end a move in another creature's space; whoever is stopped there stays there.
    const bool held = speed_of(s, e, e->flying ? MM_FLY : MM_WALK) == 0;
    if (!held && e->carrier == 0 && e->pos.map != MAP_ELSEWHERE && !can_stand(s, e, e->pos, false)) {
        const point to = can_stand(s, e, room, false) ? room : nearest_free(s, e, e->pos);
        EMIT(s, MOVED, moved, 0, .who = who, .from = pub(e->pos), .to = pub(to), .mode = names[mode]);
        TRY(relocate(s, who, to, true));
    }
    stretch_ends(s);
    e = E(s, who);
    if (e->flying && e->pos.z <= height_at(s, e->pos))
        e->flying = false;
    TRY(settle(s, who));
    if (!moved || E(s, who) == nullptr)
        return DND_OK;
    fire_args a = {.role = {who}, .ctx = {.s = s, .mover = who}};
    return fire(s, EV_MOVE_END, &a);
}

status move_along(session *s, ent_id who, const point *path, u32 n, enum move_mode mode, bool jump)
{
    const status st = follow(s, who, path, n, mode, jump);
    stretch_ends(s);
    return st;
}

status move_to(session *s, ent_id who, point dest, enum move_mode mode)
{
    point path[256];
    u32 n = 0;
    i32 cost = 0;
    ent *e = E(s, who);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, who, 0);
    TRY(find_path(s, e, (goal){.at = dest}, &mode, -1, path, countof(path), &n, &cost));
    if (n == 0)
        return refuse(s, DND_E_BLOCKED, "no_path", 0, who, 0);
    return move_along(s, who, path, n, mode, false);
}

void turn_toward(session *s, ent_id who, point p)
{
    ent *e = E(s, who);
    if (e != nullptr && e->pos.map == p.map && p.map != 0 && (e->pos.x != p.x || e->pos.y != p.y))
        e->facing = (u16)angle_between(grid_of(&s->w, p.map), e->pos, p);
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

// Free maps: foot by foot in just that direction. The ground may slope, but whatever rises more steeply than one would
// slide up stops the creature; past an edge it sails on for up to 5 feet before it falls, over a crack but not a gorge.
static status shove_freely(session *s, ent_id who, point from, i32 feet, bool toward)
{
    constexpr i32 BUMP = 2;
    ent *e = E(s, who);
    point start = e->pos, to = start;
    bool over = in_the_air(s, start);
    for (i32 i = 0, gone = 0, sailed = 0; i < feet; i++) {
        e = E(s, who);
        if (toward && cells_apart(GRID_FREE, from, e->pos) <= 1)
            break;
        if (e->pos.x != to.x || e->pos.y != to.y) {
            start = e->pos;
            gone = 0;
        }
        i32 dx, dy;
        direction_to(GRID_FREE, from, 0, start, &dx, &dy);
        if (dx == 0 && dy == 0)
            dx = 1; // the same place: pick a direction
        to = ahead(GRID_FREE, start, toward ? -dx : dx, toward ? -dy : dy, ++gone);
        const i32 ground = height_at(s, to);
        if (ground > e->pos.z + BUMP)
            break;
        const terrain_def *t = terrain_at(s, to);
        const bool deep = ground < e->pos.z - LEDGE || (t != nullptr && t->bottomless);
        over = !e->flying && deep ? true : over && ground < e->pos.z;
        sailed = over ? sailed + 1 : 0;
        if (sailed > STEP)
            break;
        to.z = (i16)(over || e->flying ? imax(e->pos.z, ground) : ground);
        if (same_place(e->pos, pub(to)))
            continue;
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
    }
    return DND_OK;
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
    const point before = e->pos;
    if (g == GRID_FREE) {
        stretch_begins(s);
        const status st = shove_freely(s, who, from, feet, toward);
        stretch_ends(s);
        TRY(st);
        TRY(hear_of_arrival(s, who, before));
        return settle(s, who);
    }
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
        if (!e->flying && (e->pos.z > height_at(s, e->pos) || over_the_abyss(s, e)))
            break; // over the edge
    }
    TRY(hear_of_arrival(s, who, before));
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
        bool lost = false;
        e->flying = e->climbing = false;
        return lost_in_the_depths(s, who, &lost);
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
    const i32 feet = (e->pos.z - ground) * cell_ft(grid_of(&s->w, e->pos.map));
    e->flying = false;
    point to = e->pos;
    to.z = (i16)ground;
    if (!can_stand(s, e, to, false))
        to = nearest_free(s, e, to);
    EMIT(s, MOVED, moved, 0, .who = who, .from = pub(e->pos), .to = pub(to), .mode = "fall");
    bool lost = false;
    TRY(lost_in_the_depths(s, who, &lost));
    if (lost)
        return DND_OK;
    TRY(relocate(s, who, to, true));
    return fall(s, who, feet);
}

// Nobody comes back from a chasm without a bottom, dead or alive.
status lost_in_the_depths(session *s, ent_id who, bool *lost)
{
    ent *e = E(s, who);
    const terrain_def *t = e != nullptr ? terrain_at(s, e->pos) : nullptr;
    *lost = t != nullptr && t->bottomless && !e->flying && e->carrier == 0;
    if (!*lost)
        return DND_OK;
    note(s, who, "lost_in_the_depths", 0, 0);
    TRY(kill_entity(s, who, 0, 0));
    e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    e->no_body = e->dead;
    return relocate(s, who, (point){.map = MAP_ELSEWHERE}, true);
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
