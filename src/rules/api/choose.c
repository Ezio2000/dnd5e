// Script functions: asking players.
#include "rules/api/api.h"

// --- choices ---------------------------------------------------------------------------------------------------------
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
static u32 enum_options(session *s, i64 list, def_kind kind, dnd_option o[64])
{
    const i64 *items;
    const u32 n = list_get(s, list, &items);
    u32 k = 0;
    for (u32 i = 0; i < n && k < 64; i++) {
        const def_id d = s->db->enum_def[kind][items[i] & 63];
        o[k++] = (dnd_option){.label = db_id(s->db, d), .def = d, .value = items[i]};
    }
    for (u32 i = 0; n == 0 && i < s->db->by_kind[kind].len && k < 64; i++) {
        const def_id d = s->db->by_kind[kind].data[i];
        o[k++] = (dnd_option){.label = db_id(s->db, d), .def = d, .value = i};
    }
    return k;
}
static status pick_enum(rctx *c, i64 list, def_kind kind, const char *prompt, i64 *ret)
{
    dnd_option o[64];
    const u32 k = enum_options(c->s, list, kind, o);
    u32 pick = 0;
    TRY(ask_option(c->s, actor_of(c), prompt, cause_of(c), o, k, &pick));
    *ret = o[pick].value;
    return DND_OK;
}
FN(pick_ctypes) // a set: one bit for each type
{
    dnd_option o[64];
    const u32 k = enum_options(c->s, a[0], K_CTYPE, o);
    i64 picks[64];
    u32 n = 0;
    TRY(ask_options(c->s, actor_of(c), "creature_types", cause_of(c), o, k, 1, (i32)k, false, picks, &n));
    for (u32 i = 0; i < n; i++)
        *ret |= (i64)bit64(o[picks[i]].value);
    return DND_OK;
}
FN(pick_damage) { return pick_enum(c, a[0], K_DAMAGE, "damage_type", ret); }
FN(pick_ability) { return pick_enum(c, a[0], K_ABILITY, "ability", ret); }
FN(pick_skill) { return pick_enum(c, a[0], K_SKILL, "skill", ret); }
// Skills by index, tools by definition beyond them.
constexpr i64 TOOL_PROFICIENCY = 64;

