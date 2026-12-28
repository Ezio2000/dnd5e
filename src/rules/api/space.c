// Script functions: movement, zones, summons and shapes.
#include "rules/api/api.h"

// --- movement ---------------------------------------------------------------------------------------------------------------------------
static point origin_of(rctx *c, i64 id)
{
    const ent *e = who(c, id != 0 ? id : dealer_of(c));
    const zone *z = zone_get(&c->s->w, c->zone);
    if (id == 0 && z != nullptr && c->eff == 0)
        return z->pos;
    if (id == 0 && own_use(c) != nullptr && own_use(c)->has_point && own_use(c)->act->tgt.kind == TGT_AREA &&
        !own_use(c)->act->tgt.area.from_self)
        return own_use(c)->point;
    return e != nullptr ? e->pos : (point){};
}
FN(push) { return push_entity(c->s, (ent_id)a[0], origin_of(c, a[2]), (i32)a[1], false); }
FN(pull) { return push_entity(c->s, (ent_id)a[0], origin_of(c, a[2]), (i32)a[1], true); }
FN(teleport_) { return teleport(c->s, (ent_id)a[0], point_unpack(a[1])); }
FN(bring_along) // the creature moves with the actor without provoking
{
    ent *e = who(c, c->self), *t = who(c, a[0]);
    if (e == nullptr || t == nullptr || e->pos.map == 0 || distance_ft(c->s, e, t) <= 5)
        return DND_OK;
    const point from = t->pos, to = nearest_free(c->s, t, e->pos);
    EMIT(c->s, MOVED, moved, cause_of(c), .who = t->h.id, .from = {from.x, from.y, from.z, from.map, 0},
         .to = {to.x, to.y, to.z, to.map, 0}, .mode = "along");
    return relocate(c->s, t->h.id, to, true);
}
FN(teleport_near)
{
    ent *e = who(c, a[0]), *o = who(c, a[1]);
    return e != nullptr && o != nullptr ? teleport(c->s, (ent_id)a[0], nearest_free(c->s, e, o->pos)) : DND_OK;
}
FN(swap_places)
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    if (x == nullptr || y == nullptr)
        return DND_OK;
    const point p = x->pos, q = y->pos;
    y->pos.map = MAP_ELSEWHERE; // makes room without anybody noticing
    TRY(teleport(c->s, (ent_id)a[0], q));
    x = who(c, a[0]);
    y = who(c, a[1]);
    if (y == nullptr)
        return DND_OK;
    y->pos = q;
    const bool moved = x == nullptr || x->pos.x != p.x || x->pos.y != p.y || x->pos.map != p.map;
    return moved ? teleport(c->s, (ent_id)a[1], p) : DND_OK;
}
FN(vanish) // off to another plane; come_back() returns the creature
{
    ent *e = who(c, a[0]);
    effect *f = eff_get(&c->s->w, c->eff);
    if (e == nullptr || e->pos.map == MAP_ELSEWHERE)
        return DND_OK;
    if (f != nullptr)
        f->vars[EFFECT_VARS - 1] = point_pack(e->pos);
    return relocate(c->s, (ent_id)a[0], (point){.map = MAP_ELSEWHERE}, true);
}
FN(come_back)
{
    ent *e = who(c, a[0]);
    const effect *f = eff_get(&c->s->w, c->eff);
    if (e == nullptr || e->pos.map != MAP_ELSEWHERE || f == nullptr)
        return DND_OK;
    return relocate(c->s, (ent_id)a[0], nearest_free(c->s, e, point_unpack(f->vars[EFFECT_VARS - 1])), true);
}
FN(add_movement)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.extra_move = (i16)(e->turn.extra_move + a[1]);
    return DND_OK;
}
// Movement a creature is made to perform: on its own turn it uses up what it has left, at any other
// time it is free but no longer than its Speed.
typedef struct stride {
    ent_id who;
    enum move_mode gait; // legs, or whatever keeps it in the air or the water right now
    bool own;
    i16 moved, extra;
} stride;

static i32 begin_stride(session *s, ent *e, i32 most, stride *k)
{
    *k = (stride){.who = e->h.id, .gait = way_to(s, e, e->pos, MM_ANY), .moved = e->turn.moved,
                  .own = e->in_combat && is_turn_of(s, e->h.id), .extra = e->turn.extra_move};
    const enum move_mode pays = k->gait == MM_SWIM && speed_of(s, e, MM_SWIM) == 0 ? MM_WALK : k->gait;
    const i32 feet = k->own ? movement_left(s, e, pays) : speed_of(s, e, pays);
    if (!k->own) {
        e->turn.moved = 0;
        e->turn.extra_move = 0;
    }
    return most > 0 ? imin(most, feet) : feet;
}

static void end_stride(session *s, const stride *k)
{
    ent *e = E(s, k->who);
    if (e != nullptr && !k->own) {
        e->turn.moved = k->moved;
        e->turn.extra_move = k->extra;
    }
}

// On foot one keeps to the ground, otherwise to the height one is at.
static i16 next_height(session *s, const stride *k, point p)
{
    const i32 ground = height_at(s, p);
    return (i16)(k->gait == MM_WALK ? ground : imax(p.z, ground));
}

static bool fatal(status st) { return st != DND_OK && !is_refusal(st); }

static bool on_grid(const ent *e) { return e != nullptr && e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE; }

