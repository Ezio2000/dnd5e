// Functions available to content scripts. The table at the end is the single source of truth: the
// compiler type-checks calls against it and tools/grimdoc prints it as the language reference.
#include "engine/session.h"
#include "lang/compile.h"

#define FN(name) static status name([[maybe_unused]] rctx *c, [[maybe_unused]] const i64 *a, \
                                    [[maybe_unused]] i64 *ret)

static ent *who(rctx *c, i64 id) { return E(c->s, (ent_id)id); }
static ent_id actor_of(const rctx *c) { return c->use != nullptr && !c->hook ? c->use->actor : c->self; }
static use_ctx *own_use(const rctx *c) { return c->hook ? nullptr : c->use; }

static def_id cause_of(const rctx *c)
{
    const use_ctx *u = own_use(c);
    if (u != nullptr)
        return u->spell != 0 ? u->spell : u->action;
    const effect *f = eff_get(&c->s->w, c->eff);
    if (f != nullptr)
        return f->def;
    const zone *z = zone_get(&c->s->w, c->zone);
    return z != nullptr ? z->def : 0;
}

static bool magic_now(const rctx *c)
{
    const use_ctx *u = own_use(c);
    if (u != nullptr)
        return u->spell != 0 || (u->act != nullptr && (u->act->flags & AF_MAGIC)) || u->from_item;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    return (f != nullptr && (f->state & EFS_MAGICAL)) || (z != nullptr && z->cast != 0);
}

static bool spell_now(const rctx *c)
{
    const use_ctx *u = own_use(c);
    if (u != nullptr)
        return u->spell != 0;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    const cast_rec *k = cast_get(&c->s->w, f != nullptr ? f->cast : z != nullptr ? z->cast : 0);
    return k != nullptr && k->spell != 0;
}

static ent_id dealer_of(const rctx *c)
{
    const use_ctx *u = own_use(c);
    return u != nullptr ? u->actor : c->source != 0 ? c->source : c->self;
}

static u32 ids_of(rctx *c, i64 list, ent_id *out, u32 cap)
{
    const i64 *items;
    const u32 n = umin(list_get(c->s, list, &items), cap);
    for (u32 i = 0; i < n; i++)
        out[i] = (ent_id)items[i];
    return n;
}

static status give_ids(rctx *c, const ent_id *ids, u32 n, i64 *ret)
{
    i64 v[256];
    n = umin(n, countof(v));
    for (u32 i = 0; i < n; i++)
        v[i] = ids[i];
    return list_new(c->s, v, n, ret);
}

// --- choices ----------------------------------------------------------------------------------------------------
// `choose` statements assemble their options in the scratch area; labels are string ids.
constexpr u32 CHOICE_MAX = 24;
FN(choice_begin)
{
    session *s = c->s;
    s->choice_key = a[0];
    s->choice_n = 0;
    const i64 blank[CHOICE_MAX] = {};
    i64 handle = 0;
    TRY(list_new(s, blank, CHOICE_MAX, &handle));
    s->choice_base = (u32)handle + 1;
    return DND_OK;
}
FN(choice_add)
{
    session *s = c->s;
    if (s->choice_n < CHOICE_MAX)
        s->scratch[s->choice_base + s->choice_n++] = a[1] != 0 ? a[0] : 0;
    return DND_OK;
}
FN(choice_ask)
{
    session *s = c->s;
    dnd_option o[CHOICE_MAX];
    u32 map[CHOICE_MAX], n = 0;
    for (u32 i = 0; i < s->choice_n; i++) {
        const str_id label = (str_id)s->scratch[s->choice_base + i];
        if (label == 0)
            continue;
        map[n] = i;
        o[n++] = (dnd_option){.label = db_str(s->db, label), .value = i};
    }
    *ret = -1;
    if (n == 0)
        return DND_OK;
    u32 pick = 0;
    TRY(ask_option(s, actor_of(c), db_str(s->db, (str_id)s->choice_key), cause_of(c), o, n, &pick));
    *ret = map[pick];
    return DND_OK;
}
FN(confirm)
{
    bool yes = false;
    TRY(ask_confirm(c->s, a[1] != 0 ? (ent_id)a[1] : actor_of(c), db_str(c->s->db, (str_id)a[0]), cause_of(c),
                    0, &yes));
    *ret = yes;
    return DND_OK;
}
FN(pick)
{
    ent_id list[256], out[MAX_TARGETS];
    const u32 n = ids_of(c, a[0], list, countof(list));
    u32 got = 0;
    if (n > 0) {
        const i32 max = imin(imin((i32)a[1], (i32)n), MAX_TARGETS);
        TRY(ask_entities(c->s, actor_of(c), a[2] != 0 ? db_str(c->s->db, (str_id)a[2]) : "choose_creatures",
                         cause_of(c), list, n, a[3] != 0 ? 0 : max, max, false, out, &got));
    }
    return give_ids(c, out, got, ret);
}
FN(pick_one)
{
    ent_id list[256], out[1] = {};
    const u32 n = ids_of(c, a[0], list, countof(list));
    u32 got = 0;
    if (n > 0)
        TRY(ask_entities(c->s, actor_of(c), a[1] != 0 ? db_str(c->s->db, (str_id)a[1]) : "choose_creature",
                         cause_of(c), list, n, 1, 1, false, out, &got));
    *ret = out[0];
    return DND_OK;
}
FN(pick_number)
{
    i32 v = (i32)a[0];
    TRY(ask_number(c->s, actor_of(c), a[2] != 0 ? db_str(c->s->db, (str_id)a[2]) : "choose_number", cause_of(c),
                   (i32)a[0], (i32)a[1], &v));
    *ret = v;
    return DND_OK;
}
static status pick_enum(rctx *c, i64 list, def_kind kind, const char *prompt, i64 *ret)
{
    const i64 *items;
    session *s = c->s;
    const u32 n = list_get(s, list, &items);
    dnd_option o[64];
    u32 k = 0;
    for (u32 i = 0; i < n && k < countof(o); i++) {
        const def_id d = s->db->enum_def[kind][items[i] & 63];
        o[k++] = (dnd_option){.label = db_id(s->db, d), .def = d, .value = items[i]};
    }
    for (u32 i = 0; n == 0 && i < s->db->by_kind[kind].len && k < countof(o); i++) {
        const def_id d = s->db->by_kind[kind].data[i];
        o[k++] = (dnd_option){.label = db_id(s->db, d), .def = d, .value = i};
    }
    u32 pick = 0;
    TRY(ask_option(s, actor_of(c), prompt, cause_of(c), o, k, &pick));
    *ret = o[pick].value;
    return DND_OK;
}
FN(pick_damage) { return pick_enum(c, a[0], K_DAMAGE, "damage_type", ret); }
FN(pick_ability) { return pick_enum(c, a[0], K_ABILITY, "ability", ret); }
FN(pick_skill) { return pick_enum(c, a[0], K_SKILL, "skill", ret); }
FN(pick_ctype) { return pick_enum(c, a[0], K_CTYPE, "creature_type", ret); }
FN(pick_effect)
{
    const i64 *items;
    session *s = c->s;
    const u32 n = list_get(s, a[0], &items);
    dnd_option o[32];
    u32 k = 0;
    for (u32 i = 0; i < n && k < countof(o); i++)
        o[k++] = (dnd_option){.label = db_id(s->db, (def_id)items[i]), .def = (def_id)items[i]};
    u32 pick = 0;
    TRY(ask_option(s, actor_of(c), a[1] != 0 ? db_str(s->db, (str_id)a[1]) : "choose_effect", cause_of(c), o, k,
                   &pick));
    *ret = o[pick].def;
    return DND_OK;
}
FN(pick_point)
{
    ent *e = who(c, actor_of(c));
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE) {
        *ret = e != nullptr ? point_pack(e->pos) : 0;
        return DND_OK;
    }
    const dnd_decision q = {.kind = DND_DECIDE_POINT, .entity = e->h.id, .prompt = "point", .def = cause_of(c),
                            .origin = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0}, .range = (i32)a[0]};
    i64 v[4] = {};
    u32 n = 0;
    TRY(ask(c->s, &q, v, 4, &n));
    const point p = {.x = (i16)v[0], .y = (i16)v[1], .z = (i16)(n > 2 ? v[2] : e->pos.z), .map = e->pos.map};
    if (distance_point(c->s, e, p) > a[0])
        return refuse(c->s, DND_E_RANGE, "out_of_range", cause_of(c), e->h.id, (i32)a[0]);
    if (a[1] != 0 && !can_see_point(c->s, e, p))
        return refuse(c->s, DND_E_NO_SIGHT, "cannot_see_point", cause_of(c), e->h.id, 0);
    *ret = point_pack(p);
    return DND_OK;
}
// Stat blocks of a creature type up to a Challenge Rating (in eighths): Wild Shape, Polymorph...
FN(pick_monster)
{
    session *s = c->s;
    const dnd_content *db = s->db;
    const u32 total = db->by_kind[K_MONSTER].len;
    dnd_option *o = arena_array(&s->tmp, dnd_option, total + 1);
    if (o == nullptr)
        return DND_E_NOMEM;
    u32 n = 0;
    for (u32 i = 0; i < total; i++) {
        const def_id id = db->by_kind[K_MONSTER].data[i];
        const monster_def *m = db_monster(db, id);
        if (m->ctype != a[0] || m->cr8 > a[1] || !m->has_cr || m->size > a[2] || m->is_object ||
            (a[3] == 0 && m->speed[MM_FLY] > 0))
            continue;
        o[n++] = (dnd_option){.label = db_id(db, id), .def = id, .value = id};
    }
    if (n == 0)
        return DND_OK;
    u32 pick = 0;
    TRY(ask_option(s, actor_of(c), "stat_block", cause_of(c), o, n, &pick));
    *ret = o[pick].def;
    return DND_OK;
}
FN(pick_form)
{
    session *s = c->s;
    const ent *e = who(c, c->self);
    dnd_option o[32];
    u32 n = 0, pick = 0;
    for (u32 row = e != nullptr ? e->choice_first : 0; row != 0 && n < countof(o);) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        if (k->kind == CH_FORM)
            o[n++] = (dnd_option){.label = db_id(s->db, k->value), .def = k->value, .value = k->value};
        row = k->next;
    }
    if (n == 0)
        return DND_OK;
    TRY(ask_option(s, c->self, "form", cause_of(c), o, n, &pick));
    *ret = o[pick].def;
    return DND_OK;
}
FN(pick_spell)
{
    session *s = c->s;
    const dnd_content *db = s->db;
    const u32 total = db->by_kind[K_SPELL].len;
    dnd_option *o = arena_array(&s->tmp, dnd_option, total + 1);
    if (o == nullptr)
        return DND_E_NOMEM;
    u32 n = 0, pick = 0;
    for (u32 i = 0; i < total; i++) {
        const def_id id = db->by_kind[K_SPELL].data[i];
        const spell_def *q = db_spell(db, id);
        if (q->level > a[1] || q->level < a[2] || q->act.cost == COST_REACTION ||
            !on_class_list(s, id, (def_id)a[0]))
            continue;
        o[n++] = (dnd_option){.label = db_id(db, id), .def = id, .value = id};
    }
    if (n == 0)
        return DND_OK;
    TRY(ask_option(s, actor_of(c), "spell", cause_of(c), o, n, &pick));
    *ret = o[pick].def;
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
FN(pick_item)
{
    // Items carried by the actor: 0 any, 1 weapons, 2 armor, 3 magic items, 4 nonmagical weapons.
    session *s = c->s;
    const ent *e = who(c, a[1] != 0 ? a[1] : actor_of(c));
    dnd_option o[128];
    u32 n = 0;
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0 && n < countof(o);) {
        const item *i = item_get(&s->w, id);
        def_id base = 0;
        const item_def *d = weapon_of(s, i, &base);
        const bool magic = db_item(s->db, i->def)->rarity != RARITY_NONE || i->bonus != 0;
        const bool fits = a[0] == 0   ? true
                          : a[0] == 1 ? d->cat == ITEM_WEAPON
                          : a[0] == 2 ? d->armor != ARMOR_NONE
                          : a[0] == 3 ? magic
                                      : d->cat == ITEM_WEAPON && !magic;
        if (fits)
            o[n++] = (dnd_option){.label = db_id(s->db, i->def), .def = i->def, .item = id};
        id = i->next;
    }
    if (n == 0)
        return DND_OK;
    u32 pick = 0;
    TRY(ask_option(s, actor_of(c), "item", cause_of(c), o, n, &pick));
    *ret = o[pick].item;
    return DND_OK;
}

