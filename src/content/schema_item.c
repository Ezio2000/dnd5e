// Items: mundane gear, weapons, armor, tools and magic items.
#include "content/schema.h"

static const char *const WPROPS[] = {
#define X(n, s) s,
    WPROP_LIST(X)
#undef X
};
static const char *const SLOTS[] = {
#define X(n, s) s,
    SLOT_LIST(X)
#undef X
};

// `finesse`, `[finesse light]` or `finesse|light`
u32 parse_wprops(cc *c)
{
    u32 mask = 0;
    const bool list = cc_accept(c, '[');
    do {
        const i32 i = word_index(cc_ident(c), WPROPS, WPB_COUNT);
        if (i < 0)
            cc_error(c, "unknown weapon property '%v'", c->prev.text);
        else
            mask |= UINT32_C(1) << i;
        if (cc_accept(c, '|') || cc_accept(c, ','))
            continue;
        if (!list)
            break;
    } while (!cc_is(c, ']') && c->tok.kind != TK_EOF);
    if (list)
        cc_expect(c, ']');
    return mask;
}

static dice_t const_dice(cc *c, vtype want)
{
    const value_src v = cc_expr_value(c, want, 0, nullptr);
    if (!v.is_const && c->err == DND_OK)
        cc_error(c, "expected constant dice");
    return v.k;
}

// Weight in hundredths of a pound: `3`, `1/4`, `2 1/2`
static i32 parse_weight(cc *c)
{
    i32 w = cc_int(c);
    if (cc_accept(c, '/'))
        return w * 100 / imax(cc_int(c), 1);
    w *= 100;
    if (c->tok.kind == TK_INT) {
        const i32 n = cc_int(c);
        cc_expect(c, '/');
        w += n * 100 / imax(cc_int(c), 1);
    }
    return w;
}

void parse_item_refs(cc *c, item_refs *out)
{
    cc_expect(c, '[');
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        item_ref r = {.item = cc_ref(c, K_ITEM), .qty = 1};
        if (cc_accept(c, '*'))
            r.qty = cc_int(c);
        slice_push(c, out, &r);
        (void)cc_accept(c, ',');
    }
    cc_expect(c, ']');
}

static void parse_cast(cc *c, item_def *it)
{
    // casts fireball [level 3] [charges 1] [per_level 1 max 9] [dc 15] [attack 7] [uses 1 per dawn] [self] [area 60]
    //       [where CONDITION]
    item_cast k = {.spell = cc_ref(c, K_SPELL)};
    while (!cc_at_end(c)) {
        const sv w = cc_ident(c);
        if (sv_is(w, "level"))
            k.level = (u8)cc_range(c, 0, UINT8_MAX);
        else if (sv_is(w, "charges"))
            k.charges = (u8)cc_range(c, 0, UINT8_MAX);
        else if (sv_is(w, "per_level"))
            k.charges_per_level = (u8)cc_range(c, 0, UINT8_MAX);
        else if (sv_is(w, "max"))
            k.max_level = (u8)cc_range(c, 0, UINT8_MAX);
        else if (sv_is(w, "dc"))
            k.dc = (i8)cc_range(c, INT8_MIN, INT8_MAX);
        else if (sv_is(w, "attack"))
            k.attack = (i8)cc_range(c, INT8_MIN, INT8_MAX);
        else if (sv_is(w, "self"))
            k.self_only = true;
        else if (sv_is(w, "area"))
            k.area = (u8)cc_range(c, 1, UINT8_MAX);
        else if (sv_is(w, "where"))
            k.filter = cc_expr_code(c, VT_BOOL, CX_USE | CX_IT);
        else if (sv_is(w, "uses")) {
            k.uses = (u8)cc_range(c, 0, UINT8_MAX);
            if (!cc_accept_id(c, "per"))
                cc_error(c, "expected 'per'");
            k.per = parse_per(c);
        } else
            cc_error(c, "unknown cast option '%v'", w);
    }
    slice_push(c, &it->casts, &k);
}

static void parse_base(cc *c, item_def *it)
{
    // base weapon martial melee | base armor [medium heavy] | base [longsword shortsword]
    static const char *const armors[] = {"none", "light", "medium", "heavy", "shield"};
    if (cc_accept_id(c, "weapon")) {
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "any"))
                it->base_any |= WP_MELEE | WP_RANGED;
            else if (cc_accept_id(c, "with"))
                it->base_any |= parse_wprops(c);
            else
                it->base_all |= parse_wprops(c);
        }
        return;
    }
    if (cc_accept_id(c, "armor")) {
        const bool list = cc_accept(c, '[');
        do {
            const i32 i = word_index(cc_ident(c), armors, countof(armors));
            if (i < 0)
                cc_error(c, "unknown armor category '%v'", c->prev.text);
            it->base_armor |= (u8)(1u << imax(i, 0));
        } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
        if (list)
            cc_expect(c, ']');
        return;
    }
    const bool list = cc_accept(c, '[');
    do {
        const def_id id = cc_ref(c, K_ITEM);
        slice_push(c, &it->base_items, &id);
        (void)cc_accept(c, ',');
    } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
    if (list)
        cc_expect(c, ']');
}