FN(walk_to) // moves with the creature's own legs, provoking as usual: Command, Dissonant Whispers...
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (!on_grid(e))
        return DND_OK;
    point path[128];
    u32 n = 0;
    i32 cost = 0;
    stride k;
    const i32 feet = begin_stride(s, e, (i32)a[2], &k);
    status st = find_path(s, e, point_unpack(a[1]), 5, &k.gait, -1, path, countof(path), &n, &cost);
    if (st == DND_OK && n > 0 && feet >= 5)
        st = move_along(s, k.who, path, umin(n, (u32)(feet / 5)), k.gait, false);
    end_stride(s, &k);
    return fatal(st) ? st : DND_OK;
}
FN(flee) // runs as far from a creature as its movement allows
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    const ent *o = who(c, a[1]);
    if (!on_grid(e) || o == nullptr || !same_map(e, o))
        return DND_OK;
    stride k;
    const i32 steps = begin_stride(s, e, 0, &k) / 5;
    status st = DND_OK;
    for (i32 i = 0; i < steps && st == DND_OK; i++) {
        e = who(c, a[0]);
        o = who(c, a[1]);
        if (e == nullptr || e->dead || o == nullptr || !same_map(e, o))
            break;
        point best = e->pos;
        i32 score = point_distance(e->pos, o->pos) * 100 + iabs(e->pos.x - o->pos.x) + iabs(e->pos.y - o->pos.y);
        for (i32 d = 0; d < 9; d++) {
            point p = e->pos;
            p.x = (i16)(p.x + d % 3 - 1);
            p.y = (i16)(p.y + d / 3 - 1);
            p.z = next_height(s, &k, p);
            const i32 v = point_distance(p, o->pos) * 100 + iabs(p.x - o->pos.x) + iabs(p.y - o->pos.y);
            if (v > score && can_stand(s, e, p, false)) {
                score = v;
                best = p;
            }
        }
        if (best.x == e->pos.x && best.y == e->pos.y)
            break;
        st = move_along(s, k.who, &best, 1, k.gait, false);
    }
    end_stride(s, &k);
    return fatal(st) ? st : DND_OK;
}
static const i8 COMPASS[8][2] = {{0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};

FN(drive) // walks in a compass direction as far as it can
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (!on_grid(e))
        return DND_OK;
    stride k;
    const i32 steps = begin_stride(s, e, 0, &k) / 5;
    status st = DND_OK;
    for (i32 i = 0; i < steps && st == DND_OK; i++) {
        e = who(c, a[0]);
        if (e == nullptr || e->dead)
            break;
        point p = e->pos;
        p.x = (i16)(p.x + COMPASS[a[1] & 7][0]);
        p.y = (i16)(p.y + COMPASS[a[1] & 7][1]);
        p.z = next_height(s, &k, p);
        if (!can_stand(s, e, p, false))
            break;
        st = move_along(s, k.who, &p, 1, k.gait, false);
    }
    end_stride(s, &k);
    return fatal(st) ? st : DND_OK;
}
FN(leap_to) // through the air in a straight line; the movement has been paid for
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    const point to = point_unpack(a[1]);
    if (!on_grid(e) || to.map != e->pos.map)
        return DND_OK;
    point path[128];
    u32 n = 0;
    const i32 steps = imax(iabs(to.x - e->pos.x), iabs(to.y - e->pos.y));
    for (i32 i = 1; i <= steps && n < countof(path); i++) {
        point p = e->pos;
        p.x = (i16)(e->pos.x + (to.x - e->pos.x) * i / steps);
        p.y = (i16)(e->pos.y + (to.y - e->pos.y) * i / steps);
        p.z = (i16)(i == steps ? height_at(s, p) : imax(p.z, height_at(s, p)));
        path[n++] = p;
    }
    const ent_id id = e->h.id;
    const i16 moved = e->turn.moved, extra = e->turn.extra_move;
    e->turn.moved = 0;
    e->turn.extra_move = 1'000;
    const status st = n > 0 ? move_along(s, id, path, n, MM_WALK, true) : DND_OK;
    e = E(s, id);
    if (e != nullptr) {
        e->turn.moved = moved;
        e->turn.extra_move = extra;
    }
    return st;
}
FN(make_way) // out of the actor's space to the nearest free one within some feet of it; false if there is none
{
    session *s = c->s;
    ent *e = who(c, a[0]), *by = who(c, actor_of(c));
    if (!on_grid(e) || !on_grid(by)) {
        *ret = true;
        return DND_OK;
    }
    const point from = e->pos, to = nearest_free(s, e, from);
    e->pos = to;
    const i32 feet = distance_ft(s, by, e);
    e->pos = from;
    *ret = feet <= a[1];
    if (*ret == 0 || (to.x == from.x && to.y == from.y && to.z == from.z))
        return DND_OK;
    EMIT(s, PUSHED, pushed, cause_of(c), .who = e->h.id, .from = {from.x, from.y, from.z, from.map, 0},
         .to = {to.x, to.y, to.z, to.map, 0});
    return relocate(s, (ent_id)a[0], to, true);
}
FN(hurl_to) // carried to a point by force, even into the air
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    point to = point_unpack(a[1]);
    if (!on_grid(e) || to.map != e->pos.map || has_flag(s, e, FL_CANT_BE_MOVED))
        return DND_OK;
    to.z = (i16)imax(to.z, height_at(s, to));
    if (!can_stand(s, e, to, a[2] != 0))
        to = nearest_free(s, e, to);
    if (to.x == e->pos.x && to.y == e->pos.y && to.z == e->pos.z)
        return DND_OK;
    EMIT(s, PUSHED, pushed, cause_of(c), .who = e->h.id, .from = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0},
         .to = {to.x, to.y, to.z, to.map, 0});
    e->flying = in_the_air(s, to);
    TRY(relocate(s, (ent_id)a[0], to, true));
    e = who(c, a[0]);
    if (e != nullptr && e->kind == ENT_OBJECT)
        e->flying = false;
    return settle(s, (ent_id)a[0]);
}
FN(lift) // straight up, or down to the ground at most; whether it stays there is up to its effects
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (!on_grid(e) || has_flag(s, e, FL_CANT_BE_MOVED))
        return DND_OK;
    const i32 ground = height_at(s, e->pos);
    point to = e->pos;
    to.z = (i16)imax(iclamp(e->pos.z + (i32)a[1] / 5, -1'000, 1'000), ground);
    e->flying = in_the_air(s, to);
    return to.z != e->pos.z ? relocate(s, (ent_id)a[0], to, true) : DND_OK;
}
FN(carry_) { return carry(c->s, (ent_id)a[0], (ent_id)a[1]); }
FN(set_down_) { return set_down(c->s, (ent_id)a[0]); }
// One straight line after the other for as long as the feet last or until the actor stays where it is: this is how
// creatures are run over.
static status run_lines(rctx *c, ent_id id, i32 feet, enum move_mode mode)
{
    session *s = c->s;
    for (i32 left = feet; left >= 5;) {
        ent *e = E(s, id);
        if (!on_grid(e) || has_flag(s, e, FL_CANT_ACT))
            return DND_OK;
        const point from = e->pos;
        const dnd_decision q = {.kind = DND_DECIDE_POINT, .entity = id, .prompt = "run_to", .def = cause_of(c),
                                .origin = {from.x, from.y, from.z, from.map, 0}, .range = left};
        i64 v[4] = {};
        u32 n = 0;
        TRY(ask(s, &q, v, 4, &n));
        const point to = answer_point(s, &q, v, n);
        point path[128];
        const i32 steps = imin(imax(iabs(to.x - from.x), iabs(to.y - from.y)), countof(path));
        if (steps == 0)
            return DND_OK;
        for (i32 i = 1; i <= steps; i++) {
            point *p = &path[i - 1];
            *p = from;
            p->x = (i16)(from.x + (to.x - from.x) * i / steps);
            p->y = (i16)(from.y + (to.y - from.y) * i / steps);
            p->z = (i16)(mode == MM_FLY || mode == MM_SWIM ? imax(from.z, height_at(s, *p)) : height_at(s, *p));
        }
        e = E(s, id);
        const i16 moved = e->turn.moved, extra = e->turn.extra_move;
        e->turn.moved = 0;
        e->turn.extra_move = (i16)(left - speed_of(s, e, mode));
        const u32 cells = umin((u32)steps, (u32)left / 5);
        const status st = move_along(s, id, path, cells, mode, false);
        e = E(s, id);
        if (e == nullptr)
            return fatal(st) ? st : DND_OK;
        left -= imax(e->turn.moved, 5 * (i32)cells);
        e->turn.moved = moved;
        e->turn.extra_move = extra;
        if (fatal(st) || st != DND_OK || (e->pos.x == from.x && e->pos.y == from.y))
            return fatal(st) ? st : DND_OK; // no way through
    }
    return DND_OK;
}

