// Command dispatcher: checks who may act, then hands over to the rule modules.
#include "engine/session.h"

bool parse_dice(const char *text, dice_t *out)
{
    i32 n = 0, sides = 0, bonus = 0;
    const char *p = text;
    while (*p != '\0') {
        while (*p == ' ')
            p++;
        i32 sign = 1;
        if (*p == '+' || *p == '-')
            sign = *p++ == '-' ? -1 : 1;
        while (*p == ' ')
            p++;
        if (*p != 'd' && (*p < '0' || *p > '9'))
            return false;
        i32 v = *p == 'd' ? 1 : 0;
        while (*p >= '0' && *p <= '9')
            v = imin(v * 10 + (*p++ - '0'), 100'000);
        if (*p == 'd') {
            p++;
            i32 s = 0;
            while (*p >= '0' && *p <= '9')
                s = imin(s * 10 + (*p++ - '0'), 4'095);
            if (s == 0 || (sides != 0 && s != sides) || sign < 0)
                return false;
            sides = s;
            n += v;
        } else {
            bonus += sign * v;
        }
        while (*p == ' ')
            p++;
    }
    *out = dice_make(n, sides, bonus);
    return true;
}

// Without a map, a place is on that of the creature concerned, or on the first one.
point to_point(session *s, dnd_point p, ent_id near)
{
    const ent *e = E(s, near);
    const bool placed = e != nullptr && e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE;
    const u8 map = p.map != 0 ? p.map : placed ? e->pos.map : 1;
    return (point){.x = p.x, .y = p.y, .z = p.z, .map = map, .corner = corner_named(grid_of(&s->w, map), p.corner)};
}

static status need_map(session *s, point p)
{
    return map_exists(s, p.map) || p.map == MAP_ELSEWHERE
               ? DND_OK
               : refuse(s, DND_E_NOT_FOUND, "no_such_map", 0, 0, p.map);
}

static status need_entity(session *s, ent_id id, ent **out)
{
    *out = E(s, id);
    return *out != nullptr ? DND_OK : refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, id, 0);
}

static status need_turn(session *s, const ent *e)
{
    if (s->w.hdr->combat.active && e->in_combat && !is_turn_of(s, e->h.id))
        return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, e->h.id, 0);
    return e->dead ? refuse(s, DND_E_DEAD, "dead", 0, e->h.id, 0) : DND_OK;
}

// --- scene -----------------------------------------------------------------------------------------------------------
static status make_map(session *s, const dnd_command *c)
{
    const u8 id = c->point.map != 0 ? c->point.map : 1;
    const def_id terrain = c->def != 0 ? c->def : s->db->wk.floor;
    if (db_def(s->db, terrain)->kind != K_TERRAIN || c->a < 1 || c->b < 1 || c->a > 1'000 || c->b > 1'000 || c->d < 0 ||
        c->d >= GRID_COUNT)
        return refuse(s, DND_E_ARG, "bad_map", terrain, 0, 0);
    FOR_ROWS(&s->w, TB_ZONE, zone, z) // what lies on the old one goes with it
        if (z->pool != 0 && z->pos.map == id)
            TRY(zone_remove(s, z->h.id));
    const status st = map_create(&s->w, id, (enum grid_kind)c->d, (u16)c->a, (u16)c->b, db_index(s->db, terrain),
                                 (u8)(c->c == 0 ? 3 : iclamp(c->c, 1, 3)));
    if (st == DND_E_CAPACITY)
        s->full_table = TB_CELL;
    return st;
}

static i8 elevation(i32 v) { return (i8)iclamp(v, -100, 100); }

static status lay_cell(session *s, const dnd_command *c, dnd_point p, i32 height, i32 no)
{
    cell *k = edit_cell(&s->w, p.map != 0 ? p.map : c->point.map != 0 ? c->point.map : 1, p.x, p.y);
    if (k == nullptr)
        return refuse(s, DND_E_ARG, "outside_the_map", 0, 0, no);
    if (c->def != 0)
        k->terrain = db_index(s->db, c->def);
    k->height = elevation(height);
    k->light = (u8)iclamp(c->b, 0, 3);
    return DND_OK;
}

// A rectangle, level or as a ramp.
static status lay_block(session *s, const dnd_command *c)
{
    const dnd_point a = c->path[0], b = c->path[1];
    const i32 x0 = imin(a.x, b.x), x1 = imax(a.x, b.x), y0 = imin(a.y, b.y), y1 = imax(a.y, b.y);
    i32 dx = c->dir_x, dy = c->dir_y;
    if (dx == 0 && dy == 0) { // along the longer side
        dx = x1 - x0 >= y1 - y0 ? b.x - a.x : 0;
        dy = dx == 0 ? b.y - a.y : 0;
    }
    const i32 low = imin(x0 * dx, x1 * dx) + imin(y0 * dy, y1 * dy);
    const i32 far = imax(x0 * dx, x1 * dx) + imax(y0 * dy, y1 * dy) - low;
    for (i32 y = y0; y <= y1; y++)
        for (i32 x = x0; x <= x1; x++) {
            const i32 up = far == 0 ? 0 : floor_div(2 * c->d * (x * dx + y * dy - low) + far, 2 * far);
            TRY(lay_cell(s, c, (dnd_point){(i16)x, (i16)y, 0, a.map, 0}, c->a + up, 0));
        }
    return DND_OK;
}

