// Effect definitions: conditions, features, traits, feats, spell effects... All of them are bags of
// modifiers, event hooks, flags and grants.
#include "content/schema.h"

static const struct {
    const char *name;
    enum sel_kind sel;
} STATS[] = {
#define X(n, s, k) {s, k},
    STAT_LIST(X)
#undef X
};

static const char *const FLAG_NAMES[] = {
#define X(n, s) s,
    FLAG_LIST(X)
#undef X
};

static const struct {
    const char *name;
    u32 cx;
    const char *roles[EV_ROLES];
} EVENTS[] = {
#define X(n, s, c, a, b, d) {s, c, {a, b, d}},
    EVENT_LIST(X)
#undef X
};

// --- selectors -------------------------------------------------------------------------------------------------------
static u64 condition_bit(cc *c)
{
    const def_id id = cc_ref(c, K_EFFECT);
    const defn *d = db_def(c->db, id);
    if (id != 0 && d->cat != CAT_CONDITION)
        cc_error(c, "'%s' is not a condition", db_str(c->db, d->id));
    return bit64(d->index);
}

static u64 selector_word(cc *c, enum sel_kind kind)
{
    static const char *const attack_words[] = {"melee", "ranged", "weapon", "spell", "unarmed"};
    static const char *const modes[] = {
#define X(n, s) s,
        MOVE_MODE_LIST(X)
#undef X
    };
    static const char *const armors[] = {"none", "light", "medium", "heavy", "shield"};
    i32 i;
    switch (kind) {
    case SEL_ABILITY: return bit64(cc_enum(c, K_ABILITY));
    case SEL_CHECK: {
        if (cc_accept_id(c, "tools"))
            return bit64(CHECK_TOOL_BIT);
        if (cc_accept_id(c, "skills"))
            return bit64(CHECK_ABILITY_SHIFT) - 1;
        const def_id ability = cc_resolve(c, K_ABILITY, c->tok.text);
        if (ability != 0) {
            cc_next(c);
            return bit64(CHECK_ABILITY_SHIFT + db_index(c->db, ability));
        }
        return bit64(cc_enum(c, K_SKILL));
    }
    case SEL_DAMAGE: return bit64(cc_enum(c, K_DAMAGE));
    case SEL_CONDITION: return condition_bit(c);
    case SEL_LANG: return bit64(cc_enum(c, K_LANGUAGE));
    case SEL_MODE: i = word_index(cc_ident(c), modes, countof(modes)); break;
    case SEL_ARMOR: i = word_index(cc_ident(c), armors, countof(armors)); break;
    case SEL_ATTACK: i = word_index(cc_ident(c), attack_words, countof(attack_words)); break;
    default: i = -1; break;
    }
    if (i < 0) {
        cc_error(c, "unknown selector '%v'", c->prev.text);
        return 0;
    }
    return bit64((u32)i);
}

// `x`, `[x y z]`, `all` or `all except [x]`
static u64 selector(cc *c, enum sel_kind kind)
{
    if (cc_accept_id(c, "all"))
        return cc_accept_id(c, "except") ? ~selector(c, kind) : UINT64_MAX;
    if (!cc_accept(c, '['))
        return selector_word(c, kind);
    u64 mask = 0;
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        mask |= selector_word(c, kind);
        (void)cc_accept(c, ',');
    }
    cc_expect(c, ']');
    return mask;
}

static u32 stat_context(stat_id s)
{
    switch (s) {
    case ST_ATTACK:
    case ST_CRIT:
    case ST_ATTACK_ABILITY:
    case ST_WEAPON_DICE: return CX_EFF | CX_TEST | CX_ATK;
    case ST_RESIST:
    case ST_IMMUNE:
    case ST_VULNERABLE:
    case ST_IGNORE_RESIST:
    case ST_DAMAGE: return CX_EFF | CX_DMG | CX_ATK;
    case ST_SAVE:
    case ST_CHECK:
    case ST_D20:
    case ST_INIT:
    case ST_DEATH_SAVE:
    case ST_CONCENTRATION:
    case ST_MIN_D20: return CX_EFF | CX_TEST;
    default: return CX_EFF;
    }
}