FN(reposition) // moves the actor to a point of its choice within some feet, outside its normal movement
{
    session *s = c->s;
    const ent_id id = actor_of(c);
    ent *e = E(s, id);
    if (!on_grid(e) || a[0] < 5 || has_flag(s, e, FL_CANT_ACT))
        return DND_OK;
    const i32 feet = imin((i32)a[0], 500);
    if (a[3] != 0) {
        eff_id calm = 0;
        if (a[1] != 0)
            TRY(eff_apply(s, id, &(apply_args){.def = db_find(s->db, K_EFFECT, "disengage.disengaged"), .source = id,
                                               .no_cast = true}, &calm));
        TRY(run_lines(c, id, feet, way_to(s, e, e->pos, a[2] == MM_WALK ? MM_ANY : (enum move_mode)a[2])));
        return calm != 0 ? eff_remove(s, calm) : DND_OK;
    }
    const dnd_decision q = {.kind = DND_DECIDE_POINT, .entity = id, .prompt = "move_to", .def = cause_of(c),
                            .origin = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0}, .range = feet};
    i64 v[4] = {};
    u32 n = 0, steps = 0;
    TRY(ask(s, &q, v, 4, &n));
    enum move_mode mode = a[2] == MM_WALK ? MM_ANY : (enum move_mode)a[2];
    point path[128], to = answer_point(s, &q, v, n);
    i32 cost = 0;
    if (n < 3)
        to.z = usual_level(s, e, to);
    TRY(find_path(s, e, to, 0, &mode, feet, path, countof(path), &steps, &cost));
    if (steps == 0)
        return DND_OK;
    eff_id calm = 0; // no Opportunity Attacks
    if (a[1] != 0)
        TRY(eff_apply(s, id, &(apply_args){.def = db_find(s->db, K_EFFECT, "disengage.disengaged"), .source = id,
                                           .no_cast = true}, &calm));
    e = E(s, id);
    const i16 moved = e->turn.moved, extra = e->turn.extra_move;
    e->turn.moved = 0;
    e->turn.extra_move = (i16)(feet + 5); // whatever its Speed, the whole way is allowed
    const status st = move_along(s, id, path, steps, mode, false);
    e = E(s, id);
    if (e != nullptr) {
        e->turn.moved = moved;
        e->turn.extra_move = extra;
    }
    if (fatal(st))
        return st;
    return calm != 0 ? eff_remove(s, calm) : DND_OK;
}
FN(pull_toward) { return push_entity(c->s, (ent_id)a[0], point_unpack(a[1]), (i32)a[2], true); }
FN(send_away) // leaves the scene for another place or plane; the game master may place it again
{
    session *s = c->s;
    bool ok = false;
    TRY(may_teleport(s, (ent_id)a[0], (point){.map = MAP_ELSEWHERE}, &ok));
    if (!ok || kept_out(c, a[0]))
        return DND_OK;
    note(s, (ent_id)a[0], "leaves_the_scene", cause_of(c), 0);
    TRY(relocate(s, (ent_id)a[0], (point){.map = MAP_ELSEWHERE}, true));
    return leave_combat(s, (ent_id)a[0]);
}
FN(place) // brings a creature from elsewhere to a point
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (e == nullptr || e->pos.map != MAP_ELSEWHERE)
        return DND_OK;
    TRY(relocate(s, (ent_id)a[0], nearest_free(s, e, point_unpack(a[1])), true));
    return s->w.hdr->combat.active ? join_combat(s, (ent_id)a[0]) : DND_OK;
}
FN(fall_) { return fall(c->s, (ent_id)a[0], (i32)a[1]); }
FN(charged) // feet moved straight ahead right before this moment
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? e->turn.straight : 0;
    return DND_OK;
}