// Whole landscapes: heights or kinds of terrain, row by row.
static status lay_rows(session *s, const dnd_command *c)
{
    const point at = to_point(s, c->point, 0);
    const i32 wide = imax(c->c, 1);
    for (u32 i = 0; i < c->target_count; i++) {
        cell *k = edit_cell(&s->w, at.map, at.x + (i32)i % wide, at.y + (i32)i / wide);
        if (k == nullptr)
            return refuse(s, DND_E_ARG, "outside_the_map", 0, 0, (i32)i);
        if (c->d == 0)
            k->height = elevation((i32)c->targets[i]);
        else if (c->targets[i] < s->db->by_kind[K_TERRAIN].len)
            k->terrain = (u8)c->targets[i];
        else
            return refuse(s, DND_E_ARG, "not_terrain", 0, 0, (i32)i);
    }
    return DND_OK;
}

static status set_terrain(session *s, const dnd_command *c)
{
    if (c->def != 0 && db_def(s->db, c->def)->kind != K_TERRAIN)
        return refuse(s, DND_E_ARG, "not_terrain", c->def, 0, 0);
    if (c->target_count == 0 && c->path_count == 0)
        return refuse(s, DND_E_ARG, "no_cells", 0, 0, 0);
    if (c->target_count > 0) {
        TRY(lay_rows(s, c));
    } else if (c->c != 0) {
        if (c->path_count != 2 || iabs(c->dir_x) > 100 || iabs(c->dir_y) > 100 || iabs(c->d) > 200)
            return refuse(s, DND_E_ARG, "bad_rectangle", 0, 0, 0);
        TRY(lay_block(s, c));
    }
    for (u32 i = 0; c->c == 0 && i < c->path_count; i++)
        TRY(lay_cell(s, c, c->path[i], c->a, (i32)i));
    for (u8 map = 1; map < MAX_MAPS; map++)
        if (map_exists(s, map))
            TRY(bare_walls(s, map));
    return tidy_ground(s);
}

static status set_property(session *s, const dnd_command *c)
{
    const sv key = sv_from(c->text);
    const i32 v = c->a;
    world_hdr *h = s->w.hdr;
    if (c->item != 0) {
        item *i = item_get(&s->w, c->item);
        if (i == nullptr)
            return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, 0, 0);
        if (!sv_is(key, "charges") || db_item(s->db, i->def)->charges == 0)
            return refuse(s, DND_E_ARG, "unknown_property", i->def, i->owner, 0);
        i->charges = (i16)iclamp(v, 0, db_item(s->db, i->def)->charges);
        EMIT(s, ITEM_CHARGES, item_charges, 0, .who = i->owner, .charged = c->item, .charges = i->charges);
        return DND_OK;
    }
    if (c->target == 0) { // properties of the map or the campaign
        map_rec *m = &h->maps[c->point.map != 0 && c->point.map < MAX_MAPS ? c->point.map : 1];
        if (sv_is(key, "lair"))
            m->lair = v != 0;
        else if (sv_is(key, "strong_wind") || sv_is(key, "heavy_rain")) {
            *(sv_is(key, "heavy_rain") ? &m->heavy_rain : &m->strong_wind) = v != 0;
            return weather_sweep(s, (u32)(m - h->maps));
        }
        else if (sv_is(key, "underwater"))
            m->underwater = v != 0;
        else if (sv_is(key, "sunlight"))
            m->sunlit = v != 0;
        else if (sv_is(key, "light"))
            m->light = (u8)iclamp(v, 1, 3);
        else if (sv_is(key, "time"))
            h->time = imax(v, 0);
        else
            return refuse(s, DND_E_ARG, "unknown_property", 0, 0, 0);
        return DND_OK;
    }
    ent *e;
    TRY(need_entity(s, c->target, &e));
    mark_dirty(s, e);
    if (sv_is(key, "hp"))
        set_hp(s, e, iclamp(v, 0, max_hp(s, e)));
    else if (sv_is(key, "temp_hp"))
        set_temp_hp(s, e, imax(v, 0));
    else if (sv_is(key, "ac"))
        e->ac_fixed = (i16)iclamp(v, 0, 99); // 0 = as the stat block and the armor say
    else if (sv_is(key, "max_hp")) {
        const i32 was = max_hp(s, e);
        const bool whole = e->hp >= was;
        e->hp_base = imax(e->hp_base + imax(v, 1) - was, 1);
        mark_dirty(s, e);
        const i32 now = max_hp(s, e);
        set_hp(s, e, whole ? now : imin(e->hp, now));
    }
    else if (sv_is(key, "team"))
        e->team = (u16)v;
    else if (sv_is(key, "controller"))
        e->controller = (u16)v;
    else if (sv_is(key, "surprised"))
        e->surprised = v != 0;
    else if (sv_is(key, "inspired"))
        e->inspired = v != 0;
    else if (sv_is(key, "xp"))
        e->xp = imax(v, 0);
    else if (sv_is(key, "money_cp"))
        return change_money(s, c->target, imax(v, 0) - e->money);
    else if (sv_is(key, "flying"))
        e->flying = v != 0;
    else if (sv_is(key, "alignment"))
        e->alignment = (u8)iclamp(v, 0, 9);
    else if (sv_is(key, "treat_as_character"))
        e->pc = v != 0; // a named foe that falls unconscious instead of dying
    else if (sv_is(key, "initiative"))
        return set_initiative(s, c->target, v);
    else if (sv_is(key, "exhaustion"))
        return derive(s, e), add_exhaustion(s, c->target, v - e->d.exhaustion, 0);
    else
        return refuse(s, DND_E_ARG, "unknown_property", 0, c->target, 0);
    return DND_OK;
}

