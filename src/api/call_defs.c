// The compendium: definitions of the content packs as JSON, for tooltips, shops, builders and wikis.
#include "api/call.h"

#define X(n, s) s,
const char *const SIZES[] = {"tiny", "small", "medium", "large", "huge", "gargantuan"};
const char *const MODES[] = {MOVE_MODE_LIST(X)};
const char *const SLOT_NAMES[] = {SLOT_LIST(X)};
static const char *const EFFECT_CATS[] = {EFFECT_CAT_LIST(X)};
#undef X
#define X(n, s, c, a, b, d) s,
static const char *const EVENT_NAMES[] = {EVENT_LIST(X)};
#undef X
const char *const COSTS[] = {"action", "bonus", "reaction", "free", "attack",
                             "legendary", "movement", "time", "lair", "object"};
const char *const RARITIES[] = {"none", "common", "uncommon", "rare", "very_rare", "legendary", "artifact"};
static const char *const PERIODS[] = {"", "turn", "round", "short_rest", "long_rest", "dawn", "recharge",
                                      "combat", "ever", "dusk", "cooldown"};
static const char *const ITEM_CATS[] = {"gear", "weapon", "armor", "shield", "tool", "ammunition", "potion",
                                        "scroll", "ring", "rod", "staff", "wand", "wondrous", "treasure",
                                        "mount_gear"};
static const char *const RENEWALS[] = {"never", "level", "long_rest", "rest"};
static const char *const ABILITIES[] = {"str", "dex", "con", "int", "wis", "cha"};

// --- pieces ----------------------------------------------------------------------------------------------------------
static void when_true(jw *w, const char *key, bool v)
{
    if (v)
        JW_BOOL(w, key, true);
}

static void when_nonzero(jw *w, const char *key, i64 v)
{
    if (v != 0)
        JW_INT(w, key, v);
}

// Numbers that depend on the creature or the moment are left out.
static void write_num(jw *w, const char *key, num n)
{
    if (num_present(n) && n.code.at == 0 && n.k != 0)
        JW_INT(w, key, n.k);
}

static void write_text(jw *w, const session *s, const char *key, str_id text)
{
    if (text != 0)
        JW_STR(w, key, db_str(s->db, text));
}

static u32 put_int(char *out, i32 v)
{
    char digits[12];
    u32 n = 0, k = 0;
    if (v < 0)
        out[k++] = '-';
    for (u32 u = v < 0 ? 0u - (u32)v : (u32)v; u > 0 || n == 0; u /= 10)
        digits[n++] = (char)('0' + u % 10);
    while (n > 0)
        out[k++] = digits[--n];
    return k;
}

static void write_dice(jw *w, const char *key, dice_t d) // "2d6+3"
{
    char text[48];
    u32 n = 0;
    if (d == 0)
        return;
    if (dice_n(d) > 0) {
        n += put_int(text, dice_signed(d));
        text[n++] = 'd';
        n += put_int(text + n, dice_sides(d));
    }
    if (dice_bonus(d) != 0 || n == 0) {
        if (n > 0 && dice_bonus(d) > 0)
            text[n++] = '+';
        n += put_int(text + n, dice_bonus(d));
    }
    jw_key(w, key);
    jw_str(w, (sv){text, n});
}

static void write_damage(jw *w, const session *s, dice_t d)
{
    jw_open(w, '{');
    write_dice(w, "dice", d);
    if (dice_type(d) < 64)
        write_def(w, s, "type", s->db->enum_def[K_DAMAGE][dice_type(d)]);
    jw_close(w, '}');
}

#define WRITE_IDS(w, s, key, list) write_ids((w), (s), (key), (list).p, (list).n)
static void write_ids(jw *w, const session *s, const char *key, const def_id *p, u32 n)
{
    if (n == 0)
        return;
    jw_key(w, key);
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++)
        jw_cstr(w, db_id(s->db, p[i]));
    jw_close(w, ']');
}