// --- arithmetic ------------------------------------------------------------------------------------------------
FN(roll)
{
    i32 v = 0;
    const dice_t d = a[0];
    const i32 n = imin(dice_n(d), 100);
    u8 r[100];
    TRY(roll_many(c->s, actor_of(c), "roll", n, imax(dice_sides(d), 1), r));
    v = dice_bonus(d);
    for (i32 i = 0; i < n; i++)
        v += r[i];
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

// --- questions about creatures ----------------------------------------------------------------------------------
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
FN(has)
{
    ent *e = who(c, a[0]);
    const def_id d = (def_id)a[1];
    if (e == nullptr)
        return DND_OK;
    const bool condition = db_def(c->s->db, d)->cat == CAT_CONDITION;
    *ret = a[2] != 0   ? eff_find(c->s, e, d, (ent_id)a[2]) != 0
           : condition ? has_cond(c->s, e, d)
                       : eff_find(c->s, e, d, 0) != 0;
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
                distance_ft(c->s, e, o) <= feet &&
                (kind == 0 || (kind == 1 ? is_ally(c->s, e, o) : is_enemy(c->s, e, o))))
                ids[n++] = o->h.id;
    return give_ids(c, ids, n, ret);
}
FN(creatures_near) { return around(c, a[0], a[1], 0, ret); }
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
FN(creatures_at)
{
    const area_inst area = {.shape = AREA_SPHERE, .origin = point_unpack(a[0]), .size = (i32)a[1]};
    ent_id ids[256];
    return give_ids(c, ids, area_entities(c->s, &area, ids, countof(ids)), ret);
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
    derive(c->s, e);
    *ret = (e->d.skill_prof & bit64((u32)a[1])) != 0;
    const monster_def *m = stat_block(c->s, e);
    for (u32 i = 0; m != nullptr && i < m->skills.n; i++)
        *ret |= m->skills.p[i].skill == a[1];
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
FN(knows_mastery)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    def_id base = 0;
    if (i == nullptr)
        return DND_OK;
    *ret = weapon_of(c->s, i, &base)->mastery != 0 && has_choice(c->s, c->self, CH_MASTERY, base);
    return DND_OK;
}
FN(weapon_is) // property test on a weapon item: weapon_is(weapon, "light")
{
    static const char *const names[] = {
#define X(n, s) s,
        WPROP_LIST(X)
#undef X
    };
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    def_id base = 0;
    if (i == nullptr)
        return DND_OK;
    const u32 props = weapon_of(c->s, i, &base)->wprops;
    for (u32 k = 0; k < WPB_COUNT; k++)
        if (sv_is(sv_from(names[k]), db_str(c->s->db, (str_id)a[1])))
            *ret = (props >> k) & 1;
    return DND_OK;
}
FN(item_is)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    *ret = i != nullptr && (i->def == (def_id)a[1] || i->base == (def_id)a[1]);
    return DND_OK;
}
FN(held)
{
    const ent *e = who(c, a[0] != 0 ? a[0] : c->self);
    if (e == nullptr)
        return DND_OK;
    item_id id = equipped(c->s, e, SLOT_MAIN);
    if (id == 0)
        id = equipped(c->s, e, SLOT_BOTH);
    *ret = id;
    return DND_OK;
}
FN(owns)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? find_item(c->s, e, (def_id)a[1]) : 0;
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

// --- saving throws and checks -------------------------------------------------------------------------------------
// Potent Cantrip: cantrips deal half damage, and nothing else, to creatures that avoid them.
static bool potent_cantrip(rctx *c)
{
    use_ctx *u = own_use(c);
    ent *e = u != nullptr ? E(c->s, u->actor) : nullptr;
    return e != nullptr && u->sp != nullptr && u->sp->level == 0 && !c->hook &&
           has_tagged_effect(c->s, e, "potent_cantrip");
}
static bool glances_off(rctx *c, i64 target)
{
    const use_ctx *u = own_use(c);
    return u != nullptr && u->glancing != 0 && u->glancing == (ent_id)target;
}
static status save_one(rctx *c, i64 id, i64 ability, i64 dc, bool *ok, i32 *margin)
{
    save_req r = {.who = (ent_id)id, .ability = (u32)ability, .dc = dc >= 0 ? (i32)dc : dc_in(c),
                  .source = dealer_of(c), .cause = cause_of(c), .magic = magic_now(c), .spell = spell_now(c),
                  .use = own_use(c), .against = c->against};
    const effect *f = eff_get(&c->s->w, c->eff);
    if (f != nullptr && c->hook && f->owner == r.who) // a save against the effect it already suffers from
        r.against |= conditions_of(c->s->db, f->def);
    TRY(saving_throw(c->s, &r, ok, margin));
    if (*ok && potent_cantrip(c)) {
        *ok = false; // the script goes on, but only half of the damage gets through
        r.use->glancing = r.who;
    }
    return DND_OK;
}
FN(against)
{
    *ret = (c->test->against >> db_index(c->s->db, (def_id)a[0])) & 1;
    return DND_OK;
}
FN(save)
{
    bool ok = false;
    TRY(save_one(c, a[0], a[1], a[2], &ok, nullptr));
    *ret = ok;
    return DND_OK;
}
FN(save_margin)
{
    bool ok = false;
    i32 margin = -100;
    TRY(save_one(c, a[0], a[1], a[2], &ok, &margin));
    *ret = margin;
    return DND_OK;
}
FN(check)
{
    bool ok = false;
    TRY(ability_check(c->s, (ent_id)a[0], NO_INDEX, (u32)a[1], 0, (i32)a[2], (ent_id)a[4], cause_of(c),
                      (i32)a[3], &ok, nullptr));
    *ret = ok;
    return DND_OK;
}
FN(check_total)
{
    bool ok = false;
    i32 total = 0;
    TRY(ability_check(c->s, (ent_id)a[0], NO_INDEX, (u32)a[1], 0, 0, 0, cause_of(c), (i32)a[2], &ok, &total));
    *ret = total;
    return DND_OK;
}
FN(ability_check_)
{
    bool ok = false;
    TRY(ability_check(c->s, (ent_id)a[0], (u32)a[1], NO_INDEX, 0, (i32)a[2], 0, cause_of(c), (i32)a[3], &ok,
                      nullptr));
    *ret = ok;
    return DND_OK;
}
FN(tool_check)
{
    bool ok = false;
    TRY(ability_check(c->s, (ent_id)a[0], NO_INDEX, NO_INDEX, (def_id)a[1], (i32)a[2], 0, cause_of(c), 0, &ok,
                      nullptr));
    *ret = ok;
    return DND_OK;
}
FN(best_skill) // the better of two skills, as "Athletics or Acrobatics"
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    const u32 x = (u32)a[1], y = (u32)a[2];
    const u32 ax = DB_GET(c->s->db, skill, c->s->db->enum_def[K_SKILL][x])->ability;
    const u32 ay = DB_GET(c->s->db, skill, c->s->db->enum_def[K_SKILL][y])->ability;
    *ret = check_bonus(c->s, e, ax, x, 0, nullptr) >= check_bonus(c->s, e, ay, y, 0, nullptr) ? x : y;
    return DND_OK;
}
FN(best_save)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        *ret = save_bonus(c->s, e, (u32)a[1], nullptr) >= save_bonus(c->s, e, (u32)a[2], nullptr) ? a[1] : a[2];
    return DND_OK;
}