static status spawn_command(session *s, const dnd_command *c)
{
    spawn_args a = {.monster = c->def, .name = sv_from(c->text), .team = (u16)c->a, .controller = (u16)c->b,
                    .level = c->c};
    if (c->has_point || c->point.map != 0) {
        a.at = to_point(s, c->point, 0);
        TRY(need_map(s, a.at));
    }
    ent_id id = 0;
    TRY(spawn(s, &a, &id));
    return DND_OK;
}

static status zone_command(session *s, const dnd_command *c)
{
    if (db_def(s->db, c->def)->kind != K_ZONE)
        return refuse(s, DND_E_ARG, "not_a_zone", c->def, 0, 0);
    use_ctx u = {.actor = c->actor, .action = 0, .act = nullptr, .dc = c->b, .slot = (u8)c->c, .seconds = 0,
                 .ability = NO_INDEX};
    const zone_args a = {.def = c->def, .at = to_point(s, c->point, c->actor), .dir_x = c->dir_x,
                         .dir_y = c->dir_y, .use = &u, .seconds = c->a, .source = c->actor,
                         .host = c->target};
    if (c->target == 0)
        TRY(need_map(s, a.at));
    zone_id id = 0;
    return zone_create(s, &a, &id);
}

// --- movement --------------------------------------------------------------------------------------------------------
// Long Jump: up to the Strength score in feet. High Jump: 3 + the Strength modifier. Half of that without a run-up of
// 10 feet.
static status jump(session *s, ent *e, point dest)
{
    dest.z = (i16)height_at(s, dest);
    const enum grid_kind g = grid_of(&s->w, e->pos.map);
    const bool roams = g == GRID_FREE; // in one leap instead of many steps
    const i32 steps = roams ? 1 : cells_apart(g, e->pos, dest), up = (dest.z - e->pos.z) * cell_ft(g);
    const i32 feet = steps_between(g, e->pos, one_cell(g), dest, one_cell(g)) * cell_ft(g);
    const bool nimble = has_tagged_effect(s, e, "jumps_with_dexterity") &&
        ability_score(s, e, 1) > ability_score(s, e, 0);
    const u32 ability = nimble ? 1 : 0;
    const i32 run_up = e->turn.straight >= 10 ? 1 : 2;
    const i32 far = stat_value(s, e, ST_JUMP, 0, ability_score(s, e, ability) / run_up, nullptr, nullptr);
    const i32 high = stat_value(s, e, ST_JUMP, 0, imax(3 + ability_mod(s, e, ability), 0) / run_up, nullptr, nullptr);
    if (feet > far)
        return refuse(s, DND_E_RANGE, "cannot_jump_that_far", 0, e->h.id, far);
    if (up > high)
        return refuse(s, DND_E_RANGE, "cannot_jump_that_high", 0, e->h.id, high);
    point path[64];
    u32 n = 0;
    for (i32 i = 1; i <= steps && n < countof(path); i++) {
        point p = on_the_way(g, e->pos, dest, i, steps);
        if (i == steps)
            p.z = (i16)height_at(s, p);
        path[n++] = p;
    }
    const ent_id who = e->h.id;
    TRY(move_along(s, who, path, n, MM_WALK, true));
    e = E(s, who);
    const terrain_def *t = e != nullptr ? terrain_at(s, e->pos) : nullptr;
    if (t == nullptr || !t->difficult || e->dead)
        return DND_OK;
    bool ok = false; // landing on bad ground
    TRY(ability_check(s, who, 1, db_index(s->db, s->db->wk.acrobatics), 0, 10, 0, 0, 0, &ok, nullptr));
    const apply_args p = {.def = s->db->wk.prone, .source = who, .no_cast = true};
    return ok ? DND_OK : eff_apply(s, who, &p, nullptr);
}