static bool parse_stat(cc *c, modifier *m)
{
    const sv name = cc_ident(c);
    i32 s = -1;
    for (u32 i = 0; i < countof(STATS); i++)
        if (sv_is(name, STATS[i].name))
            s = (i32)i;
    if (s < 0) {
        cc_error(c, "unknown statistic '%v'", name);
        return false;
    }
    m->stat = (stat_id)s;
    m->sel = UINT64_MAX;
    if (STATS[s].sel != SEL_NONE) {
        if (cc_accept(c, '.'))
            m->sel = selector_word(c, STATS[s].sel);
        else if (cc_is(c, '['))
            m->sel = selector(c, STATS[s].sel);
    }
    return true;
}

static void parse_when(cc *c, modifier *m)
{
    if (cc_accept_id(c, "as")) {
        if (cc_accept_id(c, "target") || cc_accept_id(c, "source") || cc_accept_id(c, "opponent"))
            m->role = 1;
        else
            cc_error(c, "expected 'as target'");
    }
    if (cc_accept_id(c, "when"))
        m->when = cc_expr_code(c, VT_BOOL, stat_context(m->stat));
}

static void parse_mod_value(cc *c, modifier *m)
{
    vtype got = VT_VOID;
    const value_src v = cc_expr_value(c, VT_VOID, stat_context(m->stat), &got);
    if (got == VT_DICE || got == VT_DMG)
        m->is_dice = true;
    else if (got != VT_INT && got != VT_VAR && got != VT_BOOL && got != VT_SIZE && c->err == DND_OK)
        cc_error(c, "a modifier needs a number or dice, not %s", vt_name(got));
    if (!v.is_const) {
        m->value = v.code;
    } else if (m->is_dice) {
        // Dice constants do not fit into 32 bits: split across the two halves.
        m->a = (i32)(u32)(u64)v.k;
        m->b = (i32)(u32)((u64)v.k >> 32);
    } else {
        m->a = sat_i32(v.k);
    }
}

void parse_proficiency(cc *c, sv what, effect_def *e)
{
    modifier m = {.op = MOP_GRANT};
    if (sv_is(what, "skill")) {
        m.stat = ST_PROF_SKILL;
        m.sel = selector(c, SEL_CHECK);
    } else if (sv_is(what, "save")) {
        m.stat = ST_PROF_SAVE;
        m.sel = selector(c, SEL_ABILITY);
    } else if (sv_is(what, "armor")) {
        m.stat = ST_PROF_ARMOR;
        m.sel = selector(c, SEL_ARMOR);
    } else if (sv_is(what, "weapon")) { // prof weapon martial with finesse|light
        m.stat = ST_PROF_WEAPON;
        m.sel = parse_wprops(c);
        if (cc_accept_id(c, "with"))
            m.sel |= (u64)parse_wprops(c) << 32;
    } else if (sv_is(what, "item") || sv_is(what, "tool")) {
        m.stat = ST_PROF_ITEM;
        const bool list = cc_accept(c, '[');
        do {
            m.a = (i32)cc_ref(c, K_ITEM);
            slice_push(c, &e->mods, &m);
            (void)cc_accept(c, ',');
        } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
        if (list)
            cc_expect(c, ']');
        return;
    } else {
        cc_error(c, "unknown proficiency '%v'", what);
        return;
    }
    parse_when(c, &m);
    slice_push(c, &e->mods, &m);
}