// --- attacks ---------------------------------------------------------------------------------------------------------
FN(spell_attack)
{
    use_ctx *u = c->use;
    session *s = c->s;
    if (u->attack != nullptr) { // close the previous attack of this spell
        atk_ctx *old = u->attack;
        u->attack = nullptr;
        TRY(attack_finish(s, old));
    }
    atk_ctx *k = arena_new(&s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    const attack_req r = {.attacker = u->actor, .target = (ent_id)a[0], .use = u, .spell_melee = a[1] != 0,
                          .adv = (i32)a[2]};
    TRY(attack_prepare(s, &r, k));
    u->attack = k;
    TRY(attack_roll(s, k));
    *ret = k->hit;
    if (!k->hit && !k->cancelled && potent_cantrip(c)) {
        u->glancing = k->target;
        *ret = true;
    }
    return DND_OK;
}
static def_id default_attack(session *s, ent *e, bool melee)
{
    const monster_def *m = stat_block(s, e);
    for (u32 i = 0; m != nullptr && i < m->actions.n; i++) {
        const action_def *k = db_action(s->db, m->actions.p[i]);
        if (k->form != ATKF_NONE && k->cost == COST_ATTACK && (!melee || (k->form & ATKF_MELEE)))
            return m->actions.p[i];
    }
    return 0;
}
// One weapon attack outside the Attack action: strike(attacker, target).
FN(strike)
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (e == nullptr || who(c, a[1]) == nullptr)
        return DND_OK;
    attack_req r = {.attacker = (ent_id)a[0], .target = (ent_id)a[1], .adv = (i32)a[3],
                    .no_ability_mod = a[4] != 0, .as_reaction = true};
    if (stat_block(s, e) != nullptr) {
        r.action = default_attack(s, e, false);
    } else {
        r.item = a[2] != 0 ? (item_id)a[2] : equipped(s, e, SLOT_MAIN);
        if (r.item == 0)
            r.item = equipped(s, e, SLOT_BOTH);
    }
    atk_ctx *k = arena_new(&s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    TRY(attack_prepare(s, &r, k));
    TRY(attack_resolve(s, k));
    *ret = k->hit;
    return DND_OK;
}
FN(unarmed_strike)
{
    session *s = c->s;
    const attack_req r = {.attacker = (ent_id)a[0], .target = (ent_id)a[1], .as_reaction = true};
    atk_ctx *k = arena_new(&s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    if (who(c, a[0]) == nullptr || who(c, a[1]) == nullptr)
        return DND_OK;
    TRY(attack_prepare(s, &r, k));
    TRY(attack_resolve(s, k));
    *ret = k->hit;
    return DND_OK;
}
// A stat block attack or ability used as part of something else (legendary actions).
FN(perform_action)
{
    session *s = c->s;
    const ent_id me = actor_of(c);
    const action_def *d = db_action(s->db, (def_id)a[0]);
    if (d->per == PER_RECHARGE && uses_spent(s, me, 0, (def_id)a[0]) > 0)
        return refuse(s, DND_E_NO_USES, "no_uses_left", (def_id)a[0], me, 0);
    use_ctx u = {.actor = me, .action = (def_id)a[0], .act = d, .ability = d->cast_ability, .cost = COST_FREE,
                 .readied = true};
    if (a[1] != 0) {
        u.targets[0] = (ent_id)a[1];
        u.n = 1;
    }
    return perform(s, &u, nullptr);
}

// --- damage and healing -------------------------------------------------------------------------------------------------
static status start_damage(rctx *c, i64 list, dmg_ctx *d, atk_ctx *atk)
{
    const i64 *items;
    const u32 n = list_get(c->s, list, &items);
    *d = (dmg_ctx){.dealer = dealer_of(c), .cause = cause_of(c), .magic = magic_now(c), .spell = spell_now(c),
                   .atk = atk, .crit = atk != nullptr && atk->crit};
    for (u32 i = 0; i < n; i++)
        dmg_add(d, items[i], DICE_UNTYPED, d->cause);
    return DND_OK;
}
FN(damage)
{
    use_ctx *u = own_use(c);
    // Damage to the creature just hit belongs to that attack: it crits and carries riders with it.
    atk_ctx *atk = u != nullptr && u->attack != nullptr && u->attack->target == (ent_id)a[0] &&
                           (u->attack->hit || a[2] != 0) && !u->attack->dmg.rolled
                       ? u->attack
                       : nullptr;
    dmg_ctx d;
    TRY(start_damage(c, a[1], &d, atk));
    d.target = (ent_id)a[0];
    if (atk != nullptr && atk->hit) {
        if (atk->dmg_type == NO_INDEX && d.n > 0)
            atk->dmg_type = d.t[0].type;
        const u32 extra = atk->dmg.n; // riders collected while the attack was rolled
        for (u32 i = 0; i < extra && d.n < MAX_DMG; i++) {
            d.t[d.n] = atk->dmg.t[i];
            if (d.t[d.n].type == NO_INDEX)
                d.t[d.n].type = atk->dmg_type;
            d.n++;
        }
        atk->dmg.rolled = true;
    }
    TRY(dmg_roll_all(c->s, &d, u));
    TRY(dmg_apply(c->s, &d, (ent_id)a[0], 1, glances_off(c, a[0]) ? 2 : 1, u));
    *ret = d.dealt;
    return DND_OK;
}
FN(damage_all)
{
    ent_id ids[256];
    const u32 n = ids_of(c, a[0], ids, countof(ids));
    dmg_ctx d;
    TRY(start_damage(c, a[1], &d, nullptr));
    TRY(dmg_roll_all(c->s, &d, own_use(c)));
    for (u32 i = 0; i < n; i++) {
        TRY(dmg_apply(c->s, &d, ids[i], 1, 1, own_use(c)));
        *ret += d.dealt;
    }
    return DND_OK;
}
// Rolls damage once, then every target saves. half_on_success distinguishes the two common shapes.
static status save_damage(rctx *c, const i64 *a, bool half_on_success, i64 *ret)
{
    session *s = c->s;
    ent_id ids[256], failed[256] = {};
    const u32 n = ids_of(c, a[0], ids, countof(ids));
    u32 k = 0;
    if (n == 0)
        return give_ids(c, failed, 0, ret);
    dmg_ctx d;
    TRY(start_damage(c, a[2], &d, nullptr));
    TRY(dmg_roll_all(s, &d, own_use(c)));
    use_ctx *u = own_use(c);
    for (u32 i = 0; i < n; i++) {
        ent *e = E(s, ids[i]);
        if (e == nullptr || e->dead)
            continue;
        bool ok = false;
        TRY(save_one(c, ids[i], a[1], a[3], &ok, nullptr));
        e = E(s, ids[i]);
        if (e == nullptr)
            continue;
        if (!ok)
            failed[k++] = ids[i];
        bool spared = false; // Careful Spell: no damage where others take half
        for (u32 t = 0; u != nullptr && t < u->n; t++)
            spared |= u->targets[t] == ids[i] && (u->protected_mask & bit64(t));
        const bool evades = a[1] == 1 && half_on_success && has_flag(s, e, FL_EVASION) &&
                            !has_flag(s, e, FL_CANT_ACT);
        i32 num = 1, den = 1;
        if (ok) {
            if (!half_on_success || evades || spared)
                continue;
            den = 2;
        } else if (evades) {
            den = 2;
        }
        if (!ok && glances_off(c, ids[i])) {
            den *= 2;
            k--; // avoided it after all
        }
        TRY(dmg_apply(s, &d, ids[i], num, den, u));
    }
    return give_ids(c, failed, k, ret);
}
FN(save_half) { return save_damage(c, a, true, ret); }
FN(save_negates) { return save_damage(c, a, false, ret); }
FN(heal_)
{
    session *s = c->s;
    ent *e = who(c, dealer_of(c));
    dice_t d = a[1];
    if (e != nullptr && has_flag(s, e, FL_MAX_HEAL))
        d = dice_with_flags(d, DF_MAX);
    i32 n = 0, got = 0;
    TRY(roll_dice(s, dealer_of(c), "healing", d, &n));
    const use_ctx *u = own_use(c);
    TRY(heal_with(s, (heal_ctx){.target = (ent_id)a[0], .healer = dealer_of(c), .amount = n, .cause = cause_of(c),
                                .magic = magic_now(c), .spell = spell_now(c),
                                .slot = u != nullptr ? u->slot_spent : 0}, &got));
    *ret = got;
    return DND_OK;
}
FN(set_hp)
{
    ent *e = who(c, a[0]);
    if (e == nullptr || e->dead)
        return DND_OK;
    if (a[1] > e->hp)
        return heal(c->s, (ent_id)a[0], dealer_of(c), (i32)a[1] - e->hp, cause_of(c), magic_now(c), nullptr);
    e->hp = (i32)i64_max(a[1], 0);
    mark_dirty(c->s, e);
    return DND_OK;
}
FN(temp_hp)
{
    i32 n = 0;
    TRY(roll_dice(c->s, dealer_of(c), "temporary_hit_points", a[1], &n));
    return give_temp_hp(c->s, (ent_id)a[0], n, cause_of(c));
}
FN(clear_temp_hp)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->temp_hp = 0;
    return DND_OK;
}
FN(drain_max_hp) { return lower_max_hp(c->s, (ent_id)a[0], (i32)a[1]); }
FN(restore_max_hp)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->hp_reduced = a[1] > 0 ? imax(e->hp_reduced - (i32)a[1], 0) : 0;
        mark_dirty(c->s, e);
    }
    return DND_OK;
}
FN(kill) { return kill_entity(c->s, (ent_id)a[0], dealer_of(c), cause_of(c)); }
FN(revive) { return revive_entity(c->s, (ent_id)a[0], (i32)a[1]); }
FN(stabilize_) { return stabilize(c->s, (ent_id)a[0]); }
FN(exhaust) { return add_exhaustion(c->s, (ent_id)a[0], (i32)a[1], cause_of(c)); }

// --- changing the roll or damage in flight ------------------------------------------------------------------------------------
FN(advantage) { c->test->adv++; return DND_OK; }
FN(disadvantage) { c->test->dis++; return DND_OK; }
FN(cancel_disadvantage) { c->test->no_dis = true; return DND_OK; }
FN(cancel_advantage) { c->test->no_adv = true; return DND_OK; }
FN(bonus)
{
    i32 n = 0;
    TRY(roll_dice(c->s, c->self, "bonus", a[0], &n));
    test_term(c->test, cause_of(c), nullptr, n, dice_n(a[0]), dice_sides(a[0]));
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    *ret = n;
    return DND_OK;
}
FN(reroll)
{
    TRY(reroll_d20(c->s, c->test, a[0] != 0));
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    return DND_OK;
}
FN(set_d20)
{
    c->test->d20 = (i32)a[0];
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    return DND_OK;
}
FN(succeed)
{
    c->test->forced = c->test->success = true;
    if (c->atk != nullptr)
        c->atk->hit = true;
    if (!c->test->rolled)
        c->test->auto_succeed = true;
    return DND_OK;
}
FN(fail)
{
    c->test->forced = true;
    c->test->success = false;
    if (!c->test->rolled)
        c->test->auto_fail = true;
    return DND_OK;
}
FN(crit) { c->atk->crit = c->atk->hit = true; return DND_OK; }
FN(cancel_crit) { c->atk->crit = false; return DND_OK; }
FN(redo_attack) // rolls a missed attack again (Seeking Spell)
{
    TRY(reroll_d20(c->s, c->test, false));
    c->test->total = c->test->d20 + c->test->bonus;
    c->atk->hit = c->test->d20 == 20 || (c->test->d20 != 1 && c->test->total >= c->atk->ac);
    c->atk->crit = c->atk->hit && c->test->d20 >= c->atk->crit_min;
    *ret = c->atk->hit;
    return DND_OK;
}
FN(add_damage)
{
    dmg_ctx *d = c->dmg != nullptr ? c->dmg : c->atk != nullptr ? &c->atk->dmg : nullptr;
    if (d == nullptr)
        return DND_OK;
    u32 type = dice_type(a[0]);
    if (type == DICE_UNTYPED)
        type = c->atk != nullptr && c->atk->dmg_type != NO_INDEX ? c->atk->dmg_type
               : d->n > 0                                       ? d->t[0].type
                                                                : NO_INDEX;
    dmg_add(d, a[0], type, cause_of(c));
    if (type == NO_INDEX)
        d->t[d->n - 1].type = NO_INDEX; // resolved when the spell names its damage
    return DND_OK;
}
FN(set_damage_type)
{
    if (c->atk == nullptr)
        return DND_OK;
    for (u32 i = 0; i < c->atk->dmg.n; i++)
        if (c->atk->dmg.t[i].type == c->atk->dmg_type)
            c->atk->dmg.t[i].type = (u8)a[0];
    c->atk->dmg_type = (u8)a[0];
    return DND_OK;
}
FN(use_mastery) // works with another mastery property for this attack
{
    c->atk->mastery = (u8)a[0];
    return DND_OK;
}
FN(min_die)
{
    for (u32 i = 0; i < c->dmg->n; i++)
        if (!a[1] || (dice_flags(c->dmg->t[i].dice) & DF_WEAPON))
            c->dmg->t[i].min_die = (i32)a[0];
    return DND_OK;
}
FN(maximize) { c->dmg->max_dice = true; return DND_OK; }
FN(reroll_damage) // rolls the weapon's damage dice again and keeps the better total
{
    for (u32 i = 0; i < c->dmg->n; i++) {
        dmg_roll *t = &c->dmg->t[i];
        if (a[0] != 0 && !(dice_flags(t->dice) & DF_WEAPON))
            continue;
        i32 v = 0;
        TRY(roll_dice(c->s, c->dmg->dealer, "damage", t->dice, &v));
        t->value = a[1] != 0 ? v : imax(t->value, v);
    }
    return DND_OK;
}
FN(reduce)
{
    dmg_ctx *d = c->dmg;
    if (d->applying) {
        d->reduction += (i32)a[0];
        return DND_OK;
    }
    i64 cut = a[0]; // straight off the roll, for every target
    for (u32 i = 0; i < d->n && cut > 0; i++) {
        const i64 part = i64_min(cut, imax(d->t[i].value, 0));
        d->t[i].value -= (i32)part;
        cut -= part;
    }
    return DND_OK;
}
FN(scale_damage)
{
    c->dmg->num *= (i32)a[0];
    c->dmg->den *= (i32)i64_max(a[1], 1);
    return DND_OK;
}
FN(negate) { c->dmg->negated = true; return DND_OK; }
FN(dealt_type) // amount of one damage type in the damage at hand
{
    *ret = c->dmg->by_type[a[0] & 63];
    for (u32 i = 0; *ret == 0 && i < c->dmg->n; i++)
        if (c->dmg->t[i].type == a[0])
            *ret = c->dmg->t[i].value;
    return DND_OK;
}
FN(has_type)
{
    for (u32 i = 0; i < c->dmg->n; i++)
        *ret |= c->dmg->t[i].type == a[0];
    return DND_OK;
}
FN(survive)
{
    ent *e = who(c, c->dmg->target);
    if (e == nullptr)
        return DND_OK;
    e->hp = (i32)i64_max(a[0], 1);
    c->dmg->prevented = true;
    mark_dirty(c->s, e);
    note(c->s, e->h.id, "stays_standing", cause_of(c), e->hp);
    return DND_OK;
}
FN(cancel)
{
    if (c->cancel != nullptr)
        *c->cancel = true;
    return DND_OK;
}
FN(set_healing) { c->heal->amount = (i32)a[0]; return DND_OK; }