static void write_items(jw *w, const session *s, const char *key, const item_refs *list)
{
    if (list->n == 0)
        return;
    jw_key(w, key);
    jw_open(w, '[');
    for (u32 i = 0; i < list->n; i++) {
        jw_open(w, '{');
        write_def(w, s, "item", list->p[i].item);
        JW_INT(w, "quantity", list->p[i].qty);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_mask(jw *w, const char *key, const char *const *names, u32 n, u64 mask)
{
    if (mask == 0)
        return;
    jw_key(w, key);
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++)
        if (mask & bit64(i))
            jw_cstr(w, names[i]);
    jw_close(w, ']');
}

static void write_wprops(jw *w, const session *s, const char *key, u32 mask)
{
    if (mask == 0)
        return;
    jw_key(w, key);
    jw_open(w, '[');
    for (u32 i = 0; i < WPB_COUNT; i++)
        if (mask & (UINT32_C(1) << i))
            jw_cstr(w, db_str(s->db, s->db->wprop_name[i]));
    jw_close(w, ']');
}

void write_target_spec(jw *w, const action_def *a)
{
    static const char *const kinds[] = {"none", "self", "creature", "object", "creature_or_object",
                                        "point", "area", "corpse", "item", "cells"};
    static const char *const shapes[] = {AREA_NAMES};
    static const char *const relations[] = {"any", "ally", "enemy", "other", "willing", "chosen"};
    const target_spec *t = &a->tgt;
    JW_STR(w, "target", kinds[t->kind]);
    if (t->rel != REL_ANY)
        JW_STR(w, "who", relations[t->rel]);
    if (t->unlimited)
        JW_BOOL(w, "any_number", true);
    else if (t->count.code.at == 0 && t->count.k > 1)
        JW_INT(w, "count", t->count.k);
    when_true(w, "optional", t->optional);
    when_true(w, "or_point", t->or_point);
    when_true(w, "seen", t->must_see);
    when_true(w, "held_inside", t->held_inside);
    if (a->range.k == RANGE_UNLIMITED)
        JW_BOOL(w, "unlimited_range", true);
    else if (a->range.code.at == 0 && a->range.k != 0)
        JW_INT(w, "range", a->range.k == RANGE_TOUCH ? 5 : a->range.k);
    when_nonzero(w, "long_range", a->range_long);
    if (t->area.shape != AREA_NONE) {
        JW_STR(w, "area", shapes[t->area.shape]);
        write_num(w, "size", t->area.size);
        if (t->area.width.k > 0)
            JW_INT(w, "width", t->area.width.k);
        when_true(w, "from_self", t->area.from_self);
    }
}

// --- actions ---------------------------------------------------------------------------------------------------------
static void write_triggers(jw *w, const action_def *a)
{
    if (a->triggers.n == 0)
        return;
    jw_key(w, "triggers");
    jw_open(w, '[');
    for (u32 i = 0; i < a->triggers.n; i++)
        jw_cstr(w, EVENT_NAMES[a->triggers.p[i].hook / EV_ROLES]);
    jw_close(w, ']');
}

static void write_uses(jw *w, const session *s, const action_def *a)
{
    if (a->per == PER_RECHARGE) {
        JW_INT(w, "recharge", a->recharge);
    } else if (a->per == PER_COOLDOWN) {
        write_num(w, "cooldown", a->uses);
    } else if (a->per != PER_NONE) {
        write_num(w, "uses", a->uses);
        JW_STR(w, "per", PERIODS[a->per]);
        when_nonzero(w, "uses_in_lair", a->uses_lair);
    }
    write_def(w, s, "shares_uses_with", a->shared_use);
    write_def(w, s, "resource", a->resource);
    if (a->resource != 0)
        write_num(w, "spends", a->spend);
    if (a->charges.k > 0) {
        JW_INT(w, "charges", a->charges.k);
        when_nonzero(w, "charges_maximum", a->charges_max);
    }
}

static void write_attack_roll(jw *w, const session *s, const action_def *a)
{
    static const char *const forms[] = {"", "melee", "ranged", "melee_or_ranged"};
    JW_STR(w, "attack", forms[a->form]);
    write_num(w, "bonus", a->atk);
    if (a->form & ATKF_MELEE)
        JW_INT(w, "reach", a->reach);
    jw_key(w, "damage");
    jw_open(w, '[');
    for (u32 i = 0; i < a->damage.n; i++)
        if (a->damage.p[i].code.at == 0)
            write_damage(w, s, a->damage.p[i].dice);
    jw_close(w, ']');
    write_wprops(w, s, "properties", a->wprops);
}

static void write_action_def(jw *w, session *s, const action_def *a)
{
    JW_STR(w, "cost", COSTS[a->cost]);
    if (a->cost == COST_LEGENDARY || a->cost == COST_MOVE)
        JW_INT(w, "cost_amount", a->cost_n);
    when_nonzero(w, "minutes", a->minutes);
    when_true(w, "magic", (a->flags & AF_MAGIC) != 0);
    when_true(w, "utilize", (a->flags & AF_UTILIZE) != 0);
    when_true(w, "universal", (a->flags & AF_UNIVERSAL) != 0);
    when_true(w, "hidden", (a->flags & AF_HIDDEN) != 0);
    when_true(w, "offered_to_all", (a->flags & AF_OFFERED) != 0);
    when_true(w, "only_in_lair", (a->flags & AF_LAIR_ONLY) != 0);
    when_true(w, "calls_for_saves", (a->flags & AF_SAVES) != 0);
    when_true(w, "deals_damage", (a->flags & AF_DAMAGES) != 0 || a->form != ATKF_NONE);
    write_uses(w, s, a);
    write_triggers(w, a);
    write_num(w, "dc", a->dc);
    write_num(w, "to_hit", a->to_hit);
    write_target_spec(w, a);
    if (a->form != ATKF_NONE)
        write_attack_roll(w, s, a);
    write_def(w, s, "casts", a->casts);
    if (a->casts != 0)
        write_num(w, "cast_level", a->cast_level);
    if (a->flags & AF_MULTI) { // so many of these, so many of those
        jw_key(w, "multiattack");
        jw_open(w, '[');
        for (u32 i = 0; i < a->multi.n; i++) {
            jw_open(w, '{');
            write_num(w, "count", a->multi.p[i].count);
            WRITE_IDS(w, s, "options", a->multi.p[i].options);
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
    if (a->spells.n > 0) {
        if (a->cast_ability < 6)
            JW_STR(w, "ability", ABILITIES[a->cast_ability]);
        when_nonzero(w, "spell_attack", a->cast_attack);
        jw_key(w, "spells");
        jw_open(w, '[');
        for (u32 i = 0; i < a->spells.n; i++) {
            const monster_spell *k = &a->spells.p[i];
            jw_open(w, '{');
            write_def(w, s, "spell", k->spell);
            when_nonzero(w, "uses", k->uses);
            when_nonzero(w, "level", k->level);
            when_true(w, "self_only", k->self_only);
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
}

static void write_spell_def(jw *w, session *s, const spell_def *d)
{
    JW_INT(w, "level", d->level);
    write_def(w, s, "school", s->db->enum_def[K_SCHOOL][d->school]);
    WRITE_IDS(w, s, "classes", d->classes);
    when_true(w, "ritual", d->ritual);
    JW_BOOL(w, "verbal", (d->components & COMP_V) != 0);
    JW_BOOL(w, "somatic", (d->components & COMP_S) != 0);
    if (d->components & COMP_M) {
        JW_STR(w, "material", db_str(s->db, d->material));
        when_nonzero(w, "material_cp", d->material_cp);
        when_true(w, "material_consumed", d->consumed);
    }
    JW_BOOL(w, "concentration", d->dur.concentration);
    static const char *const kinds[] = {"instantaneous", "timed", "until_dispelled", "special"};
    JW_STR(w, "duration", kinds[d->dur.kind]);
    if (d->dur.kind == DUR_TIME)
        JW_INT(w, "seconds", d->dur.seconds);
    write_action_def(w, s, &d->act);
}

// --- monsters --------------------------------------------------------------------------------------------------------
static void write_named(jw *w, const session *s, const char *key, const def_id *p, u32 n, u32 stride)
{
    if (n == 0)
        return;
    jw_key(w, key);
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        const def_id d = *(const def_id *)(const void *)((const u8 *)p + (usize)i * stride);
        jw_open(w, '{');
        write_def(w, s, "id", d);
        JW_STR(w, "name", db_name(s->db, d));
        write_text(w, s, "text", db_def(s->db, d)->text);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_senses(jw *w, const monster_def *d)
{
    jw_key(w, "senses");
    jw_open(w, '{');
    when_nonzero(w, "darkvision", d->darkvision);
    when_nonzero(w, "blindsight", d->blindsight);
    when_nonzero(w, "tremorsense", d->tremorsense);
    when_nonzero(w, "truesight", d->truesight);
    when_nonzero(w, "telepathy", d->telepathy);
    when_true(w, "blind_beyond", d->blind_beyond);
    JW_INT(w, "passive_perception", d->passive);
    jw_close(w, '}');
}

static void write_monster_def(jw *w, session *s, const monster_def *d)
{
    const dnd_content *db = s->db;
    JW_STR(w, "size", SIZES[d->size]);
    write_mask(w, "sizes", SIZES, 6, d->size_mask);
    write_def(w, s, "type", db->enum_def[K_CTYPE][d->ctype]);
    WRITE_IDS(w, s, "tags", d->tags);
    write_text(w, s, "alignment", d->alignment);
    when_true(w, "object", d->is_object);
    write_num(w, "ac", d->ac);
    JW_INT(w, "initiative", d->init_bonus);
    JW_INT(w, "initiative_score", 10 + d->init_bonus + d->init_score_bonus);
    JW_INT(w, "hp", d->hp_avg);
    write_dice(w, "hp_dice", d->hp);
    when_nonzero(w, "damage_threshold", d->threshold);
    jw_key(w, "speed");
    jw_open(w, '{');
    for (u32 i = 0; i < MM_COUNT; i++)
        when_nonzero(w, MODES[i], d->speed[i]);
    when_true(w, "hover", d->hover);
    jw_close(w, '}');
    jw_key(w, "abilities");
    jw_open(w, '{');
    for (u32 i = 0; i < 6; i++)
        JW_INT(w, ABILITIES[i], d->ability[i]);
    jw_close(w, '}');
    jw_key(w, "saves");
    jw_open(w, '{');
    for (u32 i = 0; i < 6; i++)
        JW_INT(w, ABILITIES[i], d->save[i] != INT8_MIN ? d->save[i] : floor_div(d->ability[i] - 10, 2));
    jw_close(w, '}');
    jw_key(w, "skills");
    jw_open(w, '{');
    for (u32 i = 0; i < d->skills.n; i++)
        JW_INT(w, db_id(db, db->enum_def[K_SKILL][d->skills.p[i].skill]), d->skills.p[i].bonus);
    jw_close(w, '}');
    ids_of_mask(w, s, "resistances", db->enum_def[K_DAMAGE], d->resist);
    ids_of_mask(w, s, "immunities", db->enum_def[K_DAMAGE], d->immune);
    ids_of_mask(w, s, "vulnerabilities", db->enum_def[K_DAMAGE], d->vulnerable);
    ids_of_mask(w, s, "condition_immunities", db->conditions, d->cond_immune);
    write_senses(w, d);
    ids_of_mask(w, s, "languages", db->enum_def[K_LANGUAGE], d->languages);
    ids_of_mask(w, s, "understands", db->enum_def[K_LANGUAGE], d->understands);
    write_text(w, s, "language_note", d->language_note);
    if (d->has_cr) {
        static const char *const small[] = {"0", "1/8", "1/4", "", "1/2"};
        if (d->cr8 < 8)
            JW_STR(w, "cr", small[d->cr8]);
        else
            JW_INT(w, "cr", d->cr8 / 8);
        JW_INT(w, "xp", d->xp);
        when_nonzero(w, "xp_in_lair", d->xp_lair);
    }
    JW_INT(w, "proficiency_bonus", d->pb);
    when_nonzero(w, "legendary_actions", d->legendary);
    when_nonzero(w, "legendary_actions_in_lair", d->legendary_lair);
    write_named(w, s, "traits", d->traits.n > 0 ? &d->traits.p[0].def : nullptr, d->traits.n, sizeof(trait_ref));
    jw_key(w, "actions");
    jw_open(w, '[');
    for (u32 i = 0; i < d->actions.n; i++) {
        jw_open(w, '{');
        write_def(w, s, "id", d->actions.p[i]);
        JW_STR(w, "name", db_name(db, d->actions.p[i]));
        write_text(w, s, "text", db_def(db, d->actions.p[i])->text);
        write_action_def(w, s, db_action(db, d->actions.p[i]));
        jw_close(w, '}');
    }
    jw_close(w, ']');
    write_items(w, s, "gear", &d->gear);
}

// --- items -----------------------------------------------------------------------------------------------------------
static void write_base_choice(jw *w, const session *s, const item_def *d)
{
    static const char *const armors[] = {"", "light", "medium", "heavy", "shield"};
    WRITE_IDS(w, s, "base_items", d->base_items);
    write_mask(w, "base_armor", armors, countof(armors), d->base_armor);
    write_wprops(w, s, "base_weapon_with", d->base_all);
    write_wprops(w, s, "base_weapon_with_any", d->base_any);
}

static void write_weapon_and_armor(jw *w, const session *s, const item_def *d)
{
    static const char *const armors[] = {"none", "light", "medium", "heavy", "shield"};
    if (d->damage != 0) {
        jw_key(w, "damage");
        write_damage(w, s, d->damage);
        write_dice(w, "versatile", d->versatile);
    }
    write_wprops(w, s, "properties", d->wprops);
    when_nonzero(w, "range", d->range);
    when_nonzero(w, "long_range", d->range_long);
    write_def(w, s, "ammunition", d->ammo);
    if (d->mastery != 0)
        write_def(w, s, "mastery", s->db->enum_def[K_MASTERY][d->mastery - 1]);
    when_nonzero(w, "magic_bonus", d->bonus);
    if (d->armor == ARMOR_NONE)
        return;
    JW_STR(w, "armor", armors[d->armor]);
    JW_INT(w, "armor_class", d->ac);
    if (d->armor != ARMOR_SHIELD && d->dex_cap != 127)
        JW_INT(w, "dexterity_maximum", d->dex_cap);
    when_nonzero(w, "strength_requirement", d->str_req);
    when_true(w, "stealth_disadvantage", d->stealth_dis);
    when_nonzero(w, "don_seconds", d->don_s);
    when_nonzero(w, "doff_seconds", d->doff_s);
}

static void write_item_casts(jw *w, const session *s, const item_def *d)
{
    if (d->casts.n == 0)
        return;
    jw_key(w, "casts");
    jw_open(w, '[');
    for (u32 i = 0; i < d->casts.n; i++) {
        const item_cast *k = &d->casts.p[i];
        jw_open(w, '{');
        write_def(w, s, "spell", k->spell);
        when_nonzero(w, "level", k->level);
        when_nonzero(w, "level_maximum", k->max_level);
        when_nonzero(w, "charges", k->charges);
        when_nonzero(w, "charges_per_level", k->charges_per_level);
        when_nonzero(w, "dc", k->dc);
        when_nonzero(w, "attack", k->attack);
        when_true(w, "self_only", k->self_only);
        when_nonzero(w, "area_ft", k->area);
        when_true(w, "limited_targets", k->filter.at != 0);
        if (k->per != PER_NONE) {
            JW_INT(w, "uses", k->uses);
            JW_STR(w, "per", PERIODS[k->per]);
        }
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_effect_def(jw *w, session *s, const effect_def *d);

static void write_item_def(jw *w, session *s, const item_def *d)
{
    JW_STR(w, "category", ITEM_CATS[d->cat]);
    if (d->cost_cp >= 0)
        JW_INT(w, "cost_cp", d->cost_cp);
    JW_INT(w, "weight_hundredths_lb", d->weight);
    if (d->bundle > 1)
        JW_INT(w, "sold_by", d->bundle);
    if (d->slot != SLOT_NONE)
        JW_STR(w, "slot", SLOT_NAMES[d->slot]);
    if (d->rarity != RARITY_NONE)
        JW_STR(w, "rarity", RARITIES[d->rarity]);
    if (d->attune) {
        JW_BOOL(w, "attunement", true);
        write_text(w, s, "attunement_by", d->attune_text);
    }
    when_true(w, "cursed", d->cursed);
    when_true(w, "consumable", d->consumable);
    write_base_choice(w, s, d);
    write_weapon_and_armor(w, s, d);
    if (d->charges > 0) {
        JW_INT(w, "charges", d->charges);
        write_dice(w, "charges_when_found", d->charges_dice);
        if (d->recharge_per != PER_NONE) {
            JW_STR(w, "recharges_at", PERIODS[d->recharge_per]);
            write_dice(w, "recharge", d->recharge);
        }
        when_true(w, "destroyed_when_empty", d->used_up);
    }
    write_item_casts(w, s, d);
    when_nonzero(w, "bright_light", d->light_bright);
    when_nonzero(w, "dim_light", d->light_dim);
    when_nonzero(w, "burns_seconds", d->burn_s);
    write_def(w, s, "fuel", d->fuel);
    when_nonzero(w, "capacity_hundredths_lb", d->capacity);
    write_items(w, s, "contents", &d->contents);
    when_true(w, "arcane_focus", d->focus_arcane);
    when_true(w, "druidic_focus", d->focus_druid);
    when_true(w, "holy_symbol", d->focus_holy);
    when_true(w, "component_pouch", d->component_pouch);
    if (d->cat == ITEM_TOOL) {
        JW_STR(w, "ability", ABILITIES[d->tool_ability % 6]);
        write_def(w, s, "group", d->group);
        jw_key(w, "utilize");
        jw_open(w, '[');
        for (u32 i = 0; i < d->tool_uses.n; i++) {
            jw_open(w, '{');
            write_text(w, s, "what", d->tool_uses.p[i].name);
            JW_INT(w, "dc", d->tool_uses.p[i].dc);
            jw_close(w, '}');
        }
        jw_close(w, ']');
        WRITE_IDS(w, s, "crafts", d->crafts);
    }
    write_def(w, s, "stat_block", d->mount);
    write_named(w, s, "actions", d->actions.p, d->actions.n, sizeof(def_id));
    if (d->effect != 0) { // on whoever wears, wields or carries it
        jw_key(w, "effect");
        jw_open(w, '{');
        write_effect_def(w, s, db_effect(s->db, d->effect));
        jw_close(w, '}');
    }
}

// --- characters ------------------------------------------------------------------------------------------------------
static void write_features(jw *w, const session *s, const level_features *f)
{
    jw_key(w, "features");
    jw_open(w, '[');
    for (u32 i = 0; i < f->n; i++) {
        jw_open(w, '{');
        JW_INT(w, "level", f->p[i].level);
        write_def(w, s, "id", f->p[i].feature);
        JW_STR(w, "name", db_name(s->db, f->p[i].feature));
        write_text(w, s, "text", db_def(s->db, f->p[i].feature)->text);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_columns(jw *w, const session *s, const columns *k)
{
    if (k->n == 0)
        return;
    jw_key(w, "table");
    jw_open(w, '{');
    for (u32 i = 0; i < k->n; i++) {
        jw_key(w, db_str(s->db, k->p[i].name));
        jw_open(w, '[');
        for (u32 lv = 0; lv < 20; lv++)
            jw_int(w, k->p[i].v[lv]);
        jw_close(w, ']');
    }
    jw_close(w, '}');
}

static void write_caster(jw *w, const session *s, const caster_spec *k)
{
    static const char *const kinds[] = {"none", "full", "half", "pact", "third"};
    if (k->kind == CASTER_NONE)
        return;
    jw_key(w, "spellcasting");
    jw_open(w, '{');
    JW_STR(w, "progression", kinds[k->kind]);
    JW_STR(w, "ability", ABILITIES[k->ability % 6]);
    JW_STR(w, "changes_prepared_spells", RENEWALS[k->prepare_when]);
    when_true(w, "one_at_a_time", k->prepare_one);
    when_true(w, "spellbook", k->spellbook);
    write_def(w, s, "spell_list", k->list);
    jw_close(w, '}');
}

static void write_equipment(jw *w, const session *s, const equip_options *q)
{
    if (q->n == 0)
        return;
    jw_key(w, "equipment");
    jw_open(w, '[');
    for (u32 i = 0; i < q->n; i++) {
        jw_open(w, '{');
        write_text(w, s, "option", q->p[i].key);
        when_nonzero(w, "money_cp", q->p[i].cp);
        write_items(w, s, "items", &q->p[i].items);
        WRITE_IDS(w, s, "one_of", q->p[i].choice);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_choices(jw *w, const session *s, const effect_def *e)
{
    static const char *const kinds[] = {
        "skill", "expertise", "tool", "language", "feat", "option", "cantrip", "spell", "ability",
        "mastery", "damage_type", "save", "subclass", "spellbook", "skill_or_tool", "form", "known_cantrip"};
    if (e->choices.n == 0)
        return;
    jw_key(w, "choices");
    jw_open(w, '[');
    for (u32 i = 0; i < e->choices.n; i++) {
        const choice_def *c = &e->choices.p[i];
        jw_open(w, '{');
        write_text(w, s, "key", c->key);
        if (c->kind < countof(kinds))
            JW_STR(w, "kind", kinds[c->kind]);
        write_num(w, "count", c->count);
        if (c->kind == CH_SKILL && c->mask != UINT64_MAX)
            ids_of_mask(w, s, "from", s->db->enum_def[K_SKILL], c->mask);
        else
            WRITE_IDS(w, s, "from", c->options);
        write_def(w, s, "list", c->list);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_proficiencies(jw *w, session *s, const char *key, def_id id)
{
    static const char *const armors[] = {"", "light", "medium", "heavy", "shield"};
    if (id == 0)
        return;
    const effect_def *e = db_effect(s->db, id);
    u64 skills = 0, saves = 0, armor = 0;
    jw_key(w, key);
    jw_open(w, '{');
    jw_key(w, "weapons");
    jw_open(w, '[');
    for (u32 i = 0; i < e->mods.n; i++) {
        const modifier *m = &e->mods.p[i];
        skills |= m->stat == ST_PROF_SKILL ? m->sel : 0;
        saves |= m->stat == ST_PROF_SAVE ? m->sel : 0;
        armor |= m->stat == ST_PROF_ARMOR ? m->sel : 0;
        if (m->stat == ST_PROF_WEAPON) {
            jw_open(w, '{');
            write_wprops(w, s, "with", (u32)m->sel);
            write_wprops(w, s, "with_any", (u32)(m->sel >> 32));
            jw_close(w, '}');
        }
    }
    jw_close(w, ']');
    jw_key(w, "tools");
    jw_open(w, '[');
    for (u32 i = 0; i < e->mods.n; i++)
        if (e->mods.p[i].stat == ST_PROF_ITEM)
            jw_cstr(w, db_id(s->db, (def_id)e->mods.p[i].a));
    jw_close(w, ']');
    ids_of_mask(w, s, "skills", s->db->enum_def[K_SKILL], skills);
    write_mask(w, "saves", ABILITIES, 6, saves);
    write_mask(w, "armor", armors, countof(armors), armor);
    write_choices(w, s, e);
    jw_close(w, '}');
}

static void write_class_def(jw *w, session *s, def_id id, const class_def *d)
{
    JW_INT(w, "hit_die", d->hit_die);
    write_mask(w, "primary_abilities", ABILITIES, 6, d->primary);
    when_true(w, "all_primary_abilities_needed", d->primary_all);
    JW_INT(w, "subclass_level", d->subclass_level);
    write_proficiencies(w, s, "proficiencies", d->proficiencies);
    write_proficiencies(w, s, "multiclass_proficiencies", d->multiclass);
    write_caster(w, s, &d->caster);
    write_features(w, s, &d->features);
    write_columns(w, s, &d->columns);
    write_equipment(w, s, &d->equipment);
    jw_key(w, "standard_array");
    jw_open(w, '[');
    for (u32 i = 0; i < 6; i++)
        jw_int(w, d->standard_array[i]);
    jw_close(w, ']');
    jw_key(w, "subclasses");
    jw_open(w, '[');
    for (u32 i = 0; i < s->db->by_kind[K_SUBCLASS].len; i++) {
        const def_id sub = s->db->by_kind[K_SUBCLASS].data[i];
        if (DB_GET(s->db, subclass, sub)->cls == id)
            jw_cstr(w, db_id(s->db, sub));
    }
    jw_close(w, ']');
}

static void write_species_def(jw *w, session *s, const species_def *d)
{
    write_mask(w, "sizes", SIZES, 6, d->size_mask);
    JW_INT(w, "speed", d->speed);
    write_def(w, s, "type", s->db->enum_def[K_CTYPE][d->ctype]);
    write_features(w, s, &d->features);
}

static void write_background_def(jw *w, session *s, const background_def *d)
{
    write_mask(w, "abilities", ABILITIES, 6, d->abilities);
    write_def(w, s, "feat", d->feat);
    write_proficiencies(w, s, "proficiencies", d->proficiencies);
    write_equipment(w, s, &d->equipment);
}

static void write_selection(jw *w, const session *s, const modifier *m)
{
    static const u8 kinds[] = {
#define X(n, str, k) [ST_##n] = k,
        STAT_LIST(X)
#undef X
    };
    static const char *const modes[] = {
#define X(n, str) str,
        MOVE_MODE_LIST(X)
#undef X
    };
    if (m->sel == ~UINT64_C(0))
        return;
    switch (kinds[m->stat]) {
    case SEL_ABILITY: write_mask(w, "of", ABILITIES, 6, m->sel); break;
    case SEL_MODE: write_mask(w, "of", modes, MM_COUNT, m->sel); break;
    case SEL_DAMAGE: ids_of_mask(w, s, "of", s->db->enum_def[K_DAMAGE], m->sel); break;
    case SEL_LANG: ids_of_mask(w, s, "of", s->db->enum_def[K_LANGUAGE], m->sel); break;
    case SEL_CONDITION: ids_of_mask(w, s, "of", s->db->conditions, m->sel); break;
    case SEL_CHECK:
        ids_of_mask(w, s, "of", s->db->enum_def[K_SKILL], m->sel & (bit64(CHECK_ABILITY_SHIFT) - 1));
        write_mask(w, "of_abilities", ABILITIES, 6, m->sel >> CHECK_ABILITY_SHIFT);
        break;
    default: break;
    }
}

// What an effect changes about its owner. Values that depend on the situation are marked as computed.
static void write_modifiers(jw *w, const session *s, const effect_def *d)
{
    static const char *const stats[] = {
#define X(n, str, k) str,
        STAT_LIST(X)
#undef X
    };
    static const char *const flags[] = {
#define X(n, str) str,
        FLAG_LIST(X)
#undef X
    };
    static const char *const ops[] = {"bonus", "set", "at_least", "at_most", "multiply", "grant",
                                      "advantage", "disadvantage", "fail", "succeed"};
    if (d->mods.n > 0) {
        jw_key(w, "modifiers");
        jw_open(w, '[');
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *m = &d->mods.p[i];
            jw_open(w, '{');
            JW_STR(w, "stat", stats[m->stat]);
            JW_STR(w, "op", ops[m->op]);
            write_selection(w, s, m);
            if (m->op == MOP_MUL) {
                JW_INT(w, "numerator", m->a);
                JW_INT(w, "denominator", m->b);
            } else if (m->stat == ST_CHECK_ABILITY) {
                JW_STR(w, "ability", ABILITIES[m->a]);
            } else if (m->value.at != 0) {
                JW_BOOL(w, "computed", true);
            } else if (m->op <= MOP_CAP) {
                JW_INT(w, "value", m->a);
            }
            when_true(w, "of_opponents", m->role != 0);
            when_true(w, "conditional", m->when.at != 0);
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
    bool any = false;
    for (u32 i = 0; i < countof(flags); i++) {
        if (!flag_in(d->flags, (flag_id)i))
            continue;
        if (!any) {
            jw_key(w, "flags");
            jw_open(w, '[');
        }
        any = true;
        jw_cstr(w, flags[i]);
    }
    if (any)
        jw_close(w, ']');
}

static void write_effect_def(jw *w, session *s, const effect_def *d)
{
    static const char *const feats[] = {"origin", "general", "fighting_style", "epic_boon"};
    JW_STR(w, "category", EFFECT_CATS[d->cat]);
    if (d->cat == CAT_FEAT && d->feat_cat < countof(feats))
        JW_STR(w, "feat_category", feats[d->feat_cat]);
    when_nonzero(w, "minimum_level", d->min_level);
    write_text(w, s, "requires", d->requires_text);
    when_true(w, "repeatable", d->repeatable);
    when_true(w, "innate", d->innate);
    when_true(w, "magical", d->magical);
    when_nonzero(w, "maximum_stacks", d->max_stacks);
    if (d->dur.kind == DUR_TIME)
        JW_INT(w, "seconds", d->dur.seconds);
    write_mask(w, "saves_to_end", ABILITIES, 6, d->save_abilities);
    ids_of_mask(w, s, "conditions", s->db->conditions,
                d->conditions & ~(d->cat == CAT_CONDITION ? bit64(d->cond_index) : 0));
    write_num(w, "bright_light", d->light_bright);
    write_num(w, "dim_light", d->light_dim);
    write_modifiers(w, s, d);
    WRITE_IDS(w, s, "resources", d->resources);
    WRITE_IDS(w, s, "grants", d->grants);
    write_choices(w, s, d);
    write_named(w, s, "actions", d->actions.p, d->actions.n, sizeof(def_id));
}

// --- the world -------------------------------------------------------------------------------------------------------
static void write_zone_def(jw *w, session *s, const zone_def *d)
{
    static const char *const shapes[] = {AREA_NAMES};
    static const char *const obscured[] = {"", "lightly", "heavily"};
    JW_STR(w, "area", shapes[d->area.shape]);
    write_num(w, "size", d->area.size);
    if (d->area.width.k > 0)
        JW_INT(w, "width", d->area.width.k);
    if (d->obscured > 0)
        JW_STR(w, "obscured", obscured[d->obscured % 3]);
    when_true(w, "difficult_terrain", d->difficult > 1);
    when_true(w, "darkness", d->magic_dark);
    when_true(w, "silence", d->silence);
    when_true(w, "blocks_movement", d->blocks_move);
    when_true(w, "blocks_sight", d->blocks_sight);
    when_true(w, "antimagic", d->antimagic);
    when_true(w, "secret", d->secret);
    if (d->detect_dc > 0) {
        write_def(w, s, "detected_with", s->db->enum_def[K_SKILL][d->detect_skill]);
        JW_INT(w, "detect_dc", d->detect_dc);
    }
    when_nonzero(w, "bright_light", d->light_bright);
    when_nonzero(w, "dim_light", d->light_dim);
    when_true(w, "surface", d->surface);
    when_true(w, "hazard", d->hazard);
    write_text(w, s, "element", d->element);
    when_nonzero(w, "seconds", d->lasts);
    write_def(w, s, "leaves", d->leaves);
    if (d->reactions.n > 0) {
        jw_key(w, "reactions");
        jw_open(w, '[');
        for (u32 i = 0; i < d->reactions.n; i++) {
            const reaction *r = &d->reactions.p[i];
            jw_open(w, '{');
            write_text(w, s, "to", r->element);
            when_true(w, "stays", r->stays);
            when_true(w, "spreads", r->spreads);
            write_def(w, s, "becomes", r->becomes);
            write_def(w, s, "releases", r->releases);
            when_nonzero(w, "seconds", r->lasts);
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
    write_named(w, s, "actions", d->actions.p, d->actions.n, sizeof(def_id));
}

static void write_table_def(jw *w, session *s, const table_def *d)
{
    write_dice(w, "dice", d->dice);
    jw_key(w, "rows");
    jw_open(w, '[');
    for (u32 i = 0; i < d->rows.n; i++) {
        const table_row *r = &d->rows.p[i];
        jw_open(w, '{');
        JW_INT(w, "from", r->lo);
        JW_INT(w, "to", r->hi);
        write_text(w, s, "text", r->text);
        write_def(w, s, "gives", r->ref);
        write_dice(w, "quantity", r->qty);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_terrain_def(jw *w, session *s, const terrain_def *d)
{
    static const char *const covers[] = {"none", "half", "three_quarters", "total"};
    when_true(w, "blocks_movement", d->blocks_move);
    when_true(w, "blocks_sight", d->blocks_sight);
    when_true(w, "difficult", d->difficult);
    when_true(w, "water", d->liquid);
    when_true(w, "deep", d->deep);
    when_true(w, "climb", d->climb);
    when_true(w, "ice", d->ice);
    when_true(w, "earth", d->earth);
    when_true(w, "smooth", d->smooth);
    if (d->cover > 0)
        JW_STR(w, "cover", covers[d->cover & 3]);
    when_nonzero(w, "obscured", d->obscured);
    write_def(w, s, "surface", d->surface);
    when_true(w, "bottomless", d->bottomless);
}

static void write_small_defs(jw *w, session *s, const defn *q)
{
    static const char *const paces[] = {"slow", "normal", "fast"};
    switch (q->kind) {
    case K_SKILL: JW_STR(w, "ability", ABILITIES[((const skill_def *)q->data)->ability % 6]); break;
    case K_OPTION: JW_INT(w, "default", ((const option_def *)q->data)->value); break;
    case K_SERVICE: {
        const service_def *d = q->data;
        JW_INT(w, "cost_cp", d->cost_cp);
        write_text(w, s, "per", d->unit);
        break;
    }
    case K_RESOURCE: {
        const resource_def *d = q->data;
        write_num(w, "maximum", d->max);
        when_true(w, "all_on_short_rest", d->short_all);
        write_num(w, "short_rest", d->short_regain);
        write_num(w, "long_rest", d->long_regain);
        when_true(w, "renews_at_dawn", d->dawn);
        break;
    }
    case K_VEHICLE: {
        const vehicle_def *d = q->data;
        JW_INT(w, "cost_cp", d->cost_cp);
        JW_INT(w, "tenths_of_miles_per_hour", d->speed10);
        JW_INT(w, "crew", d->crew);
        JW_INT(w, "passengers", d->passengers);
        JW_INT(w, "cargo_lb", d->cargo);
        JW_INT(w, "ac", d->ac);
        JW_INT(w, "hp", d->hp);
        when_nonzero(w, "damage_threshold", d->threshold);
        break;
    }
    case K_BIOME: {
        const biome_def *d = q->data;
        JW_STR(w, "maximum_pace", paces[d->pace % 3]);
        write_dice(w, "encounter_distance_tens_of_feet", d->distance);
        JW_INT(w, "forage_dc", d->forage_dc);
        JW_INT(w, "navigation_dc", d->navigate_dc);
        JW_INT(w, "search_dc", d->search_dc);
        break;
    }
    default: break;
    }
}

static void write_details(jw *w, session *s, def_id id)
{
    const defn *q = db_def(s->db, id);
    write_text(w, s, "text", q->text);
    write_text(w, s, "source", q->source);
    write_def(w, s, "parent", q->parent);
    when_true(w, "narrative", (q->flags & DEFF_NARRATIVE) != 0);
    if (q->tags.n > 0) {
        jw_key(w, "marks");
        jw_open(w, '[');
        for (u32 i = 0; i < q->tags.n; i++)
            jw_cstr(w, db_str(s->db, q->tags.p[i]));
        jw_close(w, ']');
    }
    switch (q->kind) {
    case K_SPELL: write_spell_def(w, s, q->data); break;
    case K_ACTION: write_action_def(w, s, q->data); break;
    case K_MONSTER: write_monster_def(w, s, q->data); break;
    case K_ITEM: write_item_def(w, s, q->data); break;
    case K_EFFECT: write_effect_def(w, s, q->data); break;
    case K_ZONE: write_zone_def(w, s, q->data); break;
    case K_CLASS: write_class_def(w, s, id, q->data); break;
    case K_SUBCLASS: {
        const subclass_def *d = q->data;
        write_def(w, s, "class", d->cls);
        write_caster(w, s, &d->caster);
        write_features(w, s, &d->features);
        write_columns(w, s, &d->columns);
        break;
    }
    case K_SPECIES: write_species_def(w, s, q->data); break;
    case K_BACKGROUND: write_background_def(w, s, q->data); break;
    case K_TABLE: write_table_def(w, s, q->data); break;
    case K_TERRAIN: write_terrain_def(w, s, q->data); break;
    default: write_small_defs(w, s, q); break;
    }
}

// --- requests --------------------------------------------------------------------------------------------------------
static def_kind kind_param(const json *req)
{
    const sv k = json_str(req, "kind");
    for (u32 i = 1; i < K_COUNT; i++)
        if (sv_is(k, kind_keyword((def_kind)i)))
            return (def_kind)i;
    return K_NONE;
}

// {"op": "definition", "kind": "spell", "id": "fireball"}
status query_definition(session *s, const json *req, jw *w)
{
    const def_kind k = kind_param(req);
    const def_id d = k != K_NONE ? db_lookup(s->db, k, str_find(&s->db->strings, json_str(req, "id"))) : 0;
    if (d == 0)
        return refuse(s, DND_E_NOT_FOUND, "unknown_definition", 0, 0, 0);
    JW_STR(w, "id", db_id(s->db, d));
    JW_STR(w, "kind", kind_keyword(k));
    JW_STR(w, "name", db_name(s->db, d));
    write_details(w, s, d);
    return DND_OK;
}

// {"op": "definitions", "kind": "item"[, "details": true][, "from": 0, "count": 50]}
status query_definitions(session *s, const json *req, jw *w)
{
    const def_kind k = kind_param(req);
    if (k == K_NONE)
        return refuse(s, DND_E_ARG, "unknown_kind", 0, 0, 0);
    const bool details = json_int(req, "details", 0) != 0;
    const i64 total = s->db->by_kind[k].len, from = i64_max(json_int(req, "from", 0), 0);
    const i64 until = i64_min(from + i64_max(json_int(req, "count", total), 0), total);
    JW_INT(w, "total", total);
    jw_key(w, "definitions");
    jw_open(w, '[');
    for (i64 i = from; i < until; i++) {
        const def_id d = s->db->by_kind[k].data[i];
        jw_open(w, '{');
        JW_STR(w, "id", db_id(s->db, d));
        JW_STR(w, "name", db_name(s->db, d));
        if (details)
            write_details(w, s, d);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    return DND_OK;
}
