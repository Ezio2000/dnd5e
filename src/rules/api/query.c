// Script functions: arithmetic and questions about the world.
#include "rules/api/api.h"

// --- arithmetic ------------------------------------------------------------------------------------------------------
FN(roll)
{
    const dice_t d = a[0];
    const i32 n = imin(dice_n(d), 100);
    u8 r[100];
    TRY(roll_many(c->s, actor_of(c), "roll", n, imax(dice_sides(d), 1), r));
    i32 faces = 0;
    for (i32 i = 0; i < n; i++)
        faces += r[i];
    const i32 v = dice_sum(d, faces);
    if (n > 0)
        emit_event(c->s, &(dnd_event){.type = DND_EV_DICE, .cause = cause_of(c), .rolls = r, .roll_count = (u32)n,
                                      .u.dice = {.purpose = "roll", .who = actor_of(c), .sides = dice_sides(d),
                                                 .bonus = dice_bonus(d), .total = v}});
    *ret = v;
    return DND_OK;
}
FN(f_min) { *ret = i64_min(a[0], a[1]); return DND_OK; }
FN(f_max) { *ret = i64_max(a[0], a[1]); return DND_OK; }
FN(f_abs) { *ret = a[0] < 0 ? -a[0] : a[0]; return DND_OK; }
FN(half) { *ret = dice_with_flags(a[0], DF_HALF); return DND_OK; }
FN(maximized) { *ret = dice_with_flags(a[0], DF_MAX); return DND_OK; }
FN(no_crit) { *ret = dice_with_flags(a[0], DF_NO_CRIT); return DND_OK; }
FN(typed) { *ret = dice_with_type(a[0], (u32)a[1]); return DND_OK; }
FN(dice) { *ret = dice_make((i32)a[0], (i32)a[1], 0); return DND_OK; }
FN(count)
{
    const i64 *items;
    *ret = list_get(c->s, a[0], &items);
    return DND_OK;
}

FN(random_of)
{
    const i64 *items;
    const u32 n = list_get(c->s, a[0], &items);
    i32 r = 1;
    if (n > 1)
        TRY(roll_die(c->s, actor_of(c), "random", (i32)umin(n, 255), &r));
    *ret = n > 0 ? items[r - 1] : 0;
    return DND_OK;
}
FN(exploding) // rolls n dice; each maximum adds another die, up to `extra` of them
{
    u8 r[100];
    i32 n = iclamp((i32)a[0], 0, 100), sum = 0, extra = (i32)a[2];
    const i32 sides = iclamp((i32)a[1], 1, 255);
    TRY(roll_many(c->s, actor_of(c), "damage", n, sides, r));
    for (i32 i = 0; i < n; i++) {
        sum += r[i];
        if (r[i] == sides && extra > 0 && n < (i32)countof(r)) {
            extra--;
            TRY(roll_many(c->s, actor_of(c), "damage", 1, sides, &r[n++]));
        }
    }
    emit_event(c->s, &(dnd_event){.type = DND_EV_DICE, .cause = cause_of(c), .rolls = r, .roll_count = (u32)n,
                                  .u.dice = {.purpose = "damage", .who = actor_of(c), .sides = sides, .total = sum}});
    *ret = dice_make(0, 0, sum);
    return DND_OK;
}