static status move_command(session *s, const dnd_command *c)
{
    ent *e;
    TRY(need_entity(s, c->actor, &e));
    TRY(need_turn(s, e));
    if (e->mount != 0) { // riding: the mount does the walking, an independent one when it likes
        TRY(need_entity(s, e->mount, &e));
        TRY(need_turn(s, e));
    }
    const enum move_mode mode = c->a > 0 && c->a <= MM_COUNT ? (enum move_mode)(c->a - 1) : MM_ANY;
    if (c->b != 0 && option(s, "jumps_in_moves") == 0)
        return refuse(s, DND_E_REQUIREMENT, "jumping_takes_an_action", 0, e->h.id, 0);
    if (c->b != 0)
        return jump(s, e, to_point(s, c->point, e->h.id));
    if (c->path_count == 0)
        return move_to(s, e->h.id, to_point(s, c->point, e->h.id), mode);
    point path[256];
    const u32 n = umin(c->path_count, countof(path));
    for (u32 i = 0; i < n; i++)
        path[i] = to_point(s, c->path[i], e->h.id);
    return move_along(s, e->h.id, path, n, mode, false);
}

static status half_speed(session *s, ent *e)
{
    const i32 cost = speed_of(s, e, MM_WALK) / 2;
    if (has_flag(s, e, FL_CANT_MOVE_WILLINGLY))
        return refuse(s, DND_E_INCAPACITATED, "cannot_move", 0, e->h.id, 0);
    if (!s->w.hdr->combat.active || !e->in_combat)
        return DND_OK;
    if (movement_left(s, e, MM_WALK) < cost || cost == 0)
        return refuse(s, DND_E_NO_MOVEMENT, "not_enough_movement", 0, e->h.id, cost);
    e->turn.moved = (i16)(e->turn.moved + cost);
    return DND_OK;
}

static status stand_up(session *s, ent_id who)
{
    ent *e;
    TRY(need_entity(s, who, &e));
    TRY(need_turn(s, e));
    if (!has_cond(s, e, s->db->wk.prone))
        return refuse(s, DND_E_ALREADY, "not_prone", 0, who, 0);
    if (speed_of(s, e, MM_WALK) == 0)
        return refuse(s, DND_E_NO_MOVEMENT, "cannot_stand_up", 0, who, 0);
    TRY(half_speed(s, e));
    for (eff_id id; e != nullptr && (id = eff_find(s, e, s->db->wk.prone, 0)) != 0; e = E(s, who))
        TRY(eff_remove(s, id));
    return e != nullptr && has_cond(s, e, s->db->wk.prone) // some other effect keeps it down
               ? refuse(s, DND_E_NO_MOVEMENT, "cannot_stand_up", 0, who, 0)
               : DND_OK;
}

static status mount_command(session *s, const dnd_command *c)
{
    ent *e, *m;
    TRY(need_entity(s, c->actor, &e));
    TRY(need_turn(s, e));
    if (c->type == DND_CMD_DISMOUNT) {
        if (e->mount == 0)
            return refuse(s, DND_E_STATE, "not_mounted", 0, c->actor, 0);
        TRY(half_speed(s, e));
        return leave_mount(s, c->actor, false);
    }
    TRY(need_entity(s, c->target, &m));
    if (e->mount != 0 || m->rider != 0)
        return refuse(s, DND_E_ALREADY, "already_mounted", 0, c->actor, 0);
    if (distance_ft(s, e, m) > 5)
        return refuse(s, DND_E_RANGE, "too_far_away", 0, c->target, 5);
    if (size_of(s, m) <= size_of(s, e) || !is_ally(s, e, m))
        return refuse(s, DND_E_TARGET, "cannot_be_ridden", 0, c->target, 0);
    if (option(s, "strict_saddles") != 0 && (speed_of(s, m, MM_FLY) > 0 || speed_of(s, m, MM_SWIM) > 0) &&
        !carries_tagged(s, m, "exotic_saddle"))
        return refuse(s, DND_E_REQUIREMENT, "needs_exotic_saddle", 0, c->target, 0);
    TRY(half_speed(s, e));
    e->mount = c->target;
    m->rider = c->actor;
    m->independent = c->a != 0;
    EMIT(s, MOVED, moved, 0, .who = c->actor, .from = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0},
         .to = {m->pos.x, m->pos.y, m->pos.z, m->pos.map, 0}, .mode = "mount");
    TRY(relocate(s, c->actor, m->pos, false));
    const apply_args a = {.def = s->db->wk.mounted, .source = c->target, .no_cast = true};
    TRY(eff_apply(s, c->actor, &a, nullptr));
    return ride_along(s, c->actor);
}

static status land(session *s, ent_id who)
{
    ent *e;
    TRY(need_entity(s, who, &e));
    TRY(need_turn(s, e));
    point path[64];
    u32 n = 0;
    if (grid_of(&s->w, e->pos.map) == GRID_FREE && in_the_air(s, e->pos)) {
        path[n] = e->pos;
        path[n++].z = (i16)height_at(s, e->pos);
        return move_along(s, who, path, n, MM_FLY, false);
    }
    for (i32 z = e->pos.z - 1; z >= height_at(s, e->pos) && n < countof(path); z--) {
        path[n] = e->pos;
        path[n++].z = (i16)z;
    }
    return n == 0 ? DND_OK : move_along(s, who, path, n, MM_FLY, false);
}