static u32 proficiencies_of(session *s, ent *e, dnd_option *o, u32 cap)
{
    u32 k = 0;
    derive(s, e);
    for (u32 i = 0; i < s->db->by_kind[K_SKILL].len && k < cap; i++)
        if (skill_proficient(s, e, i))
            o[k++] = (dnd_option){.label = db_id(s->db, s->db->enum_def[K_SKILL][i]),
                                  .def = s->db->enum_def[K_SKILL][i], .value = i};
    for (u32 i = 0; i < s->db->by_kind[K_ITEM].len && k < cap; i++) {
        const def_id id = s->db->by_kind[K_ITEM].data[i];
        if (db_item(s->db, id)->cat == ITEM_TOOL && item_proficient(s, e, id))
            o[k++] = (dnd_option){.label = db_id(s->db, id), .def = id, .value = TOOL_PROFICIENCY + id};
    }
    return k;
}
FN(has_proficiencies)
{
    dnd_option any;
    ent *e = who(c, a[0]);
    *ret = e != nullptr && proficiencies_of(c->s, e, &any, 1) > 0;
    return DND_OK;
}
FN(pick_proficiency)
{
    dnd_option o[80];
    ent *e = who(c, c->self);
    const u32 n = e != nullptr ? proficiencies_of(c->s, e, o, countof(o)) : 0;
    u32 pick = 0;
    *ret = -1;
    if (n == 0)
        return DND_OK;
    TRY(ask_option(c->s, actor_of(c), "proficiency", cause_of(c), o, n, &pick));
    *ret = o[pick].value;
    return DND_OK;
}
FN(check_uses)
{
    const test_ctx *t = c->test;
    *ret = a[0] >= TOOL_PROFICIENCY ? t->tool == (def_id)(a[0] - TOOL_PROFICIENCY) : a[0] >= 0 && t->skill == a[0];
    return DND_OK;
}
FN(pick_ctype) { return pick_enum(c, a[0], K_CTYPE, "creature_type", ret); }
FN(pick_language) { return pick_enum(c, a[0], K_LANGUAGE, "language", ret); }
FN(pick_direction)
{
    static const dnd_option o[] = {{.label = "north"},      {.label = "northeast", .value = 1},
                                   {.label = "east", .value = 2},  {.label = "southeast", .value = 3},
                                   {.label = "south", .value = 4}, {.label = "southwest", .value = 5},
                                   {.label = "west", .value = 6},  {.label = "northwest", .value = 7}};
    u32 pick = 0;
    TRY(ask_option(c->s, actor_of(c), "compass_direction", cause_of(c), o, countof(o), &pick));
    *ret = pick;
    return DND_OK;
}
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
    ent *e = who(c, a[3] != 0 ? a[3] : actor_of(c));
    if (e == nullptr || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE) {
        *ret = e != nullptr ? point_pack(e->pos) : 0;
        return DND_OK;
    }
    const ent *from = a[2] != 0 && who(c, a[2]) != nullptr ? who(c, a[2]) : e;
    const dnd_decision q = {.kind = DND_DECIDE_POINT, .entity = e->h.id, .prompt = "point", .def = cause_of(c),
                            .origin = {from->pos.x, from->pos.y, from->pos.z, from->pos.map, 0}, .range = (i32)a[0],
                            .in_sight = a[1] != 0, .subject = from != e ? from->h.id : 0};
    i64 v[4] = {};
    u32 n = 0;
    use_ctx *u = own_use(c);
    const dnd_command *cmd = u != nullptr && u->actor == e->h.id ? u->cmd : nullptr;
    const bool named = cmd != nullptr && cmd->has_point && !u->has_point; // the command said where, besides at whom
    if (named) {
        const i64 at[] = {cmd->point.x, cmd->point.y, cmd->point.z, cmd->point.corner};
        for (n = 0; n < countof(at); n++)
            v[n] = at[n];
        if (!answer_fits(c->s, &q, v, n))
            return refuse(c->s, DND_E_RANGE, "out_of_range", q.def, e->h.id, q.range);
    } else {
        TRY(ask(c->s, &q, v, 4, &n));
    }
    const point p = answer_point(c->s, &q, v, n);
    if (named) {
        u->point = p;
        u->has_point = true;
    }
    *ret = point_pack(p);
    return DND_OK;
}
// Stat blocks of some creature types up to a Challenge Rating (in eighths): Wild Shape, Polymorph...
static status pick_stat_block(rctx *c, u64 types, i64 max_cr8, i64 max_size, bool fly, i64 *ret)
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
        if (!(types & bit64(m->ctype)) || m->cr8 > max_cr8 || !m->has_cr || m->size > max_size || m->is_object ||
            (!fly && m->speed[MM_FLY] > 0))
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
FN(pick_monster) { return pick_stat_block(c, bit64((u32)a[0] & 63), a[1], a[2], a[3] != 0, ret); }
FN(pick_any_monster)
{
    const i64 *items;
    u64 only = 0, not = 0;
    for (u32 i = 0, n = list_get(c->s, a[2], &items); i < n; i++)
        not |= bit64((u32)items[i] & 63);
    for (u32 i = 0, n = list_get(c->s, a[3], &items); i < n; i++)
        only |= bit64((u32)items[i] & 63);
    return pick_stat_block(c, only != 0 ? only : ~not, a[0], a[1], true, ret);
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
static status ask_spell(rctx *c, dnd_option *o, u32 n, i64 *ret)
{
    u32 pick = 0;
    if (n > 0)
        TRY(ask_option(c->s, actor_of(c), "spell", cause_of(c), o, n, &pick));
    *ret = n > 0 ? o[pick].def : 0;
    return DND_OK;
}
FN(pick_prepared) // among the leveled spells the actor could cast
{
    session *s = c->s;
    ent *e = who(c, actor_of(c));
    def_id list[256];
    dnd_option o[256];
    u32 n = 0;
    const u32 total = e != nullptr ? list_spells(s, e, list, countof(list)) : 0;
    for (u32 i = 0; i < total; i++) {
        const spell_def *q = db_spell(s->db, list[i]);
        if (q->level >= 1 && q->level <= a[0] && q->act.triggers.n == 0)
            o[n++] = (dnd_option){.label = db_id(s->db, list[i]), .def = list[i], .value = list[i]};
    }
    return ask_spell(c, o, n, ret);
}
FN(pick_any_spell)
{
    session *s = c->s;
    const dnd_content *db = s->db;
    const u32 total = db->by_kind[K_SPELL].len;
    dnd_option *o = arena_array(&s->tmp, dnd_option, total + 1);
    if (o == nullptr)
        return DND_E_NOMEM;
    u32 n = 0;
    for (u32 i = 0; i < total; i++) {
        const def_id id = db->by_kind[K_SPELL].data[i];
        if (db_spell(db, id)->level <= a[0] && db_spell(db, id)->level >= a[1] && db_spell(db, id)->act.triggers.n == 0)
            o[n++] = (dnd_option){.label = db_id(db, id), .def = id, .value = id};
    }
    return ask_spell(c, o, n, ret);
}
// Kinds of items: 0 any, 1 weapons, 2 armor, 3 magic items, 4 nonmagical weapons, 5 nonmagical ammunition and
// Melee weapons that slash or pierce, 6 potions, 7 weapons and ammunition.
static bool item_fits(session *s, const item *i, i64 filter)
{
    def_id base = 0;
    const item_def *d = weapon_of(s, i, &base);
    const bool magic = db_item(s->db, i->def)->rarity != RARITY_NONE || i->bonus > 0;
    switch (filter) {
    case 1: return d->cat == ITEM_WEAPON;
    case 2: return d->armor != ARMOR_NONE;
    case 3: return magic;
    case 4: return d->cat == ITEM_WEAPON && !magic;
    case 5:
        return !magic && (d->cat == ITEM_AMMO ||
                          ((d->wprops & WP_MELEE) &&
                           dice_type(d->damage) != db_index(s->db, s->db->wk.bludgeoning)));
    case 6: return d->cat == ITEM_POTION;
    case 7: return d->cat == ITEM_WEAPON || d->cat == ITEM_AMMO;
    default: return true;
    }
}
FN(pick_item)
{
    session *s = c->s;
    const ent *e = who(c, a[1] != 0 ? a[1] : actor_of(c));
    dnd_option o[128];
    u32 n = 0;
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0 && n < countof(o);) {
        const item *i = item_get(&s->w, id);
        if (item_fits(s, i, a[0]) && (id != (item_id)a[2] || i->qty > 1))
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
FN(carried)
{
    const ent *e = who(c, a[0]);
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0;) {
        const item *i = item_get(&c->s->w, id);
        if (item_fits(c->s, i, a[1]))
            *ret += i->qty;
        id = i->next;
    }
    return DND_OK;
}

// --- table -----------------------------------------------------------------------------------------------------------
static const builtin TABLE[] = {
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
    {"has_proficiencies", 0, "t:ent -> bool", has_proficiencies, "Is proficient with some skill or tool."},
    {"pick_proficiency", 0, "-> int", pick_proficiency,
     "Chooses one of its own skill or tool proficiencies; -1 if it has none."},
    {"check_uses", CX_TEST, "proficiency:int -> bool", check_uses,
     "The check at hand uses this skill or tool, as chosen by pick_proficiency()."},
    {"pick_creature_type", 0, "from:ints=0 -> ctype", pick_ctype, "Chooses a creature type."},
    {"pick_creature_types", 0, "from:ints=0 -> int", pick_ctypes,
     "Chooses one or more creature types: a set that a variable can hold, see `types_in`."},
    {"pick_language", 0, "from:ints=0 -> language", pick_language, "Chooses a language."},
    {"pick_direction", 0, "-> int", pick_direction, "Chooses a compass direction: 0 north, 2 east, 4 south, 6 west."},
    {"pick_effect", 0, "from:ints, prompt:str=0 -> effect", pick_effect, "Chooses one of several effects."},
    {"pick_point", 0, "range:int, seen:bool=1, from:ent=0, by:ent=0 -> point", pick_point,
     "Chooses a point within range of the actor or of another creature; by = who decides instead of the actor."},
    {"pick_monster", 0, "type:ctype, max_cr8:int, max_size:size=5, fly:bool=1 -> monster", pick_monster,
     "Chooses a stat block by creature type and Challenge Rating (in eighths)."},
    {"pick_any_monster", 0, "max_cr8:int, max_size:size=5, except:ints=0, only:ints=0 -> monster", pick_any_monster,
     "Chooses a stat block of any creature type but the listed ones, or only of these."},
    {"pick_form", 0, "-> monster", pick_form, "Chooses one of the forms learned with `choose form`."},
    {"pick_spell", 0, "list:class, max:int, min:int=0 -> spell", pick_spell,
     "Chooses a spell of a class list by level; spells cast as Reactions are left out."},
    {"pick_prepared", 0, "max:int -> spell", pick_prepared, "Chooses one of the actor's own leveled spells."},
    {"pick_any_spell", 0, "max:int, min:int=0 -> spell", pick_any_spell, "Chooses any spell of these levels."},
    {"pick_item", 0, "filter:int=0, of:ent=0, except:item=0 -> item", pick_item,
     "Chooses a carried item: 0 any, 1 weapon, 2 armor, 3 magic item, 4 nonmagical weapon, "
     "5 nonmagical ammunition or blade, 6 potion, 7 weapon or ammunition."},
    {"carried", 0, "t:ent, filter:int=0 -> int", carried, "Number of carried items of a kind, see `pick_item`."},
};
const builtin_table API_CHOOSE = {TABLE, countof(TABLE)};