// --- effects ------------------------------------------------------------------------------------------------------------------------
FN(apply)
{
    session *s = c->s;
    if (glances_off(c, a[0]))
        return DND_OK;
    const effect *f = eff_get(&s->w, c->eff);
    const zone *z = zone_get(&s->w, c->zone);
    use_ctx *u = own_use(c);
    const apply_args k = {.def = (def_id)a[1], .source = dealer_of(c), .use = u,
                          .by = u == nullptr ? f : nullptr, .by_zone = u == nullptr && f == nullptr ? z : nullptr,
                          .seconds = a[2], .until = a[3], .dc = (i32)a[4], .level = (i32)a[5],
                          .stacks = (i32)a[6], .vars = {a[7]}, .n_vars = a[7] != 0, .no_cast = a[8] != 0,
                          .linked = a[9] != 0, .item = c->item};
    eff_id id = 0;
    TRY(eff_apply(s, (ent_id)a[0], &k, &id));
    *ret = id;
    return DND_OK;
}
FN(remove)
{
    bool any = false;
    TRY(eff_remove_def(c->s, (ent_id)a[0], (def_id)a[1], &any));
    *ret = any;
    return DND_OK;
}
FN(remove_tagged) // ends every effect with a tag: "curse", "poison", "disease"
{
    const str_id tag = (str_id)a[1];
    for (bool again = true; again;) {
        again = false;
        const ent *e = who(c, a[0]);
        for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0;) {
            const effect *f = eff_get(&c->s->w, id);
            const defn *d = db_def(c->s->db, f->def);
            const bool category = sv_is(sv_from(db_str(c->s->db, tag)), "curse") && d->cat == CAT_CURSE;
            if ((db_has_tag(c->s->db, f->def, tag) || category) && !(f->state & (EFS_PERMANENT | EFS_ENDING))) {
                TRY(eff_remove(c->s, id));
                *ret = again = true;
                break;
            }
            id = f->next;
        }
    }
    return DND_OK;
}
FN(end) { return c->eff != 0 ? eff_remove(c->s, c->eff) : zone_remove(c->s, c->zone); }
FN(end_effect) { return eff_remove(c->s, (eff_id)a[0]); }
FN(end_spell) // ends everything the current spell sustains
{
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    const cast_id k = f != nullptr ? f->cast : z != nullptr ? z->cast : 0;
    if (k != 0)
        return cast_end(c->s, k);
    return f != nullptr ? eff_remove(c->s, c->eff) : zone_remove(c->s, c->zone);
}
FN(drop_concentration) { return end_concentration(c->s, (ent_id)a[0]); }
FN(start_of) { *ret = until_pack(UNTIL_TURN_START, (ent_id)a[0]); return DND_OK; }
FN(end_of) { *ret = until_pack(UNTIL_TURN_END, (ent_id)a[0]); return DND_OK; }
FN(this_turn) { *ret = until_pack(UNTIL_THIS_TURN, 0); return DND_OK; }
FN(until_short_rest) { *ret = until_pack(UNTIL_SHORT_REST, 0); return DND_OK; }
FN(until_long_rest) { *ret = until_pack(UNTIL_LONG_REST, 0); return DND_OK; }
FN(until_dawn) { *ret = until_pack(UNTIL_DAWN, 0); return DND_OK; }
FN(set_var)
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr && a[1] >= 0 && a[1] < EFFECT_VARS)
        f->vars[a[1]] = a[2];
    return DND_OK;
}
FN(get_var)
{
    const effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr && a[1] >= 0 && a[1] < EFFECT_VARS)
        *ret = f->vars[a[1]];
    return DND_OK;
}
FN(extend) // new time limit for an effect: now + seconds
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr)
        f->expires = c->s->w.hdr->time + a[1];
    return DND_OK;
}
FN(until_end_of) // the effect now lasts until the end of the creature's next turn
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr) {
        f->until = UNTIL_TURN_END;
        f->until_ent = (ent_id)a[1];
        f->until_skip = is_turn_of(c->s, f->until_ent);
    }
    return DND_OK;
}
FN(grapple)
{
    // Seizes a creature: escape DC and the reach within which it can be held.
    const apply_args k = {.def = c->s->db->wk.grappled, .source = dealer_of(c), .dc = (i32)a[1],
                          .vars = {a[2]}, .n_vars = 1, .no_cast = true};
    eff_id id = 0;
    TRY(eff_apply(c->s, (ent_id)a[0], &k, &id));
    *ret = id;
    return DND_OK;
}
FN(dispel)
{
    // Ends ongoing spells on a creature: automatically up to `level`, else by a check against 10 + level.
    session *s = c->s;
    const ent_id t = (ent_id)a[0];
    FOR_ROWS(&s->w, TB_CAST, cast_rec, k) {
        if (k->spell == 0)
            continue;
        bool here = false;
        const cast_id id = k->h.id;
        FOR_ROWS(&s->w, TB_EFFECT, effect, f)
            here |= f->owner == t && f->cast == id;
        FOR_ROWS(&s->w, TB_ZONE, zone, z)
            here |= z->cast == id && z->host == t && z->source != dealer_of(c);
        const ent *e = E(s, t);
        here |= e != nullptr && e->summon_cast == id;
        if (!here)
            continue;
        bool ok = k->level <= a[1];
        if (!ok) {
            const use_ctx *u = own_use(c);
            TRY(ability_check(s, dealer_of(c), u != nullptr ? u->ability : NO_INDEX, NO_INDEX, 0, 10 + k->level,
                              0, cause_of(c), 0, &ok, nullptr));
        }
        if (ok) {
            // Only the spell's grip on this target ends; a zone or summons ends as a whole.
            bool sustained = false;
            FOR_ROWS(&s->w, TB_EFFECT, effect, f)
                if (f->owner == t && f->cast == id) {
                    sustained = true;
                    TRY(eff_remove(s, f->h.id));
                }
            if (!sustained)
                TRY(cast_end(s, id));
            *ret = true;
        }
    }
    return DND_OK;
}
FN(dispel_zone)
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    return z == nullptr ? DND_OK : z->cast != 0 ? cast_end(c->s, z->cast) : zone_remove(c->s, (zone_id)a[0]);
}
FN(hide)
{
    // Records the Stealth total that a searching creature has to beat.
    const apply_args k = {.def = c->s->db->wk.hidden, .source = (ent_id)a[0], .dc = (i32)a[1], .no_cast = true};
    return eff_apply(c->s, (ent_id)a[0], &k, nullptr);
}
FN(can_hide)
{
    // Heavily Obscured or behind substantial cover, and out of every enemy's sight.
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    *ret = true;
    if (has_tagged_effect(c->s, e, "hides_behind_creatures"))
        FOR_ROWS(&c->s->w, TB_ENT, ent, big)
            if (big->kind == ENT_CREATURE && !big->dead && size_of(c->s, big) > size_of(c->s, e) &&
                distance_ft(c->s, big, e) <= 5)
                return DND_OK;
    FOR_ROWS(&c->s->w, TB_ENT, ent, o)
        if (!o->dead && is_enemy(c->s, o, e) && same_map(o, e) && can_see(c->s, o, e) &&
            cover_between(c->s, o->pos, o->h.id, e) < 2)
            *ret = false;
    return DND_OK;
}
FN(swap_initiative)
{
    combat_state *k = &c->s->w.hdr->combat;
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    if (x == nullptr || y == nullptr || !k->active)
        return DND_OK;
    const i16 init = x->init, tie = x->init_tie;
    x->init = y->init;
    x->init_tie = y->init_tie;
    y->init = init;
    y->init_tie = tie;
    for (u32 i = 0; i < k->n; i++)
        k->order[i] = k->order[i] == x->h.id   ? y->h.id
                      : k->order[i] == y->h.id ? x->h.id
                                               : k->order[i];
    EMIT(c->s, INITIATIVE, initiative, cause_of(c), .who = x->h.id, .total = x->init);
    EMIT(c->s, INITIATIVE, initiative, cause_of(c), .who = y->h.id, .total = y->init);
    return DND_OK;
}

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
    return relocate(c->s, t->h.id, nearest_free(c->s, t, e->pos), true);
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
    TRY(relocate(c->s, (ent_id)a[0], (point){.map = MAP_ELSEWHERE}, true));
    TRY(teleport(c->s, (ent_id)a[1], p));
    x = who(c, a[0]);
    x->pos = p;
    return teleport(c->s, (ent_id)a[0], q);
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
FN(walk_to) // moves with the creature's own legs, provoking as usual: Command, Dissonant Whispers...
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE)
        return DND_OK;
    const point goal = point_unpack(a[1]);
    point path[128];
    u32 n = 0;
    i32 cost = 0;
    TRY(find_path(s, e, goal, 0, MM_WALK, -1, path, countof(path), &n, &cost));
    const i16 moved = e->turn.moved, extra = e->turn.extra_move;
    const i32 speed = speed_of(s, e, MM_WALK), feet = a[2] > 0 ? imin((i32)a[2], speed) : speed;
    e->turn.moved = (i16)(speed - feet);
    e->turn.extra_move = 0;
    if (n > 0) {
        const status st = move_along(s, (ent_id)a[0], path, umin(n, (u32)(feet / 5)), MM_WALK, false);
        if (st == DND_PENDING || st == DND_E_CAPACITY || st == DND_E_NOMEM)
            return st;
    }
    e = who(c, a[0]);
    if (e != nullptr) {
        e->turn.moved = moved;
        e->turn.extra_move = extra;
    }
    return DND_OK;
}
FN(flee) // runs as far from a creature as Speed allows
{
    session *s = c->s;
    ent *e = who(c, a[0]), *o = who(c, a[1]);
    if (e == nullptr || o == nullptr || e->pos.map == 0)
        return DND_OK;
    const i32 steps = speed_of(s, e, MM_WALK) / 5;
    for (i32 i = 0; i < steps; i++) {
        e = who(c, a[0]);
        if (e == nullptr || e->dead)
            break;
        point best = e->pos;
        i32 score = point_distance(e->pos, o->pos) * 100 + iabs(e->pos.x - o->pos.x) + iabs(e->pos.y - o->pos.y);
        for (i32 k = 0; k < 9; k++) {
            point p = e->pos;
            p.x = (i16)(p.x + k % 3 - 1);
            p.y = (i16)(p.y + k / 3 - 1);
            p.z = (i16)height_at(s, p);
            const i32 v = point_distance(p, o->pos) * 100 + iabs(p.x - o->pos.x) + iabs(p.y - o->pos.y);
            if (v > score && can_stand(s, e, p, false)) {
                score = v;
                best = p;
            }
        }
        if (best.x == e->pos.x && best.y == e->pos.y)
            break;
        const i16 before = e->turn.moved;
        e->turn.moved = 0;
        const status st = move_along(s, (ent_id)a[0], &best, 1, MM_WALK, false);
        if (st == DND_PENDING || st == DND_E_CAPACITY || st == DND_E_NOMEM)
            return st;
        e = who(c, a[0]);
        if (e != nullptr)
            e->turn.moved = before;
        if (st != DND_OK)
            break;
    }
    return DND_OK;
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
    zone_args z = {.def = (def_id)a[0], .use = u, .by = u == nullptr ? f : nullptr, .seconds = a[2],
                   .until = a[3], .host = (ent_id)a[4], .size = (i32)a[5], .source = dealer_of(c)};
    if (a[1] != 0)
        z.at = point_unpack(a[1]);
    else if (u != nullptr && u->has_point)
        z.at = u->point;
    else if (e != nullptr)
        z.at = e->pos;
    if (u != nullptr && u->has_dir) {
        z.dir_x = u->dir_x;
        z.dir_y = u->dir_y;
    }
    zone_id id = 0;
    TRY(zone_create(s, &z, &id));
    *ret = id;
    return DND_OK;
}
FN(end_zone) { return zone_remove(c->s, (zone_id)a[0]); }
FN(move_zone) { return zone_move(c->s, (zone_id)a[0], point_unpack(a[1])); }
FN(my_zone) // a zone of this kind created by the actor
{
    FOR_ROWS(&c->s->w, TB_ZONE, zone, z)
        if (z->def == (def_id)a[0] && z->source == dealer_of(c))
            *ret = z->h.id;
    return DND_OK;
}
FN(drift_zone) // moves a zone away from its creator (Cloudkill)
{
    zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    const ent *e = z != nullptr ? E(c->s, z->source) : nullptr;
    if (e == nullptr)
        return DND_OK;
    i32 dx = isign(z->pos.x - e->pos.x), dy = isign(z->pos.y - e->pos.y);
    if (dx == 0 && dy == 0)
        dx = 1;
    point p = z->pos;
    p.x = (i16)(p.x + dx * a[1] / 5);
    p.y = (i16)(p.y + dy * a[1] / 5);
    return map_cell(&c->s->w, p.map, p.x, p.y) != nullptr ? zone_move(c->s, (zone_id)a[0], p) : DND_OK;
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
    const ent *e = who(c, dealer_of(c));
    if (e == nullptr || a[0] == 0)
        return DND_OK;
    const spawn_args k = {.monster = (def_id)a[0], .use = u, .summoner = dealer_of(c), .average_hp = true,
                          .at = a[1] != 0                      ? point_unpack(a[1])
                                : u != nullptr && u->has_point ? u->point
                                                               : e->pos,
                          .team = e->team, .controller = e->controller, .level = (i32)a[2]};
    ent_id id = 0;
    TRY(spawn(s, &k, &id));
    *ret = id;
    return DND_OK;
}
FN(dismiss_) { return remove_entity(c->s, (ent_id)a[0]); }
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
FN(set_team)
{
    ent *e = who(c, a[0]);
    const ent *o = who(c, a[1]);
    if (e != nullptr && o != nullptr) {
        *ret = e->team;
        e->team = o->team;
        e->controller = o->controller;
    }
    return DND_OK;
}