// --- zones, summons, shapes ----------------------------------------------------------------------------------------------------------------
FN(create_zone)
{
    session *s = c->s;
    use_ctx *u = own_use(c);
    const effect *f = eff_get(&s->w, c->eff);
    const ent *e = who(c, dealer_of(c));
    const zone *from = u == nullptr && f == nullptr ? zone_get(&s->w, c->zone) : nullptr;
    zone_args z = {.def = (def_id)a[0], .use = u, .by = u == nullptr ? f : nullptr, .by_zone = from, .seconds = a[2],
                   .until = a[3], .host = (ent_id)a[4], .size = (i32)a[5], .source = dealer_of(c), .var = a[7]};
    if (a[1] != 0)
        z.at = point_unpack(a[1]);
    else if (u != nullptr && u->has_point)
        z.at = u->point;
    else if (e != nullptr)
        z.at = e->pos;
    const area_spec *area = &db_zone(s->db, z.def)->area;
    if (u != nullptr && u->has_point && area->shape == AREA_WALL && a[6] == 0) {
        i32 size = 0, width = 0;
        TRY(num_eval(c, area->size, &size));
        TRY(num_eval(c, area->width, &width));
        TRY(ask_wall_direction(s, u, cause_of(c), size, width));
    }
    if (u != nullptr && u->has_dir) {
        z.dir_x = u->dir_x;
        z.dir_y = u->dir_y;
    }
    const zone *like = zone_get(&s->w, (zone_id)a[6]);
    if (like != nullptr) {
        z.dir_x = like->dir_x;
        z.dir_y = like->dir_y;
    }
    zone_id id = 0;
    TRY(zone_create(s, &z, &id));
    *ret = id;
    return DND_OK;
}
FN(discover)
{
    u32 n = 0;
    TRY(discover_zones(c->s, actor_of(c), (u32)a[0], (i32)a[1], (i32)a[2], &n));
    *ret = n;
    return DND_OK;
}
// The square of cells around a point: one cell for 5 feet, 2 x 2 for 10.
static status each_ground(rctx *c, i64 at, i64 feet, i32 terrain, i32 depth)
{
    session *s = c->s;
    const point p = point_unpack(at);
    const i32 n = imax((i32)feet / 5, 1), x0 = p.x - (n - 1) / 2, y0 = p.y - (n - 1) / 2;
    for (i32 y = y0; y < y0 + n; y++)
        for (i32 x = x0; x < x0 + n; x++) {
            cell *k = edit_cell(&s->w, p.map, x, y);
            if (k == nullptr)
                continue;
            if (terrain >= 0)
                k->terrain = (u8)terrain;
            k->height = (i8)iclamp(k->height - depth / 5, -128, 127);
        }
    EMIT(s, TERRAIN_CHANGED, terrain_changed, 0, .at = {(i16)x0, (i16)y0, p.z, p.map, 0}, .size = n * 5,
         .terrain = terrain >= 0 ? s->db->enum_def[K_TERRAIN][terrain & 63] : 0, .depth = depth);
    if (depth <= 0)
        return DND_OK;
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (e->pos.map == p.map && !e->flying && in_the_air(s, e->pos))
            TRY(settle(s, e->h.id));
    return DND_OK;
}
FN(reveal_zone)
{
    zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    if (z == nullptr || !z->secret)
        return DND_OK;
    z->secret = false;
    EMIT(c->s, DISCOVERED, discovered, 0, .zone = (i32)z->h.id, .zone_type = z->def);
    return DND_OK;
}
FN(facing) // compass direction a zone points to
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    i32 best = INT32_MIN;
    for (i32 d = 0; z != nullptr && d < 8; d++) {
        // The best match by angle: diagonals are longer, so compare against their length.
        const i32 dot = (COMPASS[d][0] * z->dir_x + COMPASS[d][1] * z->dir_y) * (d % 2 != 0 ? 70 : 99);
        if (dot > best) {
            best = dot;
            *ret = d;
        }
    }
    return DND_OK;
}
FN(step_) // 5 feet in a compass direction, through creatures but not through walls
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (!on_grid(e))
        return DND_OK;
    point p = e->pos;
    p.x = (i16)(p.x + COMPASS[a[1] & 7][0]);
    p.y = (i16)(p.y + COMPASS[a[1] & 7][1]);
    p.z = (i16)height_at(s, p);
    if (!can_stand(s, e, p, true) || p.z > e->pos.z + 1)
        return DND_OK;
    *ret = true;
    const point from = e->pos;
    EMIT(s, MOVED, moved, cause_of(c), .who = (ent_id)a[0], .from = {from.x, from.y, from.z, from.map, 0},
         .to = {p.x, p.y, p.z, p.map, 0}, .cost = 5, .mode = "walk");
    return relocate(s, (ent_id)a[0], p, true);
}
FN(set_terrain) { return each_ground(c, a[0], a[1], (i32)a[2], 0); }
FN(dig) { return each_ground(c, a[0], a[1], -1, (i32)a[2]); }
FN(end_zone) { return zone_remove(c->s, (zone_id)a[0]); }
FN(move_zone) { return zone_move(c->s, (zone_id)a[0], point_unpack(a[1])); }
FN(my_zone) // a zone of this kind created by the actor
{
    i64 nth = a[1];
    FOR_ROWS(&c->s->w, TB_ZONE, zone, z)
        if (z->def == (def_id)a[0] && z->source == dealer_of(c) && nth-- == 1)
            *ret = z->h.id;
    return DND_OK;
}
FN(nearest_zone)
{
    const ent *e = who(c, c->self);
    i32 best = (i32)a[1];
    FOR_ROWS(&c->s->w, TB_ZONE, zone, z)
        if (e != nullptr && z->def == (def_id)a[0] && z->pos.map == e->pos.map &&
            distance_point(c->s, who(c, c->self), z->pos) <= best) {
            best = distance_point(c->s, who(c, c->self), z->pos);
            *ret = z->h.id;
        }
    return DND_OK;
}
FN(take_over)
{
    zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    if (z != nullptr)
        z->source = (ent_id)a[1];
    return DND_OK;
}
// Moves a zone by some cells, with those in `inside` as far as they are no larger than `most`. A shell of force carries
// them exactly along, from anything else they may find themselves next to where they were taken.
static status sweep_along(rctx *c, zone_id id, i32 dx, i32 dy, const ent_id *inside, u32 n, i32 most, bool shell)
{
    session *s = c->s;
    point p = zone_get(&s->w, id)->pos;
    p.x = (i16)(p.x + dx);
    p.y = (i16)(p.y + dy);
    if (map_cell(&s->w, p.map, p.x, p.y) == nullptr)
        return DND_OK;
    TRY(zone_move(s, id, p));
    for (u32 i = 0; i < n; i++) {
        ent *t = E(s, inside[i]);
        if (t == nullptr || t->dead || size_of(s, t) > most || has_flag(s, t, FL_CANT_BE_MOVED))
            continue;
        const point from = t->pos;
        point to = from;
        to.x = (i16)(to.x + dx);
        to.y = (i16)(to.y + dy);
        if (map_cell(&s->w, to.map, to.x, to.y) == nullptr)
            continue;
        to = shell ? to : nearest_free(s, t, to);
        EMIT(s, PUSHED, pushed, cause_of(c), .who = inside[i], .from = {from.x, from.y, from.z, from.map, 0},
             .to = {to.x, to.y, to.z, to.map, 0});
        TRY(relocate(s, inside[i], to, true));
    }
    return DND_OK;
}
FN(drift_zone) // moves a zone away from its creator (Cloudkill), and those inside with it (Tsunami)
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    const ent *e = z != nullptr ? E(c->s, z->source) : nullptr;
    if (e == nullptr)
        return DND_OK;
    i32 dx = isign(z->pos.x - e->pos.x), dy = isign(z->pos.y - e->pos.y);
    const i32 cells = (i32)a[1] / 5;
    if (z->shape == AREA_WALL) { // broadside on
        const i32 side = (z->pos.x - e->pos.x) * z->dir_y - (z->pos.y - e->pos.y) * z->dir_x;
        dx = isign(z->dir_y) * (side < 0 ? -1 : 1);
        dy = -isign(z->dir_x) * (side < 0 ? -1 : 1);
    }
    if (dx == 0 && dy == 0)
        dx = 1;
    ent_id inside[128];
    const area_inst area = zone_area(c->s, z);
    const u32 n = a[2] != 0 ? area_entities(c->s, &area, inside, countof(inside)) : 0;
    return sweep_along(c, (zone_id)a[0], dx * cells, dy * cells, inside, n, SZ_HUGE, false);
}
// Could a shell with these creatures in it lie there? Not on anybody else, nor with them inside a wall.
static bool shell_fits(session *s, const area_inst *shell, const ent_id *inside, u32 n, i32 dx, i32 dy)
{
    ent_id touched[128];
    const u32 k = area_entities(s, shell, touched, countof(touched));
    for (u32 i = 0; i < k; i++) {
        bool with_us = E(s, touched[i])->dead;
        for (u32 j = 0; j < n; j++)
            with_us |= inside[j] == touched[i];
        if (!with_us)
            return false;
    }
    for (u32 i = 0; i < n; i++) {
        ent *t = E(s, inside[i]);
        const i32 wide = space_of(s, t);
        for (i32 c = 0; c < wide * wide; c++) {
            point q = t->pos;
            q.x = (i16)(q.x + dx + c % wide);
            q.y = (i16)(q.y + dy + c / wide);
            const terrain_def *ground = terrain_at(s, q);
            if (ground == nullptr || ground->blocks_move || height_at(s, q) > q.z)
                return false;
        }
    }
    return true;
}
FN(roll_zone) // a hollow sphere rolls until something solid is in its way, whoever is inside comes along
{
    session *s = c->s;
    const point to = point_unpack(a[1]);
    const zone *z = zone_get(&s->w, (zone_id)a[0]);
    if (z == nullptr || z->pos.map != to.map)
        return DND_OK;
    const point from = z->pos;
    ent_id inside[128];
    const area_inst area = zone_area(s, z);
    const u32 n = area_entities(s, &area, inside, countof(inside));
    const i32 steps = imax(iabs(to.x - from.x), iabs(to.y - from.y));
    i32 dx = 0, dy = 0;
    for (i32 i = 1; i <= steps; i++) {
        const i32 x = (to.x - from.x) * i / steps, y = (to.y - from.y) * i / steps;
        area_inst there = area;
        there.origin.x = (i16)(from.x + x);
        there.origin.y = (i16)(from.y + y);
        if (!shell_fits(s, &there, inside, n, x, y))
            break;
        dx = x;
        dy = y;
    }
    return dx == 0 && dy == 0 ? DND_OK : sweep_along(c, (zone_id)a[0], dx, dy, inside, n, SZ_GARGANTUAN, true);
}
FN(pull_zone) // step by step toward a point
{
    const point to = point_unpack(a[1]);
    for (i64 left = a[2]; left > 0; left -= 5) {
        const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
        if (z == nullptr || z->pos.map != to.map)
            return DND_OK;
        point p = z->pos;
        p.x = (i16)(p.x + isign(to.x - p.x));
        p.y = (i16)(p.y + isign(to.y - p.y));
        if (p.x == z->pos.x && p.y == z->pos.y)
            return DND_OK;
        TRY(zone_move(c->s, (zone_id)a[0], p));
    }
    return DND_OK;
}
FN(beside)
{
    point p = point_unpack(a[0]);
    p.x = (i16)(p.x + COMPASS[a[2] & 7][0] * a[1] / 5);
    p.y = (i16)(p.y + COMPASS[a[2] & 7][1] * a[1] / 5);
    *ret = map_cell(&c->s->w, p.map, p.x, p.y) != nullptr ? point_pack(p) : a[0];
    return DND_OK;
}
FN(shift_zone)
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    if (z == nullptr)
        return DND_OK;
    point p = z->pos;
    p.x = (i16)(p.x + COMPASS[a[2] & 7][0] * a[1] / 5);
    p.y = (i16)(p.y + COMPASS[a[2] & 7][1] * a[1] / 5);
    return map_cell(&c->s->w, p.map, p.x, p.y) != nullptr ? zone_move(c->s, (zone_id)a[0], p) : DND_OK;
}
FN(turn_zone_) { return zone_turn(c->s, (zone_id)a[0], COMPASS[a[1] & 7][0], COMPASS[a[1] & 7][1]); }
FN(spare)
{
    ent_id ids[256];
    const u32 n = ids_of(c, a[1], ids, countof(ids));
    for (u32 i = 0; i < n; i++)
        TRY(zone_exempt(c->s, (zone_id)a[0], ids[i]));
    return DND_OK;
}
FN(set_zone_var)
{
    zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    if (z != nullptr && a[1] >= 0 && a[1] < EFFECT_VARS)
        z->vars[a[1]] = a[2];
    return DND_OK;
}
FN(get_zone_var)
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    if (z != nullptr && a[1] >= 0 && a[1] < EFFECT_VARS)
        *ret = z->vars[a[1]];
    return DND_OK;
}
static bool overlaps(const zone *z, i32 more, point p, i32 reach)
{
    return z->pos.map == p.map && point_distance(z->pos, p) <= reach + z->size + more;
}
static status end_zone_or_spell(session *s, const zone *z)
{
    return z->cast != 0 ? cast_end(s, z->cast) : zone_remove(s, z->h.id);
}
FN(breach)
{
    bool done;
    TRY(open_gap(c->s, (zone_id)a[0], point_unpack(a[1]), (i32)a[2] / 5, &done));
    *ret = done;
    return DND_OK;
}
FN(zone_at)
{
    session *s = c->s;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const area_inst area = zone_barrier(s, z);
        if (*ret == 0 && db_has_tag(s->db, z->def, (str_id)a[1]) && area_has_cell(s, &area, point_unpack(a[0])))
            *ret = z->h.id;
    }
    return DND_OK;
}
FN(end_zones) // zones with a tag that reach into a sphere: wind disperses fog, light dispels darkness
{
    const point p = point_unpack(a[0]);
    FOR_ROWS(&c->s->w, TB_ZONE, zone, z)
        if (db_has_tag(c->s->db, z->def, (str_id)a[2]) && overlaps(z, 0, p, (i32)a[1])) {
            TRY(end_zone_or_spell(c->s, z));
            *ret = true;
        }
    return DND_OK;
}
FN(dispel_light) // light made by weaker spells that touches the zone
{
    session *s = c->s;
    const zone *dark = zone_get(&s->w, (zone_id)a[0]);
    if (dark == nullptr)
        return DND_OK;
    const point p = dark->pos;
    const i32 reach = dark->size;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        const i32 glow = d->light_bright + d->light_dim;
        if (z->cast != 0 && z->level <= a[1] && (glow > 0 || d->lit != 0) && z->h.id != (zone_id)a[0] &&
            overlaps(z, glow, p, reach))
            TRY(cast_end(s, z->cast));
    }
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        i32 bright = 0, dim = 0;
        const i32 glow = effect_glow(s, f, &bright, &dim);
        ent *e = glow > 0 && f->cast != 0 && f->level <= a[1] ? E(s, f->owner) : nullptr;
        if (e != nullptr && distance_point(s, e, p) <= reach + glow)
            TRY(cast_end(s, f->cast));
    }
    return DND_OK;
}
FN(dispel_darkness)
{
    session *s = c->s;
    const zone *light = zone_get(&s->w, (zone_id)a[0]);
    if (light == nullptr)
        return DND_OK;
    const point p = light->pos;
    const i32 reach = light->size;
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (db_zone(s->db, z->def)->magic_dark && z->level <= a[1] && overlaps(z, 0, p, reach))
            TRY(end_zone_or_spell(s, z));
    return DND_OK;
}
FN(set_zone_size)
{
    zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    if (z != nullptr)
        z->size = (i16)a[1];
    return DND_OK;
}
FN(summon)
{
    session *s = c->s;
    use_ctx *u = own_use(c);
    const ent *e = who(c, dealer_of(c)); // nobody: what a trap releases is on no side
    if (a[0] == 0 || (e == nullptr && a[1] == 0))
        return DND_OK;
    const spawn_args k = {.monster = (def_id)a[0], .use = u, .summoner = e != nullptr ? e->h.id : 0,
                          .average_hp = true,
                          .at = a[1] != 0                      ? point_unpack(a[1])
                                : u != nullptr && u->has_point ? u->point
                                                               : e->pos,
                          .team = e != nullptr ? e->team : 0, .controller = e != nullptr ? e->controller : 0,
                          .level = (i32)a[2]};
    ent_id id = 0;
    TRY(spawn(s, &k, &id));
    *ret = id;
    return DND_OK;
}
FN(dismiss_) // what it was here for ends first
{
    session *s = c->s;
    const u32 end = hook_id(EV_END, 0);
    for (bool again = true; again;) {
        again = false;
        const ent *e = E(s, (ent_id)a[0]);
        for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0 && !again;) {
            const effect *f = eff_get(&s->w, id);
            if (!(f->state & EFS_ENDING) && db_effect(s->db, f->def)->hook_mask[end / 64] & bit64(end % 64)) {
                TRY(eff_remove(s, id));
                again = eff_get(&s->w, id) == nullptr; // the list has changed
            }
            id = again ? 0 : f->next;
        }
    }
    return remove_entity(s, (ent_id)a[0]);
}
FN(transform)
{
    // Must run inside the effect that sustains the new shape; ending the effect reverts it.
    ent *e = who(c, c->self);
    if (e == nullptr)
        return DND_OK;
    e->form_keep = (u8)((a[1] ? FORM_KEEP_MIND : 0) | (a[2] ? FORM_KEEP_SKILLS : 0) |
                        (a[3] ? FORM_KEEP_FEATURES : 0) | (a[4] ? FORM_KEEP_SPEECH : 0) |
                        (a[5] ? FORM_CAN_CAST : 0));
    return assume_form(c->s, c->self, (def_id)a[0], c->eff);
}
FN(revert_form)
{
    const ent *e = who(c, a[0]);
    return e != nullptr && e->form != 0 ? eff_remove(c->s, e->form_eff) : DND_OK;
}
FN(assume) // another shape within the effect that already sustains one
{
    const ent *e = who(c, a[0]);
    effect *f = e != nullptr ? eff_get(&c->s->w, e->form_eff) : nullptr;
    if (f == nullptr || a[1] == 0)
        return DND_OK;
    f->vars[0] = a[1];
    return assume_form(c->s, (ent_id)a[0], (def_id)a[1], f->h.id);
}
FN(raise_corpse) // the body rises as another creature under the actor's control
{
    session *s = c->s;
    ent *o = who(c, a[0]);
    const ent *by = who(c, dealer_of(c));
    if (o == nullptr || by == nullptr || !o->dead || o->no_body || a[1] == 0 || has_tagged_effect(s, o, "preserved"))
        return DND_OK;
    const spawn_args k = {.monster = (def_id)a[1], .use = own_use(c), .summoner = by->h.id, .at = o->pos,
                          .team = by->team, .controller = by->controller, .average_hp = true};
    ent_id id = 0;
    TRY(spawn(s, &k, &id));
    who(c, a[0])->no_body = true;
    *ret = id;
    return relocate(s, (ent_id)a[0], (point){.map = MAP_ELSEWHERE}, true);
}
FN(duplicate)
{
    ent_id id = 0;
    TRY(clone_entity(c->s, (ent_id)a[0], dealer_of(c), &id));
    *ret = id;
    return DND_OK;
}
FN(set_creature_type)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->ctype = (u8)a[1];
        mark_dirty(c->s, e);
    }
    return DND_OK;
}
FN(reincarnate_as) { return change_species(c->s, (ent_id)a[0], (def_id)a[1]); }
constexpr u16 NO_SIDE = 0xFFFF; // against everybody
FN(set_team)
{
    ent *e = who(c, a[0]);
    const ent *o = who(c, a[1]);
    if (e == nullptr)
        return DND_OK;
    *ret = e->team;
    e->team = o != nullptr ? o->team : NO_SIDE;
    e->controller = o != nullptr ? o->controller : 0;
    return DND_OK;
}