static bool modifier_prop(cc *c, sv key, effect_def *e)
{
    static const struct {
        const char *word;
        mod_op op;
    } ops[] = {
        {"bonus", MOP_ADD}, {"penalty", MOP_ADD}, {"set", MOP_SET}, {"floor", MOP_FLOOR},
        {"cap", MOP_CAP}, {"mult", MOP_MUL}, {"advantage", MOP_ADV}, {"disadvantage", MOP_DIS},
        {"auto_fail", MOP_FAIL}, {"auto_succeed", MOP_SUCCEED},
    };
    modifier m = {};
    u32 i = 0;
    while (i < countof(ops) && !sv_is(key, ops[i].word))
        i++;
    if (i < countof(ops)) {
        m.op = ops[i].op;
        if (!parse_stat(c, &m))
            return true;
        switch (m.op) {
        case MOP_MUL:
            m.a = cc_int(c);
            m.b = cc_accept(c, '/') ? cc_int(c) : 1;
            if (m.b == 0)
                cc_error(c, "division by zero");
            break;
        case MOP_ADV:
        case MOP_DIS:
        case MOP_FAIL:
        case MOP_SUCCEED: break;
        default:
            parse_mod_value(c, &m);
            if (sv_is(key, "penalty")) {
                if (m.is_dice || m.value.at != 0)
                    cc_error(c, "penalties must be constant; write `bonus stat -(...)`");
                m.a = -m.a;
            }
            // `set speed 30` talks about walking; bonuses change every speed.
            if (m.stat == ST_SPEED && m.sel == UINT64_MAX && m.op != MOP_ADD && m.op != MOP_CAP)
                m.sel = bit64(MM_WALK);
            break;
        }
        parse_when(c, &m);
        slice_push(c, &e->mods, &m);
        return true;
    }
    static const struct {
        const char *word;
        stat_id stat;
        enum sel_kind sel;
        mod_op op;
    } sets[] = {
        {"resist", ST_RESIST, SEL_DAMAGE, MOP_GRANT},
        {"vulnerable", ST_VULNERABLE, SEL_DAMAGE, MOP_GRANT},
        {"immune", ST_IMMUNE, SEL_DAMAGE, MOP_GRANT},
        {"ignore_resist", ST_IGNORE_RESIST, SEL_DAMAGE, MOP_GRANT},
        {"immune_condition", ST_COND_IMMUNE, SEL_CONDITION, MOP_GRANT},
        {"reduce", ST_REDUCE, SEL_DAMAGE, MOP_ADD},
        {"attack_ability", ST_ATTACK_ABILITY, SEL_ABILITY, MOP_GRANT},
        {"replace_attack_ability", ST_ATTACK_ABILITY, SEL_ABILITY, MOP_SET},
        {"check_ability", ST_CHECK_ABILITY, SEL_CHECK, MOP_SET}, // check_ability [stealth survival] str
        {"expertise", ST_EXPERTISE, SEL_CHECK, MOP_GRANT},
        {"half_prof", ST_HALF_PROF, SEL_CHECK, MOP_GRANT},
        {"language", ST_LANGUAGE, SEL_LANG, MOP_GRANT},
        {"languages", ST_LANGUAGE, SEL_LANG, MOP_GRANT},
        {"speed_equal", ST_SPEED, SEL_MODE, MOP_GRANT}, // "a Climb Speed equal to your Speed"
    };
    for (i = 0; i < countof(sets); i++) {
        if (!sv_is(key, sets[i].word))
            continue;
        m.stat = sets[i].stat;
        m.op = sets[i].op;
        const def_kind computed = sets[i].sel == SEL_DAMAGE    ? K_DAMAGE
                                  : sets[i].sel == SEL_LANG    ? K_LANGUAGE
                                  : sets[i].sel == SEL_ABILITY ? K_ABILITY
                                                               : K_NONE;
        if (computed != K_NONE && cc_accept_id(c, "by")) // resist by chosen(); negative = nothing
            m.value = cc_expr_code(c, (vtype)(VT_DEF + computed), stat_context(m.stat));
        else
            m.sel = selector(c, sets[i].sel);
        if (m.op == MOP_ADD)
            parse_mod_value(c, &m);
        else if (m.stat == ST_CHECK_ABILITY)
            m.a = (i32)cc_enum(c, K_ABILITY);
        parse_when(c, &m);
        slice_push(c, &e->mods, &m);
        return true;
    }
    if (sv_is(key, "sense")) { // sense darkvision 60; the longest range counts, then bonuses are added
        m.op = MOP_SET;
        if (!parse_stat(c, &m))
            return true;
        parse_mod_value(c, &m);
        parse_when(c, &m);
        slice_push(c, &e->mods, &m);
        return true;
    }
    if (sv_is(key, "prof")) {
        parse_proficiency(c, cc_ident(c), e);
        return true;
    }
    return false;
}

// --- hooks -----------------------------------------------------------------------------------------------------------
enum usage_per parse_per(cc *c)
{
    static const struct {
        const char *word;
        enum usage_per per;
    } words[] = {
        {"turn", PER_TURN}, {"round", PER_ROUND}, {"short", PER_SHORT}, {"long", PER_LONG},
        {"day", PER_LONG}, {"dawn", PER_DAWN}, {"dusk", PER_DUSK}, {"combat", PER_COMBAT}, {"ever", PER_EVER},
    };
    const sv w = cc_ident(c);
    for (u32 i = 0; i < countof(words); i++)
        if (sv_is(w, words[i].word))
            return words[i].per;
    cc_error(c, "unknown period '%v'", w);
    return PER_NONE;
}