// --- resources and the action economy ----------------------------------------------------------------------------------------------------------
FN(left)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? resource_left(c->s, e, (def_id)a[0]) : 0;
    return DND_OK;
}
FN(spend)
{
    ent *e = who(c, c->self);
    if (e == nullptr || resource_left(c->s, e, (def_id)a[0]) < a[1])
        return DND_OK;
    *ret = true;
    return resource_change(c->s, e, (def_id)a[0], -(i32)a[1]);
}
FN(regain)
{
    ent *e = who(c, c->self);
    return e != nullptr ? resource_change(c->s, e, (def_id)a[0], (i32)a[1]) : DND_OK;
}
FN(regain_uses) { return uses_add(c->s, c->self, 0, (def_id)a[0], -(i32)a[1]); }
FN(uses_left)
{
    ent *e = who(c, c->self);
    if (e != nullptr)
        *ret = i64_max(action_uses_max(c->s, e, (def_id)a[0], find_action(c->s, e, (def_id)a[0]).via) -
                           uses_spent(c->s, c->self, 0, (def_id)a[0]),
                       0);
    return DND_OK;
}
FN(slots_of)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? slots_left(c->s, e, (u32)a[0]) : 0;
    return DND_OK;
}
constexpr i64 PACT_SLOT = 16; // added to a slot level to mean a Pact Magic slot of that level

FN(lose_slot)
{
    ent *e = who(c, c->self);
    const bool pact = a[0] == 0 || a[0] > PACT_SLOT;
    if (e == nullptr || a[0] < 0 || a[0] > PACT_SLOT + 9 ||
        (pact ? pact_max(c->s, e) <= e->pact_used : slots_left(c->s, e, (u32)a[0]) <= 0))
        return DND_OK;
    *ret = true;
    const u32 turn = e->slot_turn;
    TRY(spend_slot(c->s, e, pact ? (u32)pact_level(c->s, e) : (u32)a[0], pact));
    e->slot_turn = turn; // not spent to cast a spell
    return DND_OK;
}
FN(gain_slot)
{
    ent *e = who(c, c->self);
    if (e != nullptr)
        regain_slot(c->s, e, (u32)a[0], (i32)a[1]);
    return DND_OK;
}
FN(pick_slot) // chooses a slot level the actor has: spent = 1 lists expended slots instead
{
    session *s = c->s;
    ent *e = who(c, c->self);
    static const char *const labels[] = {"", "slot_1", "slot_2", "slot_3", "slot_4", "slot_5",
                                         "slot_6", "slot_7", "slot_8", "slot_9"};
    dnd_option o[12];
    u32 n = 0;
    for (u32 lv = (u32)a[1]; e != nullptr && lv <= 9 && lv <= (u32)a[2]; lv++)
        if (a[0] != 0 ? e->slots_used[lv] > 0 : slots_left(s, e, lv) > 0)
            o[n++] = (dnd_option){.label = labels[lv], .value = lv};
    if (e != nullptr && a[0] == 0 && pact_max(s, e) > e->pact_used && pact_level(s, e) >= a[1] &&
        pact_level(s, e) <= a[2])
        o[n++] = (dnd_option){.label = "pact_slot", .value = PACT_SLOT + pact_level(s, e)};
    if (n == 0)
        return DND_OK;
    o[n] = (dnd_option){.label = "none"};
    u32 pick = 0;
    TRY(ask_option(s, c->self, "slot", cause_of(c), o, n + 1, &pick));
    *ret = o[pick].value;
    return DND_OK;
}
FN(action_surge)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        if (a[1] == 2)
            e->turn.extra_haste = true;
        else if (a[1] == 1)
            e->turn.extra_surge++;
        else
            e->turn.extra_any++;
    }
    return DND_OK;
}
FN(lose_reaction)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.reaction_used = true;
    return DND_OK;
}
FN(refresh_reaction)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.reaction_used = false;
    return DND_OK;
}
FN(refresh_bonus)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.bonus_used = false;
    return DND_OK;
}
FN(acted) // has the creature used: 0 action, 1 Bonus Action, 2 Reaction, 3 cleave
{
    const ent *e = who(c, a[0]);
    if (e != nullptr)
        *ret = a[1] == 0 ? e->turn.action_used : a[1] == 1 ? e->turn.bonus_used
               : a[1] == 2 ? e->turn.reaction_used : e->turn.cleave_done;
    return DND_OK;
}
FN(mark_cleave)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.cleave_done = true;
    return DND_OK;
}
FN(attacks_made)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? e->turn.attacks_made : 0;
    return DND_OK;
}
FN(extra_attack)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->turn.attack_open = true;
        e->turn.attacks_left = (u8)(e->turn.attacks_left + a[1]);
    }
    return DND_OK;
}
FN(regain_legendary)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->legendary_left = (u8)(e->legendary_left + a[1]);
    return DND_OK;
}
FN(inspire)
{
    ent *e = who(c, a[0]);
    if (e != nullptr && !e->inspired) {
        e->inspired = true;
        *ret = true;
        note(c->s, (ent_id)a[0], "heroic_inspiration_gained", cause_of(c), 0);
    }
    return DND_OK;
}