static bool weapon_or_armor_prop(cc *c, sv key, item_def *it)
{
    static const char *const flags[] = {"simple", "martial", "melee", "ranged"};
    static const u32 bits[] = {WP_SIMPLE, WP_MARTIAL, WP_MELEE, WP_RANGED};
    const i32 f = word_index(key, flags, countof(flags));
    if (f >= 0) {
        it->wprops |= bits[f];
        if (it->slot == SLOT_NONE)
            it->slot = SLOT_MAIN;
        while (c->tok.kind == TK_ID && !cc_at_end(c)) { // `martial melee`
            const i32 g = word_index(c->tok.text, flags, countof(flags));
            if (g < 0)
                break;
            it->wprops |= bits[g];
            cc_next(c);
        }
        return true;
    }
    if (sv_is(key, "damage")) {
        it->damage = const_dice(c, VT_DMG);
    } else if (sv_is(key, "versatile")) {
        it->versatile = const_dice(c, VT_DICE);
        it->wprops |= WP_VERSATILE;
    } else if (sv_is(key, "props")) {
        it->wprops |= parse_wprops(c);
    } else if (sv_is(key, "thrown")) {
        it->wprops |= WP_THROWN;
        it->range = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        it->range_long = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    } else if (sv_is(key, "fires")) { // fires arrow 80 320
        it->wprops |= WP_AMMUNITION;
        it->ammo = cc_ref(c, K_ITEM);
        it->range = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        it->range_long = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    } else if (sv_is(key, "mastery")) {
        it->mastery = (u8)(cc_enum(c, K_MASTERY) + 1);
    } else if (sv_is(key, "light_armor") || sv_is(key, "medium_armor") || sv_is(key, "heavy_armor")) {
        // light_armor 11 | medium_armor 14 | heavy_armor 16 [str 13] [stealth_disadvantage]
        it->armor = sv_is(key, "light_armor")    ? ARMOR_LIGHT
                    : sv_is(key, "medium_armor") ? ARMOR_MEDIUM
                                                 : ARMOR_HEAVY;
        it->slot = SLOT_ARMOR;
        it->ac = (i8)cc_range(c, INT8_MIN, INT8_MAX);
        it->dex_cap = it->armor == ARMOR_LIGHT ? 127 : it->armor == ARMOR_MEDIUM ? 2 : 0;
        it->don_s = it->armor == ARMOR_LIGHT ? 60 : it->armor == ARMOR_MEDIUM ? 300 : 600;
        it->doff_s = it->armor == ARMOR_HEAVY ? 300 : 60;
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "str"))
                it->str_req = (u8)cc_range(c, 0, UINT8_MAX);
            else if (cc_accept_id(c, "stealth_disadvantage"))
                it->stealth_dis = true;
            else {
                cc_error(c, "unexpected '%v'", c->tok.text);
                break;
            }
        }
    } else if (sv_is(key, "shield_ac")) {
        it->armor = ARMOR_SHIELD;
        it->slot = SLOT_OFF;
        it->ac = (i8)cc_range(c, INT8_MIN, INT8_MAX);
    } else {
        return false;
    }
    return true;
}