static status face_command(session *s, const dnd_command *c)
{
    ent *e;
    TRY(need_entity(s, c->actor, &e));
    if (e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE)
        return refuse(s, DND_E_STATE, "not_on_a_map", 0, c->actor, 0);
    const enum grid_kind g = grid_of(&s->w, e->pos.map);
    const spot way = bearing(g, c->dir_x, c->dir_y);
    if (c->has_point)
        turn_toward(s, c->actor, to_point(s, c->point, c->actor));
    else if (c->dir_x != 0 || c->dir_y != 0)
        e->facing = (u16)(g == GRID_HEX_FLAT ? angle_of(way.y * 577, way.x * 1'000)
                          : is_hex(g)        ? angle_of(way.x * 1'000, way.y * 577)
                                             : angle_of(way.x, way.y));
    EMIT(s, TURNED, turned, 0, .who = c->actor, .degrees = e->facing * 360 / FULL_TURN);
    fire_args a = {.role = {c->actor}, .ctx = {.s = s, .mover = c->actor}}; // it may catch sight of somebody
    return fire(s, EV_TURNED, &a);
}

// --- adjudication ----------------------------------------------------------------------------------------------------
static status check_command(session *s, const dnd_command *c)
{
    ent *e;
    TRY(need_entity(s, c->actor, &e));
    const def_id skill = db_find(s->db, K_SKILL, c->text), ability = db_find(s->db, K_ABILITY, c->text);
    const def_id tool = skill == 0 && ability == 0 ? db_find(s->db, K_ITEM, c->text) : c->def;
    if (skill == 0 && ability == 0 && tool == 0)
        return refuse(s, DND_E_ARG, "unknown_skill_or_ability", 0, c->actor, 0);
    u32 a = ability != 0 ? db_index(s->db, ability) : NO_INDEX;
    if (c->def2 != 0 && db_def(s->db, c->def2)->kind == K_ABILITY)
        a = db_index(s->db, c->def2); // e.g. Strength (Intimidation)
    const u32 sk = skill != 0 ? db_index(s->db, skill) : NO_INDEX;
    if (a == NO_INDEX)
        a = skill != 0 ? DB_GET(s->db, skill, skill)->ability : db_item(s->db, tool)->tool_ability;
    test_ctx t = {.kind = TEST_CHECK, .roller = c->actor, .opponent = c->target, .ability = (u8)a,
                  .skill = (u8)sk, .tool = tool, .dc = c->a, .cause = c->def, .adv = imax(c->b, 0),
                  .dis = imax(-c->b, 0), .social = c->target != 0 && a == 5, .sight = (c->c & 1) != 0,
                  .hearing = (c->c & 2) != 0, .task = db_def(s->db, (def_id)c->d)->kind == K_TAG ? (def_id)c->d : 0};
    // Seeing something in a Lightly Obscured place is hard, in a Heavily Obscured one impossible.
    if (t.sight && c->has_point) {
        const point p = to_point(s, c->point, c->actor);
        if (!can_see_point(s, e, p))
            t.auto_fail = true;
        else if (obscurement_at(s, p) == 1 || light_at(s, p) == 2)
            t.dis++;
    }
    (void)check_bonus(s, e, a, sk, tool, &t);
    TRY(run_test(s, &t, nullptr, nullptr));
    EMIT(s, CHECK_RESULT, check_result, 0, .who = c->actor, .purpose = session_text(s, sv_from(c->text)),
         .success = t.success, .margin = t.total - c->a);
    return DND_OK;
}

static status save_command(session *s, const dnd_command *c)
{
    ent *e;
    TRY(need_entity(s, c->actor, &e));
    const def_id ability = db_find(s->db, K_ABILITY, c->text);
    if (ability == 0)
        return refuse(s, DND_E_ARG, "unknown_ability", 0, c->actor, 0);
    const save_req r = {.who = c->actor, .ability = db_index(s->db, ability), .dc = c->a, .source = c->target,
                        .cause = c->def, .adv = c->b, .open = true,
                        .against = db_def(s->db, c->def)->kind == K_EFFECT ? conditions_of(s->db, c->def) : 0};
    bool ok = false;
    i32 margin = 0;
    TRY(saving_throw(s, &r, &ok, &margin));
    EMIT(s, CHECK_RESULT, check_result, 0, .who = c->actor, .purpose = "save", .success = ok, .margin = margin);
    return DND_OK;
}

static status roll_command(session *s, const dnd_command *c)
{
    dice_t d;
    if (c->text == nullptr || !parse_dice(c->text, &d))
        return refuse(s, DND_E_ARG, "bad_dice_expression", 0, 0, 0);
    const i32 n = imin(dice_n(d), 100);
    u8 r[100];
    TRY(roll_many(s, c->actor, "roll", n, dice_sides(d), r));
    i32 sum = dice_bonus(d);
    for (i32 i = 0; i < n; i++)
        sum += r[i];
    emit_event(s, &(dnd_event){.type = DND_EV_DICE, .rolls = r, .roll_count = (u32)n,
                               .u.dice = {.purpose = "roll", .who = c->actor, .sides = dice_sides(d),
                                          .bonus = dice_bonus(d), .total = sum}});
    return DND_OK;
}

static status harm_command(session *s, const dnd_command *c)
{
    ent *t;
    ent_id target = c->target;
    if (target == 0 && c->has_point) // a wall
        TRY(wall_section(s, to_point(s, c->point, 0), &target));
    TRY(need_entity(s, target, &t));
    dice_t d;
    if (c->text == nullptr || !parse_dice(c->text, &d))
        return refuse(s, DND_E_ARG, "bad_dice_expression", 0, 0, 0);
    if (c->type == DND_CMD_HEAL) {
        i32 n = 0;
        TRY(roll_dice(s, c->actor, "healing", d, &n));
        return heal(s, target, c->actor, n, 0, false, nullptr);
    }
    const u32 type = c->def != 0 && db_def(s->db, c->def)->kind == K_DAMAGE
                         ? db_index(s->db, c->def)
                         : db_index(s->db, s->db->wk.force);
    return deal_simple(s, target, c->actor, d, type, 0, false, nullptr);
}

static status apply_command(session *s, const dnd_command *c)
{
    ent *t;
    TRY(need_entity(s, c->target, &t));
    if (db_def(s->db, c->def)->kind != K_EFFECT)
        return refuse(s, DND_E_ARG, "not_an_effect", c->def, c->target, 0);
    if (c->type == DND_CMD_UNAPPLY) {
        bool any = false;
        TRY(eff_remove_def(s, c->target, c->def, &any));
        return any ? DND_OK : refuse(s, DND_E_NOT_FOUND, "effect_not_present", c->def, c->target, 0);
    }
    if (c->type == DND_CMD_EXPOSE)
        return expose(s, c->target, c->def, imax(c->a, 1), c->b, c->actor);
    if (c->def == s->db->wk.exhaustion)
        return add_exhaustion(s, c->target, imax(c->c, 1), 0);
    const apply_args a = {.def = c->def, .source = c->actor != 0 ? c->actor : c->target, .seconds = c->a,
                          .dc = c->b > 0 ? c->b : dc_of_source(s, c->actor), .no_cast = true};
    return eff_apply(s, c->target, &a, nullptr);
}

static status dismiss(session *s, const dnd_command *c)
{
    const bool master = c->actor == 0; // the game master may end anything
    if (!master) {
        ent *e;
        TRY(need_entity(s, c->actor, &e));
        if (has_flag(s, e, FL_CANT_ACT))
            return refuse(s, DND_E_INCAPACITATED, "incapacitated", 0, c->actor, 0);
    }
    const effect *f = c->a == 0 ? eff_get(&s->w, c->item) : nullptr;
    if (f != nullptr) {
        // One may end spells one has cast, and what one has laid upon oneself.
        if ((!master && (f->source != c->actor || (f->cast == 0 && f->owner != c->actor))) ||
            (f->state & (EFS_PERMANENT | EFS_ITEM)))
            return refuse(s, DND_E_REQUIREMENT, "not_yours_to_end", f->def, c->actor, 0);
        return f->cast != 0 ? cast_end(s, f->cast) : eff_remove(s, c->item);
    }
    const zone *z = zone_get(&s->w, (zone_id)c->a);
    if (z == nullptr || (c->actor != 0 && z->source != c->actor))
        return refuse(s, DND_E_NOT_FOUND, "nothing_to_end", 0, c->actor, 0);
    return z->cast != 0 ? cast_end(s, z->cast) : zone_remove(s, z->h.id);
}

static status copy_spell(session *s, const dnd_command *c)
{
    ent *e;
    TRY(need_entity(s, c->actor, &e));
    for (u32 i = 0; i < e->n_cls; i++) {
        const caster_spec *k = caster_spec_of(s, e, e->cls[i].cls);
        if (k == nullptr || !k->spellbook)
            continue;
        const spell_def *sp = db_spell(s->db, c->def);
        if (db_def(s->db, c->def)->kind != K_SPELL || !on_class_list(s, c->def, k->list) || sp->level < 1 ||
            sp->level > max_spell_level(s, e, e->cls[i].cls))
            return refuse(s, DND_E_REQUIREMENT, "cannot_copy_spell", c->def, c->actor, 0);
        const def_id cls = e->cls[i].cls; // 2 hours and 50 GP per spell level
        if (c->item != 0) { // from a scroll, which is lost whether or not the copy succeeds
            const item *scroll = item_get(&s->w, c->item);
            if (scroll == nullptr || scroll->owner != c->actor || scroll->spell != c->def)
                return refuse(s, DND_E_NOT_FOUND, "no_such_scroll", c->def, c->actor, 0);
            bool ok = false;
            TRY(ability_check(s, c->actor, 3, db_index(s->db, s->db->wk.arcana), 0, 10 + sp->level, 0, c->def, 0, &ok,
                              nullptr));
            TRY(take_item(s, c->item, 1));
            if (!ok)
                return DND_OK;
        }
        TRY(change_money(s, c->actor, -(i64)sp->level * 5'000));
        TRY(pass_time(s, (i64)sp->level * 7'200));
        return learn_spell(s, c->actor, c->def, cls, KN_BOOK, k->ability, PER_NONE);
    }
    return refuse(s, DND_E_REQUIREMENT, "has_no_spellbook", c->def, c->actor, 0);
}

static status release_grapple(session *s, const dnd_command *c)
{
    ent *t;
    TRY(need_entity(s, c->target, &t));
    const eff_id id = eff_find(s, t, s->db->wk.grappled, c->actor);
    return id != 0 ? eff_remove(s, id) : refuse(s, DND_E_NOT_FOUND, "not_grappling", 0, c->target, 0);
}

// --- dispatch --------------------------------------------------------------------------------------------------------
static status dispatch(session *s, const dnd_command *c)
{
    ent *e = nullptr;
    step_forward(s, c->actor);
    switch ((dnd_command_type)c->type) {
    case DND_CMD_MAP: return make_map(s, c);
    case DND_CMD_TERRAIN: return set_terrain(s, c);
    case DND_CMD_ZONE: return zone_command(s, c);
    case DND_CMD_SPAWN: return spawn_command(s, c);
    case DND_CMD_CREATE_CHARACTER: return create_character(s, c);
    case DND_CMD_PLACE: {
        TRY(need_entity(s, c->actor != 0 ? c->actor : c->target, &e));
        point p = to_point(s, c->point, e->h.id);
        TRY(need_map(s, p));
        p.z = (i16)imax(p.z, height_at(s, p));
        if (!can_stand(s, e, p, false))
            return refuse(s, DND_E_BLOCKED, "space_is_occupied", 0, e->h.id, 0);
        e->flying = in_the_air(s, p);
        if (e->pos.map != MAP_ELSEWHERE)
            EMIT(s, MOVED, moved, 0, .who = e->h.id, .from = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0},
                 .to = {p.x, p.y, p.z, p.map, 0}, .mode = "placed");
        TRY(relocate(s, e->h.id, p, true));
        return weather_sweep(s, p.map);
    }
    case DND_CMD_REMOVE:
        TRY(need_entity(s, c->target, &e));
        return remove_entity(s, c->target);
    case DND_CMD_SET: return c->text != nullptr ? set_property(s, c) : DND_E_ARG;
    case DND_CMD_OPTION: {
        const def_id d = c->text != nullptr ? db_find(s->db, K_OPTION, c->text) : c->def;
        if (d == 0 || db_index(s->db, d) >= MAX_OPTIONS)
            return refuse(s, DND_E_ARG, "unknown_option", 0, 0, 0);
        s->w.hdr->options[db_index(s->db, d)] = c->a;
        return DND_OK;
    }
    case DND_CMD_FORCE_DICE:
        if (c->target_count == 0)
            s->w.hdr->forced_n = 0;
        for (u32 i = 0; i < c->target_count && s->w.hdr->forced_n < MAX_FORCED; i++)
            s->w.hdr->forced[s->w.hdr->forced_n++] = (u8)c->targets[i];
        return DND_OK;

    case DND_CMD_START_COMBAT: return start_combat(s, c);
    case DND_CMD_END_COMBAT: return end_combat(s);
    case DND_CMD_JOIN_COMBAT:
        TRY(need_entity(s, c->target != 0 ? c->target : c->actor, &e));
        return join_combat(s, e->h.id);
    case DND_CMD_END_TURN: return end_turn(s, c->actor);
    case DND_CMD_FACE: return face_command(s, c);
    case DND_CMD_MOVE: return move_command(s, c);
    case DND_CMD_ATTACK: return attack_command(s, c);
    case DND_CMD_USE: return use_action(s, c->actor, c->def, c);
    case DND_CMD_CAST: return cast_spell(s, c->actor, c->def, c);
    case DND_CMD_READY: return ready_command(s, c);
    case DND_CMD_TRIGGER_READY: return release_ready(s, c->actor, c, nullptr);
    case DND_CMD_STAND: return stand_up(s, c->actor);
    case DND_CMD_DROP_PRONE: {
        TRY(need_entity(s, c->actor, &e));
        TRY(need_turn(s, e));
        if (speed_of(s, e, MM_WALK) == 0)
            return refuse(s, DND_E_NO_MOVEMENT, "speed_is_zero", 0, c->actor, 0);
        const apply_args a = {.def = s->db->wk.prone, .source = c->actor, .no_cast = true};
        return eff_apply(s, c->actor, &a, nullptr);
    }
    case DND_CMD_MOUNT:
    case DND_CMD_DISMOUNT: return mount_command(s, c);
    case DND_CMD_LAND: return land(s, c->actor);
    case DND_CMD_RELEASE: return release_grapple(s, c);
    case DND_CMD_END_CONCENTRATION:
        TRY(need_entity(s, c->actor, &e));
        return end_concentration(s, c->actor);
    case DND_CMD_DISMISS: return dismiss(s, c);

    case DND_CMD_GIVE_ITEM:
    case DND_CMD_TRANSFER:
    case DND_CMD_PICK_UP:
    case DND_CMD_STOW:
    case DND_CMD_EQUIP:
    case DND_CMD_UNEQUIP:
    case DND_CMD_ATTUNE:
    case DND_CMD_END_ATTUNEMENT:
    case DND_CMD_IDENTIFY:
    case DND_CMD_LIGHT_ITEM:
    case DND_CMD_BUY:
    case DND_CMD_SELL: return item_command(s, c);
    case DND_CMD_CRAFT:
    case DND_CMD_SCRIBE: return craft(s, c);

    case DND_CMD_SHORT_REST: return short_rest(s, c);
    case DND_CMD_LONG_REST: return long_rest(s, c);
    case DND_CMD_ADVANCE_TIME: return pass_time(s, c->a);
    case DND_CMD_TRAVEL: return travel(s, c);
    case DND_CMD_CONSUME: return consume(s, c);

    case DND_CMD_AWARD_XP: return award_xp(s, c);
    case DND_CMD_LEVEL_UP: return level_up(s, c->actor, c->def, c->a != 0);
    case DND_CMD_PREPARE: return prepare_spells(s, c);
    case DND_CMD_COPY_SPELL: return copy_spell(s, c);
    case DND_CMD_INSPIRE:
        bool somebody = false;
        TRY(need_entity(s, c->target, &e));
        const u32 decisions = s->decision_no;
        TRY(give_inspiration(s, c->target, 0, &somebody));
        return somebody || s->decision_no != decisions
                   ? DND_OK
                   : refuse(s, DND_E_ALREADY, "already_inspired", 0, c->target, 0);

    case DND_CMD_CHECK: return c->text != nullptr ? check_command(s, c) : DND_E_ARG;
    case DND_CMD_SAVE: return c->text != nullptr ? save_command(s, c) : DND_E_ARG;
    case DND_CMD_DAMAGE:
    case DND_CMD_HEAL: return harm_command(s, c);
    case DND_CMD_EXPOSE:
    case DND_CMD_APPLY:
    case DND_CMD_UNAPPLY: return apply_command(s, c);
    case DND_CMD_KILL:
        TRY(need_entity(s, c->target, &e));
        return kill_entity(s, c->target, c->actor, 0);
    case DND_CMD_REVIVE:
        TRY(need_entity(s, c->target, &e));
        return revive_entity(s, c->target, imax(c->a, 1));
    case DND_CMD_TELEPORT:
        TRY(need_entity(s, c->target, &e));
        TRY(need_map(s, to_point(s, c->point, c->target)));
        return teleport(s, c->target, to_point(s, c->point, c->target));
    case DND_CMD_PUSH:
        TRY(need_entity(s, c->target, &e));
        point origin = to_point(s, c->point, c->target);
        if (!c->has_point) {
            TRY(need_entity(s, c->actor, &e));
            origin = e->pos;
        }
        return push_entity(s, c->target, origin, iabs(c->a), c->a < 0);
    case DND_CMD_ROLL: return roll_command(s, c);
    case DND_CMD_ROLL_TABLE:
        if (db_def(s->db, c->def)->kind != K_TABLE)
            return refuse(s, DND_E_ARG, "not_a_table", c->def, 0, 0);
        return roll_table(s, c->actor, c->def, nullptr, nullptr, nullptr);
    case DND_CMD_NONE:
    case DND_CMD_COUNT: break;
    }
    return DND_E_ARG;
}

// The dead and the vanished don't end their turns: the fight goes on without them.
static bool turn_is_orphaned(session *s)
{
    const combat_state *c = &s->w.hdr->combat;
    const ent *e = c->active ? E(s, current_turn(s)) : nullptr;
    if (!c->active || (e != nullptr && !e->dead))
        return false;
    for (u32 i = 0; i < c->n; i++) {
        const ent *o = E(s, c->order[i]);
        if (o != nullptr && !o->dead && o->in_combat)
            return true; // somebody is left to take the next one
    }
    return false;
}

status execute(session *s, const dnd_command *c)
{
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (!s->w.hdr->combat.active || !e->in_combat)
            e->turn.reaction_used = false; // some time has passed since the last command
    TRY(dispatch(s, c));
    TRY(react_now(s));
    TRY(watch_conditions(s));
    for (u32 i = 0; i < MAX_ORDER && turn_is_orphaned(s); i++)
        TRY(end_turn(s, 0));
    return DND_OK;
}