// --- spells ------------------------------------------------------------------------------------------------------------------------------------------
FN(cast)
{
    ent_id t = (ent_id)a[2];
    const point p = point_unpack(a[3]);
    const effect *f = eff_get(&c->s->w, c->eff);
    use_ctx parent = {.ability = NO_INDEX, .dc = f != nullptr ? f->dc : 0, .atk = f != nullptr ? f->atk : 0};
    use_ctx *u = own_use(c);
    return cast_free(c->s, u != nullptr ? u : &parent, actor_of(c), (def_id)a[0], (i32)a[1], &t, t != 0, p,
                     a[3] != 0, nullptr);
}
FN(learn)
{
    const caster_spec *k = nullptr;
    const ent *e = who(c, c->self);
    const effect *f = eff_get(&c->s->w, c->eff);
    if (e == nullptr)
        return DND_OK;
    if (f != nullptr)
        k = caster_spec_of(c->s, e, f->origin);
    return learn_spell(c->s, c->self, (def_id)a[0], k != nullptr ? f->origin : 0, KN_ALWAYS,
                       k != nullptr ? k->ability : NO_INDEX, PER_NONE);
}
// Metamagic and similar: change the spell being declared.
FN(scale_range) { c->use->range = c->use->range == 5 ? (i32)a[1] : c->use->range * (i32)a[0]; return DND_OK; }
FN(add_range) { c->use->range += (i32)a[0]; return DND_OK; }
FN(scale_duration)
{
    if (c->use->seconds > 0)
        c->use->seconds = i64_min(c->use->seconds * a[0], a[1]);
    return DND_OK;
}
FN(as_bonus_action) { c->use->cost = COST_BONUS; return DND_OK; }
FN(as_action) { c->use->cost = COST_ACTION; return DND_OK; }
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
FN(pact_slots)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? pact_max(c->s, e) - e->pact_used : 0;
    return DND_OK;
}
FN(pact_slots_max)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? pact_max(c->s, e) : 0;
    return DND_OK;
}
FN(pact_slot_level)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? pact_level(c->s, e) : 0;
    return DND_OK;
}
FN(pick_weapon_type) // a mundane weapon with these properties
{
    session *s = c->s;
    dnd_option o[64];
    u32 n = 0, pick = 0;
    for (u32 i = 0; i < s->db->by_kind[K_ITEM].len && n < countof(o); i++) {
        const def_id id = s->db->by_kind[K_ITEM].data[i];
        const item_def *d = db_item(s->db, id);
        if (d->cat == ITEM_WEAPON && d->rarity == RARITY_NONE && (d->wprops & (a[0] != 0 ? WP_MELEE : ~0u)))
            o[n++] = (dnd_option){.label = db_id(s->db, id), .def = id, .value = id};
    }
    if (n == 0)
        return DND_OK;
    TRY(ask_option(s, actor_of(c), "weapon_type", cause_of(c), o, n, &pick));
    *ret = o[pick].def;
    return DND_OK;
}
FN(equip)
{
    return equip_item(c->s, (ent_id)a[0], (item_id)a[1], SLOT_NONE);
}
FN(without_components) // 0 all but costly materials, 1 only the material
{
    if (a[0] == 0)
        c->use->subtle = true;
    else
        c->use->no_material = true;
    return DND_OK;
}
FN(without_concentration) { c->use->concentration = false; return DND_OK; }
FN(more_targets)
{
    c->use->extra_targets += (i32)a[0];
    c->use->spread = (i32)a[1];
    return DND_OK;
}
FN(raise_slot) { c->use->slot = (u8)(c->use->slot + a[0]); return DND_OK; }
FN(swap_damage)
{
    const i64 *types;
    const u32 n = list_get(c->s, a[0], &types);
    for (u32 i = 0; i < n; i++)
        c->use->swap_mask |= bit64((u32)types[i] & 63);
    c->use->swap_to = (u8)a[1];
    return DND_OK;
}
FN(raise_dc) { c->use->dc += (i32)a[0]; return DND_OK; }
FN(set_duration) { c->use->seconds = a[0]; return DND_OK; }
FN(reroll_dice) // rolls the worst damage dice again; the new results stand
{
    dmg_ctx *d = c->dmg;
    u64 done[MAX_DMG] = {}; // dice already rerolled, the first 64 of every term
    for (i64 left = a[0]; left > 0; left--) {
        i32 best = 0, term = -1, die = -1;
        for (u32 i = 0; i < d->n; i++) {
            const i32 n = imin(dice_n(d->t[i].dice), 64), sides = dice_sides(d->t[i].dice);
            for (i32 k = 0; d->t[i].faces != nullptr && k < n; k++) {
                const i32 gain = sides + 1 - 2 * d->t[i].faces[k]; // twice the expected improvement
                if (!(done[i] & bit64((u32)k)) && gain > best) {
                    best = gain;
                    term = (i32)i;
                    die = k;
                }
            }
        }
        if (term < 0)
            return DND_OK;
        dmg_roll *t = &d->t[term];
        i32 r = 0;
        TRY(roll_die(c->s, d->dealer, "damage", dice_sides(t->dice), &r));
        t->value += imax(r, t->min_die) - imax(t->faces[die], t->min_die);
        t->faces[die] = (u8)r;
        done[term] |= bit64((u32)die);
    }
    return DND_OK;
}
FN(damage_types)
{
    i64 types[MAX_DMG];
    u32 n = 0;
    for (u32 i = 0; i < c->dmg->n; i++) {
        bool dup = c->dmg->t[i].value <= 0;
        for (u32 k = 0; k < n; k++)
            dup |= types[k] == c->dmg->t[i].type;
        if (!dup)
            types[n++] = c->dmg->t[i].type;
    }
    return list_new(c->s, types, n, ret);
}
FN(protect)
{
    ent_id ids[256];
    const u32 n = ids_of(c, a[0], ids, countof(ids));
    for (u32 i = 0; i < n; i++)
        for (u32 k = 0; k < c->use->n; k++)
            if (c->use->targets[k] == ids[i])
                c->use->protected_mask |= bit64(k);
    return DND_OK;
}
FN(heighten) { c->use->heightened = (ent_id)a[0]; return DND_OK; }
FN(keep_slot)
{
    if (c->cancel != nullptr)
        *c->cancel = true;
    return DND_OK;
}
FN(release_readied) { return release_ready(c->s, c->self, nullptr, c); }

// --- items ---------------------------------------------------------------------------------------------------------------------------------------------
FN(give)
{
    item_id id = 0;
    TRY(give_item(c->s, (ent_id)a[0], (def_id)a[1], 0, (i32)a[2], &id));
    *ret = id;
    return DND_OK;
}
FN(consume_item) { return take_item(c->s, (item_id)a[0], (i32)a[1]); }
FN(enchant)
{
    item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i != nullptr)
        i->bonus = (i8)a[1];
    const ent *e = i != nullptr ? E(c->s, i->owner) : nullptr;
    if (e != nullptr)
        mark_dirty(c->s, E(c->s, i->owner));
    return DND_OK;
}
FN(identify_) { return identify_now(c->s, actor_of(c), (item_id)a[0]); }
FN(break_curses)
{
    const ent *e = who(c, a[0]);
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0;) {
        item *i = item_get(&c->s->w, id);
        if (i->attuned && db_item(c->s->db, i->def)->cursed) {
            i->curse_broken = true;
            *ret = true;
        }
        id = i->next;
    }
    return DND_OK;
}
FN(gain_charges)
{
    item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i != nullptr)
        i->charges = (i16)i64_min(i->charges + a[1], db_item(c->s->db, i->def)->charges);
    return DND_OK;
}
FN(use_charges)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i == nullptr || i->charges < a[1])
        return DND_OK;
    *ret = true;
    return spend_charges(c->s, (item_id)a[0], (i32)a[1]);
}
FN(pay)
{
    ent *e = who(c, a[0]);
    if (e == nullptr || e->money < a[1])
        return DND_OK;
    *ret = true;
    return change_money(c->s, (ent_id)a[0], -a[1]);
}

// --- miscellaneous -----------------------------------------------------------------------------------------------------------------------------------------
FN(narrate)
{
    EMIT(c->s, NARRATIVE, narrative, cause_of(c), .who = actor_of(c), .rule = cause_of(c),
         .text = db_str(c->s->db, (str_id)a[0]));
    return DND_OK;
}
FN(note_)
{
    note(c->s, a[2] != 0 ? (ent_id)a[2] : c->self, db_str(c->s->db, (str_id)a[0]), cause_of(c), (i32)a[1]);
    return DND_OK;
}
FN(roll_on)
{
    i32 r = 0;
    TRY(roll_table(c->s, actor_of(c), (def_id)a[0], c, &r, nullptr));
    *ret = r;
    return DND_OK;
}
FN(spend_hit_die) // rolls and loses one Hit Die; returns the roll, 0 when none are left
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    i32 die = 0;
    u32 from = 0;
    for (u32 i = 0; i < e->n_cls; i++) {
        const i32 d = DB_GET(c->s->db, class, e->cls[i].cls)->hit_die;
        if (e->cls[i].hd_used < e->cls[i].level && d > die) {
            die = d;
            from = i;
        }
    }
    if (die == 0)
        return DND_OK;
    e->cls[from].hd_used++;
    i32 r = 0;
    TRY(roll_die(c->s, (ent_id)a[0], "hit_die", die, &r));
    *ret = r;
    return DND_OK;
}
FN(regain_hit_dice)
{
    ent *e = who(c, a[0]);
    i64 n = a[1];
    for (u32 i = 0; e != nullptr && i < e->n_cls; i++) {
        const i64 k = i64_min(n, e->cls[i].hd_used);
        e->cls[i].hd_used = (u8)(e->cls[i].hd_used - k);
        n -= k;
    }
    return DND_OK;
}
FN(raise_ability)
{
    ent *e = who(c, a[0]);
    if (e != nullptr && (u32)a[1] < MAX_ABILITIES) {
        e->ability[a[1]] = (u8)iclamp(e->ability[a[1]] + (i32)a[2], 1, (i32)a[3]);
        mark_dirty(c->s, e);
    }
    return DND_OK;
}
FN(pass_time_) { return c->s->w.hdr->combat.active ? DND_OK : pass_time(c->s, a[0]); }
FN(join_fight) { return join_combat(c->s, (ent_id)a[0]); }