FN(restore_team)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->team = (u16)a[1];
    if (e != nullptr)
        e->controller = 0;
    return DND_OK;
}

// --- table -------------------------------------------------------------------------------------
static const builtin TABLE[] = {
    // movement
    {"push", 0, "t:ent, feet:int, from:ent=0", push, "Pushes straight away."},
    {"pull", 0, "t:ent, feet:int, from:ent=0", pull, "Pulls straight closer."},
    {"teleport", 0, "t:ent, p:point", teleport_, "Teleports to a point."},
    {"bring_along", 0, "t:ent", bring_along, "Pulls a companion along to the actor's side without provoking."},
    {"teleport_near", 0, "t:ent, o:ent", teleport_near, "Teleports next to a creature."},
    {"swap_places", 0, "a:ent, b:ent", swap_places, "Two creatures trade places."},
    {"vanish", CX_EFF, "t:ent", vanish, "Removes a creature to another plane for this effect's duration."},
    {"come_back", CX_EFF, "t:ent", come_back, "Returns a creature removed by vanish()."},
    {"add_movement", 0, "t:ent, feet:int", add_movement, "Extra movement this turn."},
    {"walk_to", 0, "t:ent, p:point, feet:int=0", walk_to,
     "Moves on its own feet next to a point. On its turn this uses its movement, otherwise it is free, up to its Speed."},
    {"flee", 0, "t:ent, from:ent", flee, "Runs away by the same rules."},
    {"drive", 0, "t:ent, dir:int", drive, "Walks in a compass direction (0 north, clockwise to 7) by the same rules."},
    {"leap_to", 0, "t:ent, p:point", leap_to, "Jumps in a straight line at no further cost."},
    {"hurl_to", 0, "t:ent, p:point, onto:bool=0", hurl_to,
     "Carries a creature or object to a point, even into the air; onto = also on top of others."},
    {"lift", 0, "t:ent, feet:int", lift, "Raises (or with a negative number gently lowers) straight up."},
    {"pull_toward", 0, "t:ent, p:point, feet:int", pull_toward, "Pulls toward a point."},
    {"carry", 0, "t:ent, by:ent", carry_, "Attaches a creature to another one, or puts it inside; they move together."},
    {"set_down", 0, "t:ent", set_down_, "Ends carry()."},
    {"reposition", 0, "feet:int, safely:bool=0, by:mode=0, straight:bool=0", reposition,
     "The actor moves up to this many feet to a point of its choice; safely = without Opportunity Attacks; straight = "
     "in straight lines, one after the other, through whatever it may pass."},
    {"make_way", 0, "t:ent, feet:int=5 -> bool", make_way,
     "The creature leaves the actor's space for the nearest free one within some feet of it; false if there is none."},
    {"send_away", 0, "t:ent", send_away, "Takes a creature out of the scene, to another place or plane."},
    {"place", 0, "t:ent, p:point", place, "Brings a creature back from elsewhere."},
    {"fall", 0, "t:ent, feet:int", fall_, "Falls."},
    {"charged", 0, "t:ent -> int", charged, "Feet moved in a straight line just now."},
    // zones, summons, shapes
    {"create_zone", 0,
     "z:zonedef, at:point=0, dur:int=0, until:until=0, on:ent=0, size:int=0, facing:zone=0, var:var=0 -> zone", create_zone,
     "Creates a zone at the chosen point or attached to a creature, pointing where another one points; var = its first variable."},
    {"discover", 0, "s:skill, total:int, feet:int=10 -> int", discover,
     "A Search or Study with this result reveals hidden traps close to the actor."},
    {"reveal_zone", 0, "z:zone", reveal_zone, "A hidden zone becomes known to everybody."},
    {"facing", 0, "z:zone -> int", facing, "Compass direction (0 north, clockwise) in which a zone points."},
    {"step", 0, "t:ent, dir:int -> bool", step_,
     "Moves 5 feet in a compass direction, through other creatures' spaces; false if something solid is in the way."},
    {"beside", 0, "p:point, feet:int, dir:int -> point", beside, "The point some feet away in a compass direction."},
    {"set_terrain", 0, "at:point, feet:int, what:terrain", set_terrain, "Changes the ground in a square around a point."},
    {"dig", 0, "at:point, feet:int, depth:int", dig, "Lowers the ground in a square; whoever stands there falls."},
    {"end_zone", 0, "z:zone", end_zone, "Removes a zone."},
    {"move_zone", 0, "z:zone, to:point", move_zone, "Moves a zone."},
    {"my_zone", 0, "z:zonedef, nth:int=1 -> zone", my_zone, "A zone of this kind created by the actor."},
    {"nearest_zone", 0, "z:zonedef, feet:int -> zone", nearest_zone, "The closest zone of a kind, whoever made it."},
    {"take_over", 0, "z:zone, t:ent", take_over, "The zone belongs to another creature, which may use its actions."},
    {"pull_zone", 0, "z:zone, to:point, feet:int", pull_zone, "Moves a zone toward a point."},
    {"drift_zone", 0, "z:zone, feet:int, carry:bool=0", drift_zone,
     "Moves a zone away from its creator; carry = with the creatures in it that are Huge at most."},
    {"roll_zone", 0, "z:zone, to:point", roll_zone,
     "Moves a zone toward a point until something solid stops it, with everybody inside."},
    {"set_zone_size", 0, "z:zone, feet:int", set_zone_size, "Resizes a zone."},
    {"shift_zone", 0, "z:zone, feet:int, dir:int", shift_zone, "Moves a zone in a compass direction."},
    {"turn_zone", 0, "z:zone, dir:int", turn_zone_, "Points a line, cone or wall in a compass direction."},
    {"spare", 0, "z:zone, t:ents", spare, "The zone never affects these creatures."},
    {"set_zone_var", 0, "z:zone, slot:int, value:var", set_zone_var, "Writes a variable of a zone."},
    {"get_zone_var", 0, "z:zone, slot:int -> var", get_zone_var, "Reads a variable of a zone."},
    {"breach", 0, "z:zone, at:point, feet:int=0 -> bool", breach,
     "Takes a square out of a zone: a hole burned into a web, or a section of a wall (feet = 0)."},
    {"zone_at", 0, "p:point, tag:str -> zone", zone_at, "A zone with this tag that covers the point."},
    {"end_zones", 0, "p:point, feet:int, tag:str -> bool", end_zones, "Ends zones with a tag that reach into a sphere."},
    {"dispel_light", 0, "z:zone, level:int", dispel_light, "Ends spells of light up to a level that touch the zone."},
    {"dispel_darkness", 0, "z:zone, level:int", dispel_darkness, "Ends magical darkness up to a level that touches the zone."},
    {"summon", 0, "m:monster, at:point=0, level:int=0 -> ent", summon, "Brings in an allied creature."},
    {"dismiss", 0, "t:ent", dismiss_, "Removes a summoned creature."},
    {"transform", CX_EFF,
     "m:monster, mind:bool=0, skills:bool=0, features:bool=0, speech:bool=0, cast:bool=0", transform,
     "This effect's bearer assumes a stat block, keeping the listed parts of itself."},
    {"revert_form", 0, "t:ent", revert_form, "A shape-shifted creature returns to its true form."},
    {"assume", 0, "t:ent, m:monster", assume, "Changes a transformed creature into yet another shape."},
    {"raise_corpse", 0, "t:ent, m:monster -> ent", raise_corpse, "A dead body rises as another creature."},
    {"duplicate", 0, "t:ent -> ent", duplicate, "A copy of a creature under the actor's control."},
    {"set_creature_type", 0, "t:ent, type:ctype", set_creature_type, "Changes a creature's type."},
    {"reincarnate_as", 0, "t:ent, s:species", reincarnate_as, "Replaces a character's species and its traits."},
    {"set_side", 0, "t:ent, like:ent -> int", set_team,
     "Joins another creature's side; `none` turns it against everyone. Returns the side it was on."},
    {"restore_side", 0, "t:ent, side:int", restore_team, "Back to a side returned by set_side()."},
};
const builtin_table API_SPACE = {TABLE, countof(TABLE)};