// `attack_roll as target` -> hook id; also reports the event's context.
u32 parse_event(cc *c, u32 *cx)
{
    const sv name = cc_ident(c);
    u32 ev = 0;
    while (ev < countof(EVENTS) && !sv_is(name, EVENTS[ev].name))
        ev++;
    if (ev == countof(EVENTS)) {
        cc_error(c, "unknown event '%v'", name);
        return 0;
    }
    u32 role = 0;
    if (cc_accept_id(c, "as")) {
        const sv r = cc_ident(c);
        while (role < EV_ROLES && !(EVENTS[ev].roles[role][0] != '\0' && sv_is(r, EVENTS[ev].roles[role])))
            role++;
        if (role == EV_ROLES) {
            cc_error(c, "event '%s' has no role '%v'", EVENTS[ev].name, r);
            return 0;
        }
    }
    *cx = EVENTS[ev].cx;
    return hook_id((event_id)ev, role);
}

// on enter|end_inside [once turn] [ask "prompt"] [when EXPR] { ... }
u32 parse_hooks(cc *c, u32 base_cx, hook out[MAX_EVENTS_PER_HOOK])
{
    u32 n = 0, cx = ~0u;
    c->in_code = true; // the header may span lines; the block restores property mode
    do {
        if (n == MAX_EVENTS_PER_HOOK) {
            cc_error(c, "too many events in one hook");
            return 0;
        }
        u32 one = 0;
        out[n] = (hook){.id = (u8)parse_event(c, &one)};
        cx &= one & ~CX_ANSWER; // the script may only touch what all of its events provide
        n++;
    } while (cc_accept(c, '|'));
    cx |= base_cx;
    hook h = {};
    for (;;) {
        if (cc_accept_id(c, "once")) {
            h.once = parse_per(c);
        } else if (cc_accept_id(c, "ask")) {
            h.ask = true;
            if (c->tok.kind == TK_STR)
                h.prompt = cc_string(c);
        } else if (cc_accept_id(c, "when")) {
            h.when = cc_expr_code(c, VT_BOOL, cx);
        } else {
            break;
        }
    }
    h.body = cc_block_code(c, cx);
    h.damages = (c->calls & AF_DAMAGES) != 0;
    for (u32 i = 0; i < n; i++) {
        h.id = out[i].id;
        out[i] = h;
    }
    return n;
}

void parse_vars(cc *c, var_decl *vars, code_ref *init, u8 *n) // vars hits = 0, shape: monster
{
    do {
        const str_id name = cc_ident_id(c);
        const u8 type = cc_var_type(c);
        if (*n == EFFECT_VARS) {
            cc_error(c, "too many variables (at most %d)", (i32)EFFECT_VARS);
            return;
        }
        if (cc_accept(c, '='))
            init[*n] = cc_expr_code(c, VT_VOID, CX_EFF | (c->cx & CX_USE) | CX_USE);
        vars[(*n)++] = (var_decl){.name = name, .type = type};
    } while (cc_accept(c, ','));
}

// --- durations -------------------------------------------------------------------------------------------------------
void parse_duration(cc *c, duration *d)
{
    if (cc_accept_id(c, "concentration"))
        d->concentration = true;
    if (cc_accept_id(c, "instant")) {
        d->kind = DUR_INSTANT;
    } else if (cc_accept_id(c, "dispelled") || cc_accept_id(c, "permanent")) {
        d->kind = DUR_DISPELLED;
    } else if (cc_accept_id(c, "special")) {
        d->kind = DUR_SPECIAL;
    } else {
        d->kind = DUR_TIME;
        d->seconds = cc_int(c);
    }
}

// --- choices ---------------------------------------------------------------------------------------------------------
static i32 feat_category(cc *c)
{
    static const char *const cats[] = {"origin", "general", "fighting_style", "epic_boon"};
    const i32 i = word_index(cc_ident(c), cats, countof(cats));
    if (i < 0)
        cc_error(c, "unknown feat category '%v'", c->prev.text);
    return i;
}