bool item_prop(cc *c, sv key, void *data)
{
    item_def *it = data;
    static const char *const rarities[] = {"none", "common", "uncommon", "rare", "very_rare",
                                           "legendary", "artifact"};
    if (weapon_or_armor_prop(c, key, it))
        return true;
    if (sv_is(key, "cost")) {
        it->cost_cp = cc_int(c);
    } else if (sv_is(key, "weight")) {
        it->weight = parse_weight(c);
    } else if (sv_is(key, "base_cost")) { // so many times what its base costs or weighs
        it->base_cost = (u8)cc_range(c, 1, 100);
    } else if (sv_is(key, "base_weight")) {
        it->base_weight = (u8)cc_range(c, 1, 100);
    } else if (sv_is(key, "hood")) {
        it->hood = (i16)cc_range(c, 0, 1'000);
    } else if (sv_is(key, "bundle")) {
        it->bundle = cc_int(c);
        it->stackable = true;
    } else if (sv_is(key, "stackable")) {
        it->stackable = true;
    } else if (sv_is(key, "supplies")) {
        it->supplies = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "consumable")) {
        it->consumable = it->stackable = true;
    } else if (sv_is(key, "slot")) {
        const i32 s = word_index(cc_ident(c), SLOTS, SLOT_COUNT);
        if (s < 0)
            cc_error(c, "unknown slot '%v'", c->prev.text);
        it->slot = (enum item_slot)imax(s, 0);
    } else if (sv_is(key, "rarity")) {
        const i32 r = word_index(cc_ident(c), rarities, countof(rarities));
        if (r < 0)
            cc_error(c, "unknown rarity '%v'", c->prev.text);
        it->rarity = (enum rarity)imax(r, 0);
    } else if (sv_is(key, "attunement")) { // attunement [when EXPR] ["by a Cleric"]
        it->attune = true;
        if (cc_accept_id(c, "when"))
            it->attune_req = cc_expr_code(c, VT_BOOL, 0);
        if (c->tok.kind == TK_STR)
            it->attune_text = cc_string(c);
    } else if (sv_is(key, "cursed")) {
        it->cursed = true;
    } else if (sv_is(key, "base")) {
        parse_base(c, it);
    } else if (sv_is(key, "magic_bonus")) {
        it->bonus = (i8)cc_range(c, INT8_MIN, INT8_MAX);
    } else if (sv_is(key, "charges")) { // charges 7 | charges 1d6 + 3 | charges 1d10 max 50
        if (c->tok.kind == TK_DICE) {
            const dice_t d = const_dice(c, VT_DICE);
            it->charges_dice = d;
            it->charges = (i16)(cc_accept_id(c, "max") ? cc_int(c) : dice_max(d));
        } else {
            it->charges = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        }
    } else if (sv_is(key, "recharge")) { // recharge 1d6+1 dawn | recharge all dawn
        if (cc_accept_id(c, "all"))
            it->recharge_all = true;
        else
            it->recharge = const_dice(c, VT_DICE);
        it->recharge_per = parse_per(c);
    } else if (sv_is(key, "fragile")) {
        it->destroy_on_empty = true;
    } else if (sv_is(key, "used_up")) {
        it->used_up = true;
    } else if (sv_is(key, "on_empty")) {
        it->on_empty = cc_block_code(c, 0);
    } else if (sv_is(key, "while_carried")) { // { effect properties }
        if (it->burden == 0)
            it->burden = implicit_def(c, K_EFFECT, CAT_EFFECT, "burden");
        if (it->burden != 0) {
            const def_id saved = c->scope;
            effect_def *e = c->db->defs.data[it->burden].data;
            e->magical = it->rarity != RARITY_NONE;
            c->scope = it->burden;
            parse_body(c, effect_prop, e);
            c->scope = saved;
        }
    } else if (sv_is(key, "mithral")) {
        it->mithral = true;
    } else if (sv_is(key, "while_lit")) {
        it->while_lit = true;
    } else if (sv_is(key, "fuel")) {
        it->fuel = cc_ref(c, K_ITEM);
    } else if (sv_is(key, "casts")) {
        parse_cast(c, it);
    } else if (sv_is(key, "contents")) {
        parse_item_refs(c, &it->contents);
    } else if (sv_is(key, "capacity")) {
        it->capacity = parse_weight(c);
    } else if (sv_is(key, "light")) {
        it->light_bright = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        it->light_dim = cc_at_end(c) ? 0 : (i16)cc_range(c, INT16_MIN, INT16_MAX);
    } else if (sv_is(key, "burns")) {
        it->burn_s = cc_int(c);
    } else if (sv_is(key, "focus")) {
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "arcane"))
                it->focus_arcane = true;
            else if (cc_accept_id(c, "druidic"))
                it->focus_druid = true;
            else if (cc_accept_id(c, "holy"))
                it->focus_holy = true;
            else if (cc_accept_id(c, "pouch"))
                it->component_pouch = true;
            else {
                cc_error(c, "unknown focus '%v'", c->tok.text);
                break;
            }
        }
    } else if (sv_is(key, "ability")) {
        it->tool_ability = (u8)cc_enum(c, K_ABILITY);
    } else if (sv_is(key, "utilize")) { // utilize "Pick a lock" 15
        tool_use u = {.name = cc_string(c)};
        u.dc = (u8)cc_range(c, 0, UINT8_MAX);
        slice_push(c, &it->tool_uses, &u);
    } else if (sv_is(key, "group")) {
        it->group = cc_ref(c, K_ITEM);
    } else if (sv_is(key, "crafts")) {
        cc_expect(c, '[');
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
            const def_id id = cc_ref(c, K_ITEM);
            slice_push(c, &it->crafts, &id);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else if (sv_is(key, "stat_block")) {
        it->mount = cc_ref(c, K_MONSTER);
    } else if ((sv_is(key, "action") || sv_is(key, "bonus_action") || sv_is(key, "reaction") ||
                sv_is(key, "free_action") || sv_is(key, "attack")) &&
               (it->effect == 0 || ((const effect_def *)c->db->defs.data[it->effect].data)->n_vars == 0)) {
        // (After `vars` the actions belong to the effect as well, so that they can use them.)
        const def_id id = parse_def_or_ref(c, K_ACTION, nullptr);
        slice_push(c, &it->actions, &id);
    } else {
        // Anything else belongs to the effect the item has on its user.
        if (it->effect == 0)
            it->effect = implicit_def(c, K_EFFECT, CAT_EFFECT, "magic");
        if (it->effect == 0)
            return true;
        effect_def *e = c->db->defs.data[it->effect].data;
        e->magical = it->rarity != RARITY_NONE;
        const def_id saved = c->scope;
        const var_decl *vars = c->vars;
        const u32 n = c->n_vars;
        c->scope = it->effect;
        c->vars = e->vars;
        c->n_vars = EFFECT_VARS;
        const bool ok = effect_prop(c, key, e);
        c->scope = saved;
        c->vars = vars;
        c->n_vars = n;
        return ok;
    }
    return true;
}