// --- questions about creatures ---------------------------------------------------------------------------------------
FN(mod)
{
    ent *e = who(c, a[1] != 0 ? a[1] : c->self);
    *ret = e != nullptr ? ability_mod(c->s, e, (u32)a[0]) : 0;
    return DND_OK;
}
FN(score)
{
    ent *e = who(c, a[1] != 0 ? a[1] : c->self);
    *ret = e != nullptr ? ability_score(c->s, e, (u32)a[0]) : 0;
    return DND_OK;
}
FN(base_score)
{
    const ent *e = who(c, a[1] != 0 ? a[1] : c->self);
    *ret = e == nullptr || a[0] >= MAX_ABILITIES ? 0
           : e->form != 0                        ? db_monster(c->s->db, e->form)->ability[a[0]]
                                                 : e->ability[a[0]];
    return DND_OK;
}
FN(trained_with) // every Martial weapon, all Medium armor, ...
{
    static const char *const armors[] = {"", "light_armor", "medium_armor", "heavy_armor", "shields"};
    ent *e = who(c, a[0]);
    const sv what = sv_from(db_str(c->s->db, (str_id)a[1]));
    if (e == nullptr)
        return DND_OK;
    derive(c->s, e);
    for (u32 i = 1; i < countof(armors); i++)
        if (sv_is(what, armors[i])) {
            *ret = e->monster != 0 || (e->d.armor_prof & (1u << i));
            return DND_OK;
        }
    const u32 kind = sv_is(what, "simple") ? WP_SIMPLE : WP_MARTIAL;
    *ret = weapon_proficient(c->s, e, 0, kind | WP_MELEE) && weapon_proficient(c->s, e, 0, kind | WP_RANGED);
    return DND_OK;
}
FN(hands_free)
{
    ent *e = who(c, a[0] != 0 ? a[0] : c->self);
    *ret = e != nullptr ? free_hands(c->s, e) : 0;
    return DND_OK;
}
FN(hit_die_of) // the largest
{
    const ent *e = who(c, a[0] != 0 ? a[0] : c->self);
    if (e != nullptr && e->monster != 0)
        *ret = dice_sides(db_monster(c->s->db, e->monster)->hp);
    for (u32 i = 0; e != nullptr && i < e->n_cls; i++)
        *ret = i64_max(*ret, DB_GET(c->s->db, class, e->cls[i].cls)->hit_die);
    return DND_OK;
}
FN(immune_to)
{
    ent *e = who(c, a[0]);
    *ret = e != nullptr && (damage_mask(c->s, e, ST_IMMUNE, nullptr) & bit64((u64)a[1] & 63)) != 0;
    return DND_OK;
}
FN(resists)
{
    ent *e = who(c, a[0]);
    *ret = e != nullptr && ((damage_mask(c->s, e, ST_RESIST, nullptr) | damage_mask(c->s, e, ST_IMMUNE, nullptr)) &
                            bit64((u64)a[1] & 63)) != 0;
    return DND_OK;
}
FN(is_species)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr && e->species == (def_id)a[1];
    return DND_OK;
}
FN(wears)
{
    const ent *e = who(c, a[0]);
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0;) {
        const item *i = item_get(&c->s->w, id);
        *ret |= i->def == (def_id)a[1] && (i->slot != SLOT_NONE || db_item(c->s->db, i->def)->slot == SLOT_CARRIED) &&
                item_works(c->s, i);
        id = i->next;
    }
    return DND_OK;
}
FN(has)
{
    ent *e = who(c, a[0]);
    const def_id d = (def_id)a[1];
    if (e == nullptr)
        return DND_OK;
    if (db_def(c->s->db, d)->cat != CAT_CONDITION) {
        *ret = eff_find(c->s, e, d, (ent_id)a[2]) != 0;
        return DND_OK;
    }
    if (a[2] == 0) {
        *ret = has_cond(c->s, e, d);
        return DND_OK;
    }
    effect *f;
    def_id def;
    for (eff_iter it = eff_begin(c->s, e); eff_next(&it, &f, &def) != nullptr;)
        *ret |= def == d && f != nullptr && f->source == (ent_id)a[2]; // imposed directly or by an effect
    return DND_OK;
}
FN(effect_on)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? eff_find(c->s, e, (def_id)a[1], (ent_id)a[2]) : 0;
    return DND_OK;
}
FN(tagged)
{
    ent *e = who(c, a[0]);
    *ret = e != nullptr && has_tagged_effect(c->s, e, db_str(c->s->db, (str_id)a[1]));
    return DND_OK;
}
FN(effect_tagged)
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    effect *f;
    def_id def;
    for (eff_iter it = eff_begin(c->s, e); eff_next(&it, &f, &def) != nullptr;)
        if (f != nullptr && *ret == 0 && db_has_tag(c->s->db, def, (str_id)a[1]))
            *ret = f->h.id;
    return DND_OK;
}
FN(is_evil)
{
    const ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    if (e->alignment != 0) {
        *ret = e->alignment % 3 == 0;
        return DND_OK;
    }
    const sv text = e->monster != 0 ? sv_from(db_str(c->s->db, db_monster(c->s->db, e->monster)->alignment)) : (sv){};
    *ret = text.n >= 4 && sv_is((sv){text.p + text.n - 4, 4}, "Evil");
    return DND_OK;
}
FN(is_kind) // creature tags of the stat block: "goblinoid", "shapechanger"...
{
    const ent *e = who(c, a[0]);
    if (e == nullptr || e->monster == 0)
        return DND_OK;
    const monster_def *m = db_monster(c->s->db, e->monster);
    for (u32 i = 0; i < m->tags.n; i++)
        *ret |= m->tags.p[i] == (def_id)a[1];
    return DND_OK;
}
FN(distance)
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    *ret = x != nullptr && y != nullptr ? distance_ft(c->s, x, y) : INT32_MAX;
    return DND_OK;
}
FN(distance_to)
{
    ent *x = who(c, a[0]);
    *ret = x != nullptr ? distance_point(c->s, x, point_unpack(a[1])) : INT32_MAX;
    return DND_OK;
}
FN(feet_between) { *ret = point_distance(c->s, point_unpack(a[0]), point_unpack(a[1])); return DND_OK; }
FN(dead_for)
{
    const ent *e = who(c, a[0]);
    if (e != nullptr && e->dead)
        *ret = (e->preserved_at != 0 ? e->preserved_at : c->s->w.hdr->time) - e->died_at;
    return DND_OK;
}
FN(side_of) // -1 or 1 for the two sides of a wall (inside and outside of a ring), 0 on the line itself
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    const ent *e = who(c, a[1]);
    if (z == nullptr || e == nullptr)
        return DND_OK;
    const enum grid_kind g = grid_of(&c->s->w, z->pos.map);
    const spot v = from_to(spot_of(g, z->pos), spot_of(g, e->pos)), d = bearing(g, z->dir_x, z->dir_y);
    if (z->shape == AREA_WALL) {
        const i64 aside = cross(v, d), near = 5 / cell_ft(g);
        *ret = aside * aside <= near * near * dot(g, d, d) ? 0 : aside < 0 ? -1 : 1;
        return DND_OK;
    }
    const i64 r = z->size / cell_ft(g), v2 = dot(g, v, v); // a ring half as wide as the area, in half cells
    const i64 inner = i64_max(r - 10 / cell_ft(g), 0);
    *ret = v2 > unit2(g) * r * r ? 1 : v2 > unit2(g) * inner * inner ? 0 : -1;
    return DND_OK;
}
FN(senses_truly) // perceives by Blindsight or Truesight, which illusions don't fool
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    if (x == nullptr || y == nullptr)
        return DND_OK;
    const i32 d = distance_ft(c->s, x, y);
    *ret = in_sight_line(c->s, x, y) &&
           (d <= sense_range(c->s, x, ST_BLINDSIGHT) || d <= sense_range(c->s, x, ST_TRUESIGHT));
    return DND_OK;
}
FN(sees_point)
{
    ent *x = who(c, a[0]);
    *ret = x != nullptr && can_see_point(c->s, x, point_unpack(a[1]));
    return DND_OK;
}
FN(bears_magic)
{
    const ent *e = who(c, a[0]);
    for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0 && *ret == 0;) {
        const effect *f = eff_get(&c->s->w, id);
        *ret = (f->state & (EFS_MAGICAL | EFS_ITEM)) == EFS_MAGICAL;
        id = f->next;
    }
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0 && *ret == 0;) {
        const item *i = item_get(&c->s->w, id);
        *ret = i->bonus > 0 || db_item(c->s->db, i->def)->rarity != RARITY_NONE;
        id = i->next;
    }
    return DND_OK;
}
FN(away)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr && e->pos.map == MAP_ELSEWHERE;
    return DND_OK;
}
FN(in_storm)
{
    const ent *e = who(c, a[0]);
    const map_rec *m = e != nullptr ? map_info(&c->s->w, e->pos.map) : nullptr;
    *ret = m != nullptr && m->strong_wind && m->heavy_rain;
    return DND_OK;
}
FN(occupied)
{
    const point p = point_unpack(a[0]);
    const terrain_def *t = terrain_at(c->s, p);
    *ret = (t != nullptr && t->blocks_move) || entity_at(c->s, p, 0) != 0;
    return DND_OK;
}
FN(in_sunlight_)
{
    ent *e = who(c, a[0]);
    *ret = e != nullptr && in_sunlight(c->s, e);
    return DND_OK;
}
FN(movement_left_)
{
    ent *e = who(c, a[0]);
    *ret = e == nullptr ? 0 : e->in_combat ? movement_left(c->s, e, MM_WALK) : speed_of(c->s, e, MM_WALK);
    return DND_OK;
}
FN(stored_dice) { *ret = a[0]; return DND_OK; }
FN(on_terrain)
{
    const ent *e = who(c, a[0]);
    const cell *k = e != nullptr ? map_cell(&c->s->w, e->pos.map, e->pos.x, e->pos.y) : nullptr;
    *ret = k != nullptr && k->terrain == a[1];
    return DND_OK;
}
FN(terrain_near)
{
    const point p = point_unpack(a[0]);
    const enum grid_kind g = grid_of(&c->s->w, p.map);
    const i32 r = (i32)iclamp(sat_i32(a[2]), 0, 1'000) / cell_ft(g);
    for (i32 y = p.y - r; y <= p.y + r && *ret == 0; y++)
        for (i32 x = p.x - r; x <= p.x + r && *ret == 0; x++) {
            const cell *k = map_cell(&c->s->w, p.map, x, y);
            const point q = {.x = (i16)x, .y = (i16)y};
            *ret = k != nullptr && k->terrain == a[1] && steps_between(g, p, one_cell(g), q, one_cell(g)) <= r;
        }
    return DND_OK;
}
FN(never_sleeps)
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    derive(c->s, e);
    *ret = has_flag(c->s, e, FL_NO_SLEEP) ||
           (e->d.cond_immune & bit64(db_index(c->s->db, c->s->db->wk.exhaustion))) != 0;
    return DND_OK;
}
FN(imposes)
{
    const effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    *ret = f != nullptr && (conditions_of(c->s->db, f->def) & bit64(db_index(c->s->db, (def_id)a[1]))) != 0;
    return DND_OK;
}
FN(marked)
{
    const effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    *ret = f != nullptr && db_has_tag(c->s->db, f->def, (str_id)a[1]);
    return DND_OK;
}
FN(in_same_zone)
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    const zone *z = zone_get(&c->s->w, (zone_id)a[2]);
    *ret = x != nullptr && y != nullptr && z != nullptr && zone_covers(c->s, z, x) && zone_covers(c->s, z, y);
    return DND_OK;
}
FN(flagged)
{
    static const char *const names[] = {
#define X(n, s) s,
        FLAG_LIST(X)
#undef X
    };
    ent *e = who(c, a[0]);
    for (u32 k = 0; e != nullptr && k < FL_COUNT; k++)
        if (sv_is(sv_from(names[k]), db_str(c->s->db, (str_id)a[1])))
            *ret = has_flag(c->s, e, (flag_id)k);
    return DND_OK;
}
FN(sees)
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    *ret = x != nullptr && y != nullptr && can_see(c->s, x, y);
    return DND_OK;
}
FN(in_line_of_sight)
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    *ret = x != nullptr && y != nullptr && in_sight_line(c->s, x, y);
    return DND_OK;
}
FN(hears)
{
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    *ret = x != nullptr && y != nullptr && can_hear(c->s, x, y);
    return DND_OK;
}
FN(ally)
{
    const ent *x = who(c, a[0]), *y = who(c, a[1]);
    *ret = x != nullptr && y != nullptr && is_ally(c->s, x, y);
    return DND_OK;
}
FN(enemy)
{
    const ent *x = who(c, a[0]), *y = who(c, a[1]);
    *ret = x != nullptr && y != nullptr && is_enemy(c->s, x, y);
    return DND_OK;
}
static status around(rctx *c, i64 center, i64 feet, u32 kind, i64 *ret)
{
    ent *e = who(c, center);
    ent_id ids[256];
    u32 n = 0;
    if (e != nullptr)
        FOR_ROWS(&c->s->w, TB_ENT, ent, o)
            if (o->h.id != e->h.id && !o->dead && o->kind == ENT_CREATURE && n < countof(ids) &&
                distance_ft(c->s, e, o) <= feet && !on_other_plane(c->s, e, o) &&
                (kind == 0 || (kind == 1 ? is_ally(c->s, e, o) : is_enemy(c->s, e, o))))
                ids[n++] = o->h.id;
    return give_ids(c, ids, n, ret);
}
FN(creatures_near) { return around(c, a[0], a[1], 0, ret); }
FN(objects_near)
{
    ent *e = who(c, a[0]);
    i64 all[MAX_TARGETS];
    u32 n = 0;
    FOR_ROWS(&c->s->w, TB_ENT, ent, o)
        if (e != nullptr && o->kind == ENT_OBJECT && !o->dead && o->h.id != e->h.id && n < countof(all) &&
            distance_ft(c->s, e, o) <= a[1] && !on_other_plane(c->s, e, o))
            all[n++] = o->h.id;
    return list_new(c->s, all, n, ret);
}
FN(creatures_with) // wherever they are
{
    i64 all[MAX_TARGETS];
    u32 n = 0;
    FOR_ROWS(&c->s->w, TB_ENT, ent, e)
        if (!e->dead && n < countof(all) && eff_find(c->s, e, (def_id)a[0], (ent_id)a[1]) != 0)
            all[n++] = e->h.id;
    return list_new(c->s, all, n, ret);
}
FN(sources_of) // whether these instances are active at the moment or not
{
    const ent *e = who(c, a[0]);
    i64 all[MAX_TARGETS];
    u32 n = 0;
    for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0 && n < countof(all);) {
        const effect *f = eff_get(&c->s->w, id);
        if (f->def == (def_id)a[1] && f->source != 0 && !(f->state & EFS_ENDING))
            all[n++] = f->source;
        id = f->next;
    }
    return list_new(c->s, all, n, ret);
}
FN(older)
{
    *ret = a[0] < a[1];
    return DND_OK;
}
FN(both)
{
    const i64 *x, *y;
    const u32 n = list_get(c->s, a[0], &x), m = list_get(c->s, a[1], &y);
    i64 all[MAX_TARGETS * 2];
    u32 k = 0;
    for (u32 i = 0; i < n + m && k < countof(all); i++) {
        const i64 v = i < n ? x[i] : y[i - n];
        bool dup = false;
        for (u32 j = 0; j < k; j++)
            dup |= all[j] == v;
        if (!dup)
            all[k++] = v;
    }
    return list_new(c->s, all, k, ret);
}
FN(grappled_by)
{
    i64 all[MAX_TARGETS];
    u32 n = 0;
    FOR_ROWS(&c->s->w, TB_EFFECT, effect, f)
        if (f->def == c->s->db->wk.grappled && f->source == (ent_id)a[0] && f->owner != f->source && n < countof(all))
            all[n++] = f->owner;
    return list_new(c->s, all, n, ret);
}
FN(carried_by)
{
    i64 all[MAX_TARGETS];
    u32 n = 0;
    FOR_ROWS(&c->s->w, TB_ENT, ent, e)
        if (e->carrier == (ent_id)a[0] && n < countof(all))
            all[n++] = e->h.id;
    return list_new(c->s, all, n, ret);
}
FN(summons_of)
{
    i64 all[MAX_TARGETS];
    u32 n = 0;
    FOR_ROWS(&c->s->w, TB_ENT, ent, e)
        if (e->summoner == (ent_id)a[0] && !e->dead && n < countof(all))
            all[n++] = e->h.id;
    return list_new(c->s, all, n, ret);
}
FN(allies_near) { return around(c, a[0], a[1], 1, ret); }
FN(enemies_near) { return around(c, a[0], a[1], 2, ret); }
// Those of a list who are on the same plane as a creature.
static u32 same_plane(session *s, ent *as, ent_id *ids, u32 n)
{
    u32 k = 0;
    for (u32 i = 0; i < n; i++)
        if (as == nullptr || !on_other_plane(s, as, E(s, ids[i])))
            ids[k++] = ids[i];
    return k;
}
FN(creatures_at)
{
    const area_inst area = {.shape = AREA_SPHERE, .origin = point_unpack(a[0]), .size = (i32)a[1]};
    ent_id ids[256];
    const u32 n = area_entities(c->s, &area, ids, countof(ids));
    return give_ids(c, ids, same_plane(c->s, who(c, actor_of(c)), ids, n), ret);
}
FN(creatures_in_cube)
{
    const area_inst area = {.shape = AREA_CUBE, .origin = point_unpack(a[0]), .size = imax((i32)a[1], 5)};
    ent_id ids[256];
    const u32 n = area_entities(c->s, &area, ids, countof(ids));
    return give_ids(c, ids, same_plane(c->s, who(c, actor_of(c)), ids, n), ret);
}
FN(types_in)
{
    i64 types[64];
    u32 n = 0;
    for (u32 i = 0; i < 64; i++)
        if ((u64)a[0] & bit64(i))
            types[n++] = i;
    return list_new(c->s, types, n, ret);
}
FN(creatures_in_line) // from a creature toward a point
{
    ent *e = who(c, a[0]);
    const point to = point_unpack(a[1]);
    ent_id ids[256];
    u32 n = 0;
    if (e != nullptr && (e->pos.x != to.x || e->pos.y != to.y)) {
        area_inst area = {.shape = AREA_LINE, .origin = e->pos, .size = (i32)a[2], .width = (i32)a[3]};
        direction_to(grid_of(&c->s->w, e->pos.map), e->pos, 1, to, &area.dir_x, &area.dir_y);
        n = area_entities(c->s, &area, ids, countof(ids));
        u32 k = 0;
        for (u32 i = 0; i < n; i++)
            if (ids[i] != e->h.id)
                ids[k++] = ids[i];
        n = k;
    }
    return give_ids(c, ids, same_plane(c->s, e, ids, n), ret);
}
FN(creatures_in)
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    ent_id ids[256];
    u32 n = 0;
    if (z != nullptr) {
        const area_inst area = zone_area(c->s, z);
        n = area_entities(c->s, &area, ids, countof(ids));
    }
    return give_ids(c, ids, n, ret);
}
FN(level_in)
{
    ent *e = who(c, a[1] != 0 ? a[1] : c->self);
    *ret = e != nullptr ? class_level_of(c->s, e, (def_id)a[0]) : 0;
    return DND_OK;
}
FN(col)
{
    const effect *f = eff_get(&c->s->w, c->eff);
    ent *e = who(c, c->self);
    if (f != nullptr && e != nullptr && f->origin != 0)
        *ret = db_column(c->s->db, f->origin, (str_id)a[0], class_level_of(c->s, e, f->origin));
    return DND_OK;
}
FN(proficient_in)
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    *ret = skill_proficient(c->s, e, (u32)a[1]);
    return DND_OK;
}
FN(understands)
{
    ent *listener = who(c, a[0]), *speaker = who(c, a[1]);
    if (listener == nullptr || speaker == nullptr)
        return DND_OK;
    derive(c->s, listener);
    derive(c->s, speaker);
    const i32 telepathy = sense_range(c->s, speaker, ST_TELEPATHY);
    *ret = (listener->d.languages & speaker->d.languages) != 0 ||
           (listener->d.languages != 0 && telepathy > 0 && telepathy >= distance_ft(c->s, speaker, listener));
    return DND_OK;
}
FN(speaks)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        derive(c->s, e);
        *ret = (e->d.languages & bit64((u32)a[1])) != 0;
    }
    return DND_OK;
}
FN(on_list)
{
    const ent *e = who(c, c->self);
    *ret = a[0] != 0 && on_class_list(c->s, (def_id)a[0], (def_id)a[1]);
    for (u32 row = e != nullptr ? e->spell_first : 0; row != 0;) { // learned through the class counts too
        const known_spell *k = row_at(&c->s->w, TB_KNOWN, row);
        *ret |= k->spell == a[0] && k->cls == a[1];
        row = k->next;
    }
    return DND_OK;
}
FN(speed_by)
{
    ent *e = who(c, a[1] != 0 ? a[1] : c->self);
    *ret = e != nullptr ? speed_of(c->s, e, (enum move_mode)a[0]) : 0;
    return DND_OK;
}
FN(base_speed)
{
    // Walking speed before bonuses: the right operand for "a Climb Speed equal to your Speed".
    ent *e = who(c, c->self);
    const monster_def *m = e != nullptr ? stat_block(c->s, e) : nullptr;
    if (e != nullptr)
        *ret = m != nullptr        ? m->speed[MM_WALK]
               : e->species != 0 ? DB_GET(c->s->db, species, e->species)->speed
                                 : 30;
    return DND_OK;
}
FN(chosen) // did the creature pick this damage type / skill for the given feature?
{
    const ent *e = who(c, c->self);
    const effect *f = eff_get(&c->s->w, c->eff);
    *ret = NO_INDEX;
    for (u32 row = e != nullptr && f != nullptr ? e->choice_first : 0; row != 0;) {
        const choice_rec *k = row_at(&c->s->w, TB_CHOICE, row);
        if (k->effect == (a[0] != 0 ? (def_id)a[0] : f->def)) {
            *ret = k->value; // the newest pick comes first
            break;
        }
        row = k->next;
    }
    return DND_OK;
}
FN(is_chosen)
{
    const ent *e = who(c, c->self);
    const effect *f = eff_get(&c->s->w, c->eff);
    for (u32 row = e != nullptr && f != nullptr ? e->choice_first : 0; row != 0;) {
        const choice_rec *k = row_at(&c->s->w, TB_CHOICE, row);
        *ret |= k->effect == f->def && a[0] != 0 && k->value == (u32)a[0];
        row = k->next;
    }
    return DND_OK;
}
FN(knows_mastery)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    def_id base = 0;
    if (i == nullptr)
        return DND_OK;
    *ret = weapon_of(c->s, i, &base)->mastery != 0 && has_choice(c->s, c->self, CH_MASTERY, base);
    return DND_OK;
}
FN(metal_gear) // wears metal armor or holds a metal weapon
{
    const ent *e = who(c, a[0]);
    static const enum item_slot hands[] = {SLOT_MAIN, SLOT_BOTH, SLOT_OFF};
    for (u32 k = 0; e != nullptr && k < (a[1] != 0 ? 1 : countof(hands)) && *ret == 0; k++) {
        const item *i = item_get(&c->s->w, equipped(c->s, e, a[1] != 0 ? SLOT_ARMOR : hands[k]));
        def_id base = 0;
        if (i != nullptr && weapon_of(c->s, i, &base) != nullptr)
            *ret = db_has_tag(c->s->db, base, str_find(&c->s->db->strings, SV("metal")));
    }
    return DND_OK;
}
FN(weapon_is) // property test on a weapon item: weapon_is(weapon, "light")
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    def_id base = 0;
    if (i == nullptr)
        return DND_OK;
    u32 props = weapon_of(c->s, i, &base)->wprops | db_item(c->s->db, i->def)->wprops;
    if (c->atk != nullptr && c->atk->item == i->h.id && (c->atk->wprops & WP_IMPROVISED))
        props = c->atk->wprops; // a bow swung like a club isn't a ranged weapon
    for (u32 k = 0; k < WPB_COUNT; k++)
        if (c->s->db->wprop_name[k] == (str_id)a[1])
            *ret = (props >> k) & 1;
    return DND_OK;
}
FN(check_with)
{
    *ret = c->test->tool != 0 && c->test->tool == (def_id)a[0];
    return DND_OK;
}
FN(carries_flame)
{
    const ent *e = who(c, a[0]);
    const str_id flame = str_find(&c->s->db->strings, SV("open_flame"));
    for (const item *i = e != nullptr ? item_get(&c->s->w, e->item_first) : nullptr; i != nullptr;
         i = item_get(&c->s->w, i->next))
        *ret |= i->lit && db_has_tag(c->s->db, i->def, flame);
    return DND_OK;
}
FN(snuff)
{
    const ent *e = who(c, a[0]);
    const str_id flame = str_find(&c->s->db->strings, SV("open_flame"));
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0;) {
        const item *i = item_get(&c->s->w, id);
        const item_id next = i->next;
        if (i->lit && (db_has_tag(c->s->db, i->def, flame) || (a[1] != 0 && db_item(c->s->db, i->def)->burn_s != 0)))
            TRY(put_out(c->s, id));
        id = next;
    }
    return DND_OK;
}
FN(toggle_hood)
{
    item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i != nullptr) {
        i->hooded = !i->hooded;
        *ret = i->hooded;
    }
    return DND_OK;
}
FN(item_is)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    *ret = i != nullptr && (i->def == (def_id)a[1] || i->base == (def_id)a[1]);
    return DND_OK;
}
FN(item_weight_)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    *ret = i != nullptr ? item_weight(c->s, i) / 100 : 0;
    return DND_OK;
}
FN(held)
{
    const ent *e = who(c, a[0] != 0 ? a[0] : c->self);
    if (e == nullptr)
        return DND_OK;
    item_id id = equipped(c->s, e, a[1] != 0 ? SLOT_OFF : SLOT_MAIN);
    if (id == 0 && a[1] == 0)
        id = equipped(c->s, e, SLOT_BOTH);
    const item *i = item_get(&c->s->w, id);
    *ret = a[1] == 0 || (i != nullptr && db_item(c->s->db, i->def)->cat == ITEM_WEAPON) ? id : 0;
    return DND_OK;
}
FN(owns)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? find_item(c->s, e, (def_id)a[1]) : 0;
    return DND_OK;
}
FN(proficient_with)
{
    ent *e = who(c, a[0]);
    *ret = e != nullptr && item_proficient(c->s, e, (def_id)a[1]);
    return DND_OK;
}
FN(skilled_with)
{
    ent *e = who(c, a[0]);
    const item *i = item_get(&c->s->w, (item_id)a[1]);
    def_id def = 0;
    const item_def *d = i != nullptr ? weapon_of(c->s, i, &def) : nullptr;
    *ret = e != nullptr && d != nullptr && weapon_proficient(c->s, e, def, d->wprops);
    return DND_OK;
}
FN(rule) { *ret = c->s->w.hdr->options[db_index(c->s->db, (def_id)a[0]) % MAX_OPTIONS]; return DND_OK; }
FN(light_level)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? light_at(c->s, e->pos) : 3;
    return DND_OK;
}
FN(hour) { *ret = c->s->w.hdr->time / 3'600 % 24; return DND_OK; }

// --- table -----------------------------------------------------------------------------------------------------------
static const builtin TABLE[] = {
    // arithmetic
    {"roll", 0, "d:dice -> int", roll, "Rolls dice and announces the result."},
    {"min", 0, "a:int, b:int -> int", f_min, "Smaller of two numbers."},
    {"max", 0, "a:int, b:int -> int", f_max, "Larger of two numbers."},
    {"abs", 0, "a:int -> int", f_abs, "Absolute value."},
    {"half", 0, "d:dmg -> dmg", half, "The rolled result is halved."},
    {"maximized", 0, "d:dmg -> dmg", maximized, "Uses the maximum instead of rolling."},
    {"no_crit", 0, "d:dmg -> dmg", no_crit, "Dice that a Critical Hit doesn't double."},
    {"typed", 0, "d:dice, type:damage -> dmg", typed, "Dice with a computed damage type."},
    {"dice", 0, "n:int, sides:int -> dice", dice, "NdS from computed numbers."},
    {"count", 0, "l:ents -> int", count, "Number of entries in a list."},
    {"random_of", 0, "l:ents -> ent", random_of, "One entry of the list, chosen by a die."},
    {"exploding", 0, "n:int, sides:int, extra:int -> dice", exploding,
     "Rolls dice now; every maximum adds another die, up to `extra`. The result is a fixed number."},
    // questions
    {"mod", 0, "a:ability, of:ent=0 -> int", mod, "Ability modifier (of self by default)."},
    {"score", 0, "a:ability, of:ent=0 -> int", score, "Ability score."},
    {"trained_with", 0, "t:ent, what:str -> bool", trained_with,
     "Proficiency with all weapons or armor of a kind: simple, martial, light_armor, medium_armor, heavy_armor, shields."},
    {"hands_free", 0, "t:ent=0 -> int", hands_free, "Number of hands that hold nothing."},
    {"hit_die", 0, "t:ent=0 -> int", hit_die_of, "Sides of a creature's (largest) Hit Die."},
    {"immune_to", 0, "t:ent, d:damage -> bool", immune_to, "Has Immunity to a type of damage."},
    {"resists", 0, "t:ent, d:damage -> bool", resists, "Has Resistance or Immunity to a type of damage."},
    {"is_species", 0, "t:ent, s:species -> bool", is_species, "Belongs to a species of player characters."},
    {"base_score", 0, "a:ability, of:ent=0 -> int", base_score,
     "Ability score before items, spells and other effects."},
    {"wears", 0, "t:ent, d:itemdef -> bool", wears, "Has such an item equipped (and attuned, where needed)."},
    {"has", 0, "t:ent, what:effect, from:ent=0 -> bool", has, "Has a condition or effect, optionally from one source."},
    {"effect_on", 0, "t:ent, what:effect, from:ent=0 -> eff", effect_on, "The effect instance, or none."},
    {"tagged", 0, "t:ent, tag:str -> bool", tagged, "Has any effect with this tag."},
    {"effect_tagged", 0, "t:ent, tag:str -> eff", effect_tagged, "An effect with this tag, or none."},
    {"is_evil", 0, "t:ent -> bool", is_evil, "The creature's alignment is evil."},
    {"is_kind", 0, "t:ent, tag:tag -> bool", is_kind, "Stat block tag such as goblinoid or shapechanger."},
    {"distance", 0, "a:ent, b:ent -> int", distance, "Feet between two creatures."},
    {"distance_to", 0, "a:ent, p:point -> int", distance_to, "Feet between a creature and a point."},
    {"feet_between", 0, "p:point, q:point -> int", feet_between, "Feet between two points."},
    {"dead_for", 0, "t:ent -> int", dead_for, "Seconds since the creature died, not counting time preserved."},
    {"side_of", 0, "z:zone, t:ent -> int", side_of,
     "Side of a wall the creature is on: -1, 0 (in line) or 1. For round areas: inside, on or outside a ring half as wide."},
    {"senses_truly", 0, "a:ent, b:ent -> bool", senses_truly, "Perceives with Blindsight or Truesight."},
    {"sees_point", 0, "a:ent, p:point -> bool", sees_point, "Whether the creature can see a point."},
    {"bears_magic", 0, "t:ent -> bool", bears_magic, "Under a magical effect or carrying a magic item."},
    {"away", 0, "t:ent -> bool", away, "Currently on another plane or otherwise out of the scene."},
    {"in_storm", 0, "t:ent -> bool", in_storm, "Outdoors in strong wind and heavy rain."},
    {"occupied", 0, "p:point -> bool", occupied, "Something solid or a creature fills the space."},
    {"in_sunlight", 0, "t:ent -> bool", in_sunlight_, "Stands in sunlight, natural or magical."},
    {"on_terrain", 0, "t:ent, what:terrain -> bool", on_terrain, "Stands on this kind of terrain."},
    {"terrain_near", 0, "p:point, what:terrain, feet:int=5 -> bool", terrain_near,
     "There is such terrain within some feet of a point."},
    {"movement_left", 0, "t:ent -> int", movement_left_, "Feet of movement the creature has left this turn."},
    {"stored_dice", 0, "v:var -> dmg", stored_dice, "Reads dice kept in a variable."},
    {"never_sleeps", 0, "t:ent -> bool", never_sleeps, "Doesn't sleep, or is immune to Exhaustion."},
    {"imposes", 0, "e:eff, what:effect -> bool", imposes, "The effect confers this condition."},
    {"marked", 0, "e:eff, tag:str -> bool", marked,
     "The effect has this tag, given or by what it is: curse, poison..."},
    {"in_same_zone", 0, "a:ent, b:ent, z:zone -> bool", in_same_zone, "Both creatures are inside the zone."},
    {"flagged", 0, "t:ent, flag:str -> bool", flagged, "A behaviour flag is set for the creature."},
    {"can_see", 0, "a:ent, b:ent -> bool", sees, "Whether the first creature can see the second."},
    {"line_of_sight", 0, "a:ent, b:ent -> bool", in_line_of_sight, "Unobstructed line, ignoring light and eyes."},
    {"can_hear", 0, "a:ent, b:ent -> bool", hears, "Whether the first creature can hear the second."},
    {"is_ally", 0, "a:ent, b:ent -> bool", ally, "Same side (a creature is its own ally)."},
    {"is_enemy", 0, "a:ent, b:ent -> bool", enemy, "Opposing sides."},
    {"sources_of", 0, "t:ent, e:effect -> ents", sources_of, "Those from whom a creature has an effect."},
    {"older", 0, "a:ent, b:ent -> bool", older,
     "The first creature came into the game before the second: settles ties."},
    {"creatures_with", 0, "e:effect, from:ent=0 -> ents", creatures_with,
     "Everybody under an effect (of one source), even on other maps and planes."},
    {"objects_near", 0, "t:ent, feet:int -> ents", objects_near, "Objects within some distance."},
    {"creatures_near", 0, "t:ent, feet:int -> ents", creatures_near, "Other creatures within a distance."},
    {"both", 0, "a:ents, b:ents -> ents", both, "Two lists joined, without duplicates."},
    {"summons_of", 0, "t:ent -> ents", summons_of, "Creatures it has summoned."},
    {"grappled_by", 0, "t:ent -> ents", grappled_by, "Creatures it holds in a grapple."},
    {"carried_by", 0, "t:ent -> ents", carried_by, "Creatures attached to it or swallowed by it."},
    {"allies_near", 0, "t:ent, feet:int -> ents", allies_near, "Allies within a distance, not the creature itself."},
    {"enemies_near", 0, "t:ent, feet:int -> ents", enemies_near, "Enemies within a distance."},
    {"creatures_at", 0, "p:point, radius:int -> ents", creatures_at, "Creatures in a sphere."},
    {"creatures_in_cube", 0, "p:point, side:int -> ents", creatures_in_cube, "Creatures in a cube around a point."},
    {"types_in", 0, "set:int -> ints", types_in, "The creature types in a set made by `pick_creature_types`."},
    {"creatures_in_line", 0, "from:ent, to:point, length:int, width:int=5 -> ents", creatures_in_line,
     "Other creatures in a line that starts at a creature and points toward a place."},
    {"creatures_in", 0, "z:zone -> ents", creatures_in, "Creatures inside a zone."},
    {"level_in", 0, "k:class, of:ent=0 -> int", level_in, "Levels in a class."},
    {"col", CX_EFF, "name:str -> int", col, "Class table column at the current class level."},
    {"is_proficient", 0, "t:ent, s:skill -> bool", proficient_in, "Proficient in a skill."},
    {"speaks", 0, "t:ent, l:language -> bool", speaks, "Knows a language."},
    {"understands", 0, "t:ent, speaker:ent -> bool", understands,
     "Shares a language with somebody, or is reached by that creature's telepathy."},
    {"on_list", 0, "s:spell, k:class -> bool", on_list,
     "The spell is on the class list or was learned through the class."},
    {"speed_by", 0, "m:mode, of:ent=0 -> int", speed_by, "Speed for a movement mode."},
    {"base_speed", 0, "-> int", base_speed, "Own walking Speed before bonuses."},
    {"chosen", CX_EFF, "of:effect=0 -> var", chosen, "Value picked for this feature's latest choice."},
    {"is_chosen", CX_EFF, "x:var -> bool", is_chosen, "Whether this was picked for the feature, at any time."},
    {"knows_mastery", 0, "w:item -> bool", knows_mastery, "May use the weapon's mastery property."},
    {"check_with", CX_TEST, "what:itemdef -> bool", check_with,
     "The check at hand is made with the help of this item."},
    {"carries_flame", 0, "t:ent -> bool", carries_flame, "Carries something that burns with an open flame."},
    {"snuff", 0, "t:ent, all:bool=0", snuff, "Puts out the open flames a creature carries; all = lanterns too."},
    {"toggle_hood", 0, "i:item -> bool", toggle_hood,
     "Lowers or raises the hood of a lantern; true if it is down now."},
    {"metal_gear", 0, "t:ent, worn:bool=0 -> bool", metal_gear,
     "Holds a metal weapon or, if worn is true, wears metal armor."},
    {"weapon_is", 0, "w:item, prop:str -> bool", weapon_is, "Weapon property test."},
    {"item_is", 0, "i:item, d:itemdef -> bool", item_is, "Item is of this type."},
    {"item_weight", 0, "i:item -> int", item_weight_, "Pounds that one piece of it weighs."},
    {"held", 0, "t:ent=0, off:bool=0 -> item", held, "Weapon in the main hand, or the one in the other hand."},
    {"owns", 0, "t:ent, d:itemdef -> item", owns, "An item of this type the creature carries."},
    {"skilled_with", 0, "t:ent, w:item -> bool", skilled_with, "Is proficient with this very weapon."},
    {"proficient_with", 0, "t:ent, d:itemdef -> bool", proficient_with, "Proficiency with a tool, weapon or armor."},
    {"rule", 0, "o:option -> int", rule, "Value of a rules option."},
    {"light_level", 0, "t:ent -> int", light_level, "0 magical darkness, 1 dark, 2 dim, 3 bright."},
    {"hour_of_day", 0, "-> int", hour, "0 to 23."},
};
const builtin_table API_QUERY = {TABLE, countof(TABLE)};