static void parse_choice(cc *c, effect_def *e)
{
    static const char *const kinds[] = {
        "skill", "expertise", "tool", "language", "feat", "option", "cantrip", "spell",
        "ability", "mastery", "damage", "save", "subclass", "spellbook", "proficiency", "form",
        "known_cantrip",
    };
    choice_def ch = {.feat_cat = 0xFF, .mask = UINT64_MAX, .spell_max = 9, .amount = 1, .cap = 20, .swap = 1};
    const i32 k = word_index(cc_ident(c), kinds, countof(kinds));
    if (k < 0) {
        cc_error(c, "unknown choice kind '%v'", c->prev.text);
        return;
    }
    ch.kind = (enum choice_kind)k;
    {
        // Default prompt key: "<feature id>.<kind>".
        const sv prefix = sv_from(db_id(c->db, c->scope)), tail = sv_from(kinds[k]);
        char buf[160];
        const u32 n = umin(prefix.n, (u32)sizeof buf - tail.n - 1);
        memcpy(buf, prefix.p, n);
        buf[n] = '.';
        memcpy(buf + n + 1, tail.p, tail.n);
        ch.key = cc_intern(c, (sv){buf, n + 1 + tail.n});
    }
    ch.count = cc_num(c, CX_EFF);
    while (!cc_at_end(c)) {
        const sv w = cc_ident(c);
        if (sv_is(w, "from")) {
            switch (ch.kind) {
            case CH_SKILL:
            case CH_EXPERTISE: ch.mask = selector(c, SEL_CHECK); break;
            case CH_ABILITY:
            case CH_SAVE: ch.mask = selector(c, SEL_ABILITY); break;
            case CH_LANGUAGE: ch.mask = selector(c, SEL_LANG); break;
            case CH_DAMAGE: ch.mask = selector(c, SEL_DAMAGE); break;
            default: {
                const def_kind kind = ch.kind == CH_TOOL || ch.kind == CH_MASTERY ? K_ITEM
                                      : ch.kind == CH_SPELL || ch.kind == CH_CANTRIP ||
                                              ch.kind == CH_SPELLBOOK
                                          ? K_SPELL
                                          : K_EFFECT;
                cc_expect(c, '[');
                while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
                    const def_id id = cc_ref(c, kind);
                    slice_push(c, &ch.options, &id);
                    (void)cc_accept(c, ',');
                }
                cc_expect(c, ']');
                break;
            }
            }
        } else if (sv_is(w, "group")) {
            ch.list = cc_ref(c, K_ITEM);
        } else if (sv_is(w, "category")) {
            ch.feat_cat = (u8)imax(feat_category(c), 0);
        } else if (sv_is(w, "list")) {
            ch.list = cc_ref(c, K_CLASS);
        } else if (sv_is(w, "lists")) { // several class lists: kept in `options`
            cc_expect(c, '[');
            while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
                const def_id id = cc_ref(c, K_CLASS);
                slice_push(c, &ch.options, &id);
                (void)cc_accept(c, ',');
            }
            cc_expect(c, ']');
        } else if (sv_is(w, "where")) {
            ch.where = cc_expr_code(c, VT_BOOL, CX_EFF | CX_FORM);
        } else if (sv_is(w, "school")) {
            ch.mask = cc_enum_mask(c, K_SCHOOL);
        } else if (sv_is(w, "level")) {
            ch.spell_min = ch.spell_max = (u8)cc_range(c, 0, UINT8_MAX);
            if (cc_accept(c, OP2('.', '.')))
                ch.spell_max = (u8)cc_range(c, 0, UINT8_MAX);
        } else if (sv_is(w, "amount")) {
            ch.amount = (u8)cc_range(c, 0, UINT8_MAX);
        } else if (sv_is(w, "max")) {
            ch.cap = (u8)cc_range(c, 0, UINT8_MAX);
        } else if (sv_is(w, "swap")) {
            ch.swap = (u8)cc_range(c, 0, UINT8_MAX);
        } else if (sv_is(w, "first")) {
            ch.first = cc_ref(c, ch.kind == CH_SPELL || ch.kind == CH_CANTRIP ? K_SPELL : K_EFFECT);
        } else if (sv_is(w, "always")) {
            ch.always = true;
        } else if (sv_is(w, "at_will")) {
            ch.at_will = ch.always = true;
        } else if (sv_is(w, "from_book")) {
            ch.from_book = true;
        } else if (sv_is(w, "ritual")) {
            ch.ritual = true;
        } else if (sv_is(w, "that_damages")) {
            ch.need |= AF_DAMAGES;
        } else if (sv_is(w, "that_strikes")) {
            ch.need |= AF_STRIKES;
        } else if (sv_is(w, "free_per")) {
            ch.free_per = parse_per(c);
        } else if (sv_is(w, "with")) {
            ch.wprops = parse_wprops(c);
        } else if (sv_is(w, "renew")) {
            ch.renew = cc_accept_id(c, "level")  ? RENEW_LEVEL
                       : cc_accept_id(c, "rest") ? RENEW_REST
                                                 : (cc_accept_id(c, "long_rest"), RENEW_LONG_REST);
        } else if (sv_is(w, "key")) {
            ch.key = cc_string(c);
        } else {
            cc_error(c, "unknown choice option '%v'", w);
        }
    }
    slice_push(c, &e->choices, &ch);
}