// --- the table ---------------------------------------------------------------------------------------------------------------------------------------------
const builtin BUILTINS[] = {
    // choices
    {"choice_begin", 0, "key:str", choice_begin, "internal: starts a `choose` statement"},
    {"choice_add", 0, "label:str, on:bool", choice_add, "internal: adds an option"},
    {"choice_ask", 0, "-> int", choice_ask, "internal: asks the player"},
    {"confirm", 0, "prompt:str, of:ent=0 -> bool", confirm, "Asks a yes/no question."},
    {"pick", 0, "from:ents, count:int=1, prompt:str=0, optional:bool=0 -> ents", pick,
     "Lets the actor choose creatures from a list; optional allows fewer."},
    {"pick_one", 0, "from:ents, prompt:str=0 -> ent", pick_one, "Lets the actor choose one creature."},
    {"pick_number", 0, "lo:int, hi:int, prompt:str=0 -> int", pick_number, "Asks for a number."},
    {"pick_damage", 0, "from:ints=0 -> damage", pick_damage, "Chooses a damage type from a list."},
    {"pick_ability", 0, "from:ints=0 -> ability", pick_ability, "Chooses an ability."},
    {"pick_skill", 0, "from:ints=0 -> skill", pick_skill, "Chooses a skill."},
    {"pick_creature_type", 0, "from:ints=0 -> ctype", pick_ctype, "Chooses a creature type."},
    {"pick_effect", 0, "from:ints, prompt:str=0 -> effect", pick_effect, "Chooses one of several effects."},
    {"pick_point", 0, "range:int, seen:bool=1 -> point", pick_point, "Chooses a point within range."},
    {"pick_monster", 0, "type:ctype, max_cr8:int, max_size:size=5, fly:bool=1 -> monster", pick_monster,
     "Chooses a stat block by creature type and Challenge Rating (in eighths)."},
    {"pick_form", 0, "-> monster", pick_form, "Chooses one of the forms learned with `choose form`."},
    {"pick_spell", 0, "list:class, max:int, min:int=0 -> spell", pick_spell,
     "Chooses a spell of a class list by level; spells cast as Reactions are left out."},
    {"pick_item", 0, "filter:int=0, of:ent=0 -> item", pick_item,
     "Chooses a carried item: 0 any, 1 weapon, 2 armor, 3 magic item, 4 nonmagical weapon."},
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
    // questions
    {"mod", 0, "a:ability, of:ent=0 -> int", mod, "Ability modifier (of self by default)."},
    {"score", 0, "a:ability, of:ent=0 -> int", score, "Ability score."},
    {"has", 0, "t:ent, what:effect, from:ent=0 -> bool", has, "Has a condition or effect, optionally from one source."},
    {"effect_on", 0, "t:ent, what:effect, from:ent=0 -> eff", effect_on, "The effect instance, or none."},
    {"tagged", 0, "t:ent, tag:str -> bool", tagged, "Has any effect with this tag."},
    {"effect_tagged", 0, "t:ent, tag:str -> eff", effect_tagged, "An effect with this tag, or none."},
    {"is_kind", 0, "t:ent, tag:tag -> bool", is_kind, "Stat block tag such as goblinoid or shapechanger."},
    {"distance", 0, "a:ent, b:ent -> int", distance, "Feet between two creatures."},
    {"distance_to", 0, "a:ent, p:point -> int", distance_to, "Feet between a creature and a point."},
    {"can_see", 0, "a:ent, b:ent -> bool", sees, "Whether the first creature can see the second."},
    {"line_of_sight", 0, "a:ent, b:ent -> bool", in_line_of_sight, "Unobstructed line, ignoring light and eyes."},
    {"can_hear", 0, "a:ent, b:ent -> bool", hears, "Whether the first creature can hear the second."},
    {"is_ally", 0, "a:ent, b:ent -> bool", ally, "Same side (a creature is its own ally)."},
    {"is_enemy", 0, "a:ent, b:ent -> bool", enemy, "Opposing sides."},
    {"creatures_near", 0, "t:ent, feet:int -> ents", creatures_near, "Other creatures within a distance."},
    {"both", 0, "a:ents, b:ents -> ents", both, "Two lists joined, without duplicates."},
    {"summons_of", 0, "t:ent -> ents", summons_of, "Creatures it has summoned."},
    {"allies_near", 0, "t:ent, feet:int -> ents", allies_near, "Allies within a distance, not the creature itself."},
    {"enemies_near", 0, "t:ent, feet:int -> ents", enemies_near, "Enemies within a distance."},
    {"creatures_at", 0, "p:point, radius:int -> ents", creatures_at, "Creatures in a sphere."},
    {"creatures_in", 0, "z:zone -> ents", creatures_in, "Creatures inside a zone."},
    {"level_in", 0, "k:class, of:ent=0 -> int", level_in, "Levels in a class."},
    {"col", CX_EFF, "name:str -> int", col, "Class table column at the current class level."},
    {"is_proficient", 0, "t:ent, s:skill -> bool", proficient_in, "Proficient in a skill."},
    {"speaks", 0, "t:ent, l:language -> bool", speaks, "Knows a language."},
    {"on_list", 0, "s:spell, k:class -> bool", on_list, "The spell is on the class list or was learned through the class."},
    {"speed_by", 0, "m:mode, of:ent=0 -> int", speed_by, "Speed for a movement mode."},
    {"base_speed", 0, "-> int", base_speed, "Own walking Speed before bonuses."},
    {"chosen", CX_EFF, "of:effect=0 -> var", chosen, "Value picked for this feature's latest choice."},
    {"is_chosen", CX_EFF, "x:var -> bool", is_chosen, "Whether this was picked for the feature, at any time."},
    {"knows_mastery", 0, "w:item -> bool", knows_mastery, "May use the weapon's mastery property."},
    {"weapon_is", 0, "w:item, prop:str -> bool", weapon_is, "Weapon property test."},
    {"item_is", 0, "i:item, d:itemdef -> bool", item_is, "Item is of this type."},
    {"held", 0, "t:ent=0 -> item", held, "Weapon in the main hand."},
    {"owns", 0, "t:ent, d:itemdef -> item", owns, "An item of this type the creature carries."},
    {"rule", 0, "o:option -> int", rule, "Value of a rules option."},
    {"light_level", 0, "t:ent -> int", light_level, "0 magical darkness, 1 dark, 2 dim, 3 bright."},
    {"hour_of_day", 0, "-> int", hour, "0 to 23."},
    // tests
    {"save", 0, "t:ent, a:ability, dc:int=-1 -> bool", save, "Saving throw; true on success. DC defaults to the spell's or ability's."},
    {"save_margin", 0, "t:ent, a:ability, dc:int=-1 -> int", save_margin, "Saving throw; total minus DC."},
    {"against", CX_TEST, "condition:effect -> bool", against, "The save avoids or ends this condition."},
    {"check", 0, "t:ent, s:skill, dc:int, adv:int=0, against:ent=0 -> bool", check, "Skill check."},
    {"check_total", 0, "t:ent, s:skill, adv:int=0 -> int", check_total, "Skill check without a DC."},
    {"ability_check", 0, "t:ent, a:ability, dc:int, adv:int=0 -> bool", ability_check_, "Plain ability check."},
    {"tool_check", 0, "t:ent, tool:itemdef, dc:int -> bool", tool_check, "Ability check with a tool."},
    {"best_skill", 0, "t:ent, a:skill, b:skill -> skill", best_skill, "The better of two skills."},
    {"best_save", 0, "t:ent, a:ability, b:ability -> ability", best_save, "The better of two saves."},
    // attacks
    {"spell_attack", CX_USE, "t:ent, melee:bool=0, adv:int=0 -> bool", spell_attack, "Spell attack roll; damage() on the target then belongs to it."},
    {"strike", 0, "who:ent, t:ent, with:item=0, adv:int=0, no_mod:bool=0 -> bool", strike, "A full weapon attack outside the Attack action."},
    {"unarmed_strike", 0, "who:ent, t:ent -> bool", unarmed_strike, "A full Unarmed Strike."},
    {"perform", 0, "a:action, t:ent=0", perform_action, "Uses another action of the actor at no cost."},
    // damage and healing
    {"damage", 0, "t:ent, d:dmgs, always:bool=0 -> int", damage, "Deals damage; returns the amount taken."},
    {"damage_all", 0, "t:ents, d:dmgs -> int", damage_all, "Rolls once, damages everyone."},
    {"save_half", 0, "t:ents, a:ability, d:dmgs, dc:int=-1 -> ents", save_half, "Everyone saves: full damage or half. Returns those who failed."},
    {"save_negates", 0, "t:ents, a:ability, d:dmgs, dc:int=-1 -> ents", save_negates, "Everyone saves: full damage or none. Returns those who failed."},
    {"heal", 0, "t:ent, d:dice -> int", heal_, "Restores Hit Points."},
    {"set_hp", 0, "t:ent, n:int", set_hp, "Sets current Hit Points."},
    {"temp_hp", 0, "t:ent, d:dice", temp_hp, "Grants Temporary Hit Points."},
    {"clear_temp_hp", 0, "t:ent", clear_temp_hp, "Removes Temporary Hit Points."},
    {"drain_max_hp", 0, "t:ent, n:int", drain_max_hp, "Lowers the Hit Point maximum until a Long Rest."},
    {"restore_max_hp", 0, "t:ent, n:int=0", restore_max_hp, "Undoes drain_max_hp (0 = entirely)."},
    {"kill", 0, "t:ent", kill, "Kills outright."},
    {"revive", 0, "t:ent, hp:int=1", revive, "Returns a dead creature to life."},
    {"stabilize", 0, "t:ent", stabilize_, "Stabilizes a dying creature."},
    {"exhaust", 0, "t:ent, levels:int=1", exhaust, "Adds (or with a negative number removes) Exhaustion."},
    // in-flight changes
    {"advantage", CX_TEST, "", advantage, "Advantage on this roll."},
    {"disadvantage", CX_TEST, "", disadvantage, "Disadvantage on this roll."},
    {"cancel_disadvantage", CX_TEST, "", cancel_disadvantage, "Removes all Disadvantage."},
    {"cancel_advantage", CX_TEST, "", cancel_advantage, "Removes all Advantage."},
    {"bonus", CX_TEST, "d:dice -> int", bonus, "Adds a number or dice to this roll."},
    {"reroll", CX_TEST, "adv:bool=0", reroll, "Rolls the d20 again (with Advantage) and uses the new roll."},
    {"set_d20", CX_TEST, "n:int", set_d20, "Replaces the number on the d20."},
    {"succeed", CX_TEST, "", succeed, "The test succeeds."},
    {"fail", CX_TEST, "", fail, "The test fails."},
    {"crit", CX_ATK, "", crit, "This hit is a Critical Hit."},
    {"cancel_crit", CX_ATK, "", cancel_crit, "This hit is an ordinary hit."},
    {"redo_attack", CX_ATK | CX_TEST, "-> bool", redo_attack, "Rerolls a missed attack; true if it now hits."},
    {"add_damage", CX_ATK, "d:dmg", add_damage, "Extra damage of this attack; untyped = the weapon's type."},
    {"set_damage_type", CX_ATK, "t:damage", set_damage_type, "Changes the weapon's damage type."},
    {"use_mastery", CX_ATK, "m:mastery", use_mastery, "Replaces the weapon's mastery property for this attack."},
    {"min_die", CX_DMG, "n:int, weapon:bool=1", min_die, "Treats lower damage dice as this number."},
    {"maximize", CX_DMG, "", maximize, "All damage dice show their maximum."},
    {"reroll_damage", CX_DMG, "weapon:bool=0, must_use:bool=0", reroll_damage, "Rolls damage again, keeping the better roll."},
    {"reduce", CX_DMG, "n:int", reduce, "Reduces this damage by a number."},
    {"scale_damage", CX_DMG, "num:int, den:int=1", scale_damage, "Multiplies this damage by a fraction."},
    {"negate", CX_DMG, "", negate, "This damage is not taken."},
    {"dealt_type", CX_DMG, "t:damage -> int", dealt_type, "Amount of one damage type."},
    {"has_type", CX_DMG, "t:damage -> bool", has_type, "Includes a damage type."},
    {"survive", CX_DMG, "hp:int=1", survive, "Instead of dropping to 0, the creature has this many Hit Points."},
    {"cancel", 0, "", cancel, "Prevents the event: the spell is countered, the effect isn't applied, the fall is safe."},
    {"set_healing", CX_HEAL, "n:int", set_healing, "Changes the Hit Points about to be restored."},
    // effects
    {"apply", 0,
     "t:ent, what:effect, dur:int=0, until:until=0, dc:int=0, level:int=0, stacks:int=0, var:var=0, "
     "free:bool=0, linked:bool=0 -> eff",
     apply, "Applies an effect. Within a spell it shares the spell's duration, DC and Concentration unless free."},
    {"remove", 0, "t:ent, what:effect -> bool", remove, "Ends an effect or condition."},
    {"remove_tagged", 0, "t:ent, tag:str -> bool", remove_tagged, "Ends all effects with a tag (curse, poison...)."},
    {"end", 0, "", end, "Ends this effect or zone."},
    {"end_effect", 0, "e:eff", end_effect, "Ends a specific effect."},
    {"end_spell", 0, "", end_spell, "Ends the spell behind this effect for everyone."},
    {"end_concentration", 0, "t:ent", drop_concentration, "Breaks a creature's Concentration."},
    {"start_of", 0, "t:ent -> until", start_of, "Until the start of the creature's next turn."},
    {"end_of", 0, "t:ent -> until", end_of, "Until the end of the creature's next turn."},
    {"this_turn", 0, "-> until", this_turn, "Until the end of the current turn."},
    {"until_short_rest", 0, "-> until", until_short_rest, "Until the next Short or Long Rest."},
    {"until_long_rest", 0, "-> until", until_long_rest, "Until the next Long Rest."},
    {"until_dawn", 0, "-> until", until_dawn, "Until the next dawn."},
    {"set_var", 0, "e:eff, slot:int, value:var", set_var, "Writes a variable of another effect."},
    {"get_var", 0, "e:eff, slot:int -> var", get_var, "Reads a variable of another effect."},
    {"extend", 0, "e:eff, seconds:int", extend, "New duration counted from now."},
    {"until_end_of", 0, "e:eff, t:ent", until_end_of, "The effect lasts until the end of the creature's next turn."},
    {"grapple", 0, "t:ent, dc:int, reach:int=5 -> eff", grapple, "Seizes a creature."},
    {"dispel", 0, "t:ent, level:int -> bool", dispel, "Dispel Magic on a creature."},
    {"dispel_zone", 0, "z:zone", dispel_zone, "Ends the spell that made a zone."},
    {"hide", 0, "t:ent, total:int", hide, "Hides with a Stealth total."},
    {"can_hide", 0, "t:ent -> bool", can_hide, "Circumstances allow hiding."},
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
    {"walk_to", 0, "t:ent, p:point, feet:int=0", walk_to, "Moves on its own feet toward a point, up to its Speed or `feet`."},
    {"flee", 0, "t:ent, from:ent", flee, "Runs away, up to its Speed."},
    {"fall", 0, "t:ent, feet:int", fall_, "Falls."},
    {"charged", 0, "t:ent -> int", charged, "Feet moved in a straight line just now."},
    // zones, summons, shapes
    {"create_zone", 0,
     "z:zonedef, at:point=0, dur:int=0, until:until=0, on:ent=0, size:int=0 -> zone", create_zone,
     "Creates a zone at the chosen point or attached to a creature."},
    {"end_zone", 0, "z:zone", end_zone, "Removes a zone."},
    {"move_zone", 0, "z:zone, to:point", move_zone, "Moves a zone."},
    {"my_zone", 0, "z:zonedef -> zone", my_zone, "The actor's zone of this kind."},
    {"drift_zone", 0, "z:zone, feet:int", drift_zone, "Moves a zone away from its creator."},
    {"set_zone_size", 0, "z:zone, feet:int", set_zone_size, "Resizes a zone."},
    {"summon", 0, "m:monster, at:point=0, level:int=0 -> ent", summon, "Brings in an allied creature."},
    {"dismiss", 0, "t:ent", dismiss_, "Removes a summoned creature."},
    {"transform", CX_EFF,
     "m:monster, mind:bool=0, skills:bool=0, features:bool=0, speech:bool=0, cast:bool=0", transform,
     "This effect's bearer assumes a stat block, keeping the listed parts of itself."},
    {"set_side", 0, "t:ent, like:ent -> int", set_team, "Joins another creature's side."},
    // resources
    {"left", 0, "r:resource -> int", left, "Uses of a resource remaining."},
    {"spend", 0, "r:resource, n:int=1 -> bool", spend, "Spends a resource; false if there isn't enough."},
    {"regain", 0, "r:resource, n:int=1", regain, "Restores a resource."},
    {"regain_uses", 0, "a:action, n:int=1", regain_uses, "Restores uses of an action."},
    {"uses_left", 0, "a:action -> int", uses_left, "Uses of an action remaining."},
    {"slots", 0, "level:int -> int", slots_of, "Spell slots of a level remaining."},
    {"lose_slot", 0, "level:int -> bool", lose_slot, "Expends a slot without casting."},
    {"gain_slot", 0, "level:int, n:int=1", gain_slot, "Restores or creates a slot; level 0 = Pact Magic."},
    {"pact_slots", 0, "-> int", pact_slots, "Unspent Pact Magic slots; lose_slot(0) spends one."},
    {"pact_slots_max", 0, "-> int", pact_slots_max, "Number of Pact Magic slots."},
    {"pact_slot_level", 0, "-> int", pact_slot_level, "Level of the Pact Magic slots."},
    {"pick_slot", 0, "spent:bool=0, lo:int=1, hi:int=9 -> int", pick_slot,
     "Chooses an available (or expended) slot; the level is the result modulo 16, 0 = none."},
    {"extra_action", 0, "t:ent, kind:int=0", action_surge, "Additional action: 0 any, 1 not Magic, 2 limited (Haste)."},
    {"lose_reaction", 0, "t:ent", lose_reaction, "The creature can't take Reactions until its next turn."},
    {"refresh_reaction", 0, "t:ent", refresh_reaction, "The creature regains its Reaction."},
    {"refresh_bonus_action", 0, "t:ent", refresh_bonus, "The creature regains its Bonus Action."},
    {"acted", 0, "t:ent, kind:int=0 -> bool", acted, "Used this turn: 0 action, 1 Bonus Action, 2 Reaction, 3 cleave."},
    {"mark_cleave", 0, "t:ent", mark_cleave, "Records the once-per-turn Cleave attack."},
    {"attacks_made", 0, "t:ent -> int", attacks_made, "Attack rolls made this turn."},
    {"extra_attack", 0, "t:ent, n:int=1", extra_attack, "More attacks within the current Attack action."},
    {"regain_legendary", 0, "t:ent, n:int=1", regain_legendary, "Restores legendary action uses."},
    {"inspire", 0, "t:ent -> bool", inspire, "Grants Heroic Inspiration."},
    // spells
    {"cast", 0, "s:spell, level:int=0, t:ent=0, at:point=0", cast, "Casts a spell without slot or components."},
    {"learn", 0, "s:spell", learn, "Adds an always-prepared spell."},
    {"scale_range", CX_USE, "times:int, touch:int=30", scale_range, "Multiplies the spell's range."},
    {"add_range", CX_USE, "feet:int", add_range, "Extends the spell's range."},
    {"scale_duration", CX_USE, "times:int, most:int", scale_duration, "Multiplies the spell's duration up to a limit."},
    {"as_bonus_action", CX_USE, "", as_bonus_action, "The spell is cast with a Bonus Action."},
    {"as_action", CX_USE, "", as_action, "The spell is cast with a Magic action."},
    {"without_components", CX_USE, "only_material:bool=0", without_components,
     "The spell needs no components other than costly ones, or just no material."},
    {"without_concentration", CX_USE, "", without_concentration, "The spell needs no Concentration."},
    {"more_targets", CX_USE, "n:int, within:int=0", more_targets, "The spell may target more creatures, all within some feet of the first."},
    {"raise_slot", CX_USE, "n:int", raise_slot, "The spell counts as a higher level."},
    {"swap_damage", CX_USE, "from:ints, to:damage", swap_damage, "Turns the listed damage types of the spell into another."},
    {"raise_dc", CX_USE, "n:int", raise_dc, "Raises the save DC of this spell or action."},
    {"set_duration", CX_USE, "seconds:int", set_duration, "Changes the spell's duration."},
    {"reroll_dice", CX_DMG, "n:int", reroll_dice, "Rerolls up to this many of the lowest damage dice."},
    {"damage_types", CX_DMG, "-> ints", damage_types, "The types in the damage at hand."},
    {"protect", CX_USE, "t:ents", protect, "These targets succeed on their saves against the spell."},
    {"heighten", CX_USE, "t:ent", heighten, "This target has Disadvantage on its saves against the spell."},
    {"keep_slot", CX_USE, "", keep_slot, "The slot isn't expended."},
    {"release_readied", 0, "", release_readied, "Carries out the readied action."},
    // items
    {"give", 0, "t:ent, d:itemdef, n:int=1 -> item", give, "Puts items into a creature's possession."},
    {"consume", 0, "i:item, n:int=1", consume_item, "Uses up an item."},
    {"equip", 0, "t:ent, i:item", equip, "Takes an item in hand or puts it on."},
    {"pick_weapon_type", 0, "melee:bool=1 -> itemdef", pick_weapon_type, "Chooses a nonmagical kind of weapon."},
    {"enchant", 0, "i:item, n:int", enchant, "Sets a temporary magic bonus."},
    {"identify", 0, "i:item", identify_, "Reveals an item's properties."},
    {"break_curses", 0, "t:ent -> bool", break_curses, "Lets a creature part with cursed items."},
    {"gain_charges", 0, "i:item, n:int", gain_charges, "Restores charges."},
    {"use_charges", 0, "i:item, n:int=1 -> bool", use_charges, "Expends charges; false if too few."},
    {"pay", 0, "t:ent, cp:int -> bool", pay, "Spends money; false if too poor."},
    // miscellaneous
    {"narrate", 0, "text:str", narrate, "Tells the game master about an effect to adjudicate."},
    {"note", 0, "key:str, value:int=0, of:ent=0", note_, "Informs the frontend."},
    {"roll_on", 0, "t:table -> int", roll_on, "Rolls on a random table."},
    {"spend_hit_die", 0, "t:ent -> int", spend_hit_die, "Expends a Hit Die and returns the roll."},
    {"regain_hit_dice", 0, "t:ent, n:int", regain_hit_dice, "Restores expended Hit Dice."},
    {"raise_ability", 0, "t:ent, a:ability, n:int, cap:int=20", raise_ability, "Permanently changes an ability score."},
    {"pass_time", 0, "seconds:int", pass_time_, "Advances the clock outside combat."},
    {"join_combat", 0, "t:ent", join_fight, "Rolls Initiative for a newcomer."},
    {"swap_initiative", 0, "a:ent, b:ent", swap_initiative, "Two creatures trade places in the turn order."},
};
const u32 BUILTIN_COUNT = countof(BUILTINS);