static void parse_spell_grant(cc *c, effect_def *e)
{
    spell_grant g = {.ability = 0xFF, .slots = true, .uses.k = 0};
    g.spell = cc_ref(c, K_SPELL);
    while (!cc_at_end(c)) {
        const sv w = cc_ident(c);
        if (sv_is(w, "level"))
            g.min_level = (u8)cc_range(c, 0, UINT8_MAX);
        else if (sv_is(w, "ability"))
            g.ability = (u8)cc_enum(c, K_ABILITY);
        else if (sv_is(w, "at_will")) {
            g.at_will = true;
            g.slots = false;
        } else if (sv_is(w, "no_slots"))
            g.slots = false;
        else if (sv_is(w, "cast_level"))
            g.cast_level = (u8)cc_range(c, 0, UINT8_MAX);
        else if (sv_is(w, "pool"))
            g.pool = cc_ref(c, K_RESOURCE);
        else if (sv_is(w, "self"))
            g.self_only = true;
        else if (sv_is(w, "when"))
            g.when = cc_expr_code(c, VT_BOOL, CX_EFF);
        else if (sv_is(w, "uses")) {
            g.uses = cc_num(c, CX_EFF);
            if (!cc_accept_id(c, "per"))
                cc_error(c, "expected 'per'");
            g.per = parse_per(c);
        } else
            cc_error(c, "unknown spell option '%v'", w);
    }
    slice_push(c, &e->spells, &g);
}

static void parse_save_ends(cc *c, effect_def *e)
{
    // save_ends wis [turn_end] [turn_start] [damaged] [long_rest] [dc EXPR] [needs N]
    e->save_needed = 1;
    e->save_abilities = (u8)cc_enum_mask(c, K_ABILITY);
    while (!cc_at_end(c)) {
        if (cc_accept_id(c, "turn_end"))
            e->save_when |= SAVE_TURN_END;
        else if (cc_accept_id(c, "turn_start"))
            e->save_when |= SAVE_TURN_START;
        else if (cc_accept_id(c, "damaged"))
            e->save_when |= SAVE_DAMAGED;
        else if (cc_accept_id(c, "long_rest"))
            e->save_when |= SAVE_LONG_REST;
        else if (cc_accept_id(c, "day"))
            e->save_when |= SAVE_DAY;
        else if (cc_accept_id(c, "needs"))
            e->save_needed = (u8)cc_range(c, 0, UINT8_MAX);
        else if (cc_accept_id(c, "dc"))
            e->save_dc = cc_expr_code(c, VT_INT, CX_EFF);
        else
            cc_error(c, "unexpected '%v'", c->tok.text);
    }
    if (e->save_when == 0)
        e->save_when = SAVE_TURN_END;
}

bool effect_prop(cc *c, sv key, void *data)
{
    effect_def *e = data;
    if (modifier_prop(c, key, e))
        return true;
    if (sv_is(key, "on")) {
        hook h[MAX_EVENTS_PER_HOOK];
        const u32 n = parse_hooks(c, CX_EFF, h);
        for (u32 i = 0; i < n; i++) {
            slice_push(c, &e->hooks, &h[i]);
            e->hook_mask[h[i].id / 64] |= bit64(h[i].id % 64);
        }
    } else if (sv_is(key, "while")) { // while charmed: whoever is immune to the condition is immune to it all
        const u64 one = selector(c, SEL_CONDITION);
        e->conditions |= one;
        e->lead = one != 0 ? (u8)(lowest_bit(one) + 1) : 0;
        if ((one & (one - 1)) != 0)
            cc_error(c, "only one condition can lead an effect");
    } else if (sv_is(key, "condition") || sv_is(key, "conditions")) {
        e->conditions |= selector(c, SEL_CONDITION);
    } else if (sv_is(key, "flag") || sv_is(key, "flags")) {
        const bool list = cc_accept(c, '[');
        do {
            const i32 f = word_index(cc_ident(c), FLAG_NAMES, FL_COUNT);
            if (f < 0)
                cc_error(c, "unknown flag '%v'", c->prev.text);
            else
                flag_add(&e->flags, (flag_id)f);
            (void)cc_accept(c, ',');
        } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
        if (list)
            cc_expect(c, ']');
    } else if (sv_is(key, "magical")) {
        e->magical = true;
    } else if (sv_is(key, "multi")) {
        e->multi = true;
    } else if (sv_is(key, "endures")) {
        e->endures = true;
    } else if (sv_is(key, "keep")) {
        e->keep = true;
    } else if (sv_is(key, "secret")) {
        e->secret = true;
    } else if (sv_is(key, "innate")) {
        e->innate = true;
    } else if (sv_is(key, "repeatable")) {
        e->repeatable = true;
    } else if (sv_is(key, "duration")) {
        parse_duration(c, &e->dur);
    } else if (sv_is(key, "save_ends")) {
        parse_save_ends(c, e);
    } else if (sv_is(key, "vars") || sv_is(key, "var")) {
        parse_vars(c, e->vars, e->var_init, &e->n_vars);
    } else if (sv_is(key, "active")) {
        e->active = cc_expr_code(c, VT_BOOL, CX_EFF);
        e->fickle = may_change(c->db, e->active);
    } else if (sv_is(key, "exposure")) { // exposure { if !save(self, con, 13) { apply(self, ...) } }
        e->exposure = cc_block_code(c, 0);
    } else if (sv_is(key, "requires")) {
        e->requires = cc_expr_code(c, VT_BOOL, 0);
        if (c->tok.kind == TK_STR)
            e->requires_text = cc_string(c);
    } else if (sv_is(key, "max_stacks")) {
        e->max_stacks = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "level")) {
        e->min_level = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "category")) {
        e->feat_cat = (u8)imax(feat_category(c), 0);
    } else if (sv_is(key, "light")) {
        e->shines = true;
        e->light_bright = cc_num(c, CX_EFF);
        e->light_dim = cc_at_end(c) ? (num){} : cc_num(c, CX_EFF);
    } else if (sv_is(key, "grants")) {
        cc_expect(c, '[');
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
            const def_id id = cc_ref(c, K_EFFECT);
            slice_push(c, &e->grants, &id);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else if (sv_is(key, "action") || sv_is(key, "bonus_action") || sv_is(key, "reaction") ||
               sv_is(key, "free_action") || sv_is(key, "attack")) {
        const def_id id = parse_def_or_ref(c, K_ACTION, nullptr);
        slice_push(c, &e->actions, &id);
    } else if (sv_is(key, "resource")) {
        const def_id id = parse_def_or_ref(c, K_RESOURCE, nullptr);
        slice_push(c, &e->resources, &id);
    } else if (sv_is(key, "spell_lists")) {
        cc_expect(c, '[');
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
            const def_id id = cc_ref(c, K_CLASS);
            slice_push(c, &e->lists, &id);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else if (sv_is(key, "always_prepared")) {
        cc_expect(c, '[');
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
            const spell_grant g = {.spell = cc_ref(c, K_SPELL), .ability = 0xFF, .slots = true};
            slice_push(c, &e->spells, &g);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else if (sv_is(key, "grant_spell")) {
        parse_spell_grant(c, e);
    } else if (sv_is(key, "choose")) {
        parse_choice(c, e);
    } else {
        return nested_prop(c, key);
    }
    return true;
}
