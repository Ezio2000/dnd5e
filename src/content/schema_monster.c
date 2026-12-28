// Stat blocks.
#include "content/schema.h"

static void parse_speeds(cc *c, monster_def *m)
{
    static const char *const modes[] = {
#define X(n, s) s,
        MOVE_MODE_LIST(X)
#undef X
    };
    m->speed[MM_WALK] = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    while (!cc_at_end(c)) {
        if (cc_accept_id(c, "hover")) {
            m->hover = true;
            continue;
        }
        const i32 i = word_index(cc_ident(c), modes, countof(modes));
        if (i < 0) {
            cc_error(c, "unknown movement mode '%v'", c->prev.text);
            return;
        }
        m->speed[i] = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    }
}

static void parse_senses(cc *c, monster_def *m)
{
    static const char *const names[] = {"darkvision", "blindsight", "tremorsense", "truesight",
                                        "passive"};
    i16 *const fields[] = {&m->darkvision, &m->blindsight, &m->tremorsense, &m->truesight,
                           &m->passive};
    while (!cc_at_end(c)) {
        if (cc_accept_id(c, "blind_beyond")) {
            m->blind_beyond = true;
            continue;
        }
        const i32 i = word_index(cc_ident(c), names, countof(names));
        if (i < 0) {
            cc_error(c, "unknown sense '%v'", c->prev.text);
            return;
        }
        *fields[i] = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    }
}

static void parse_languages(cc *c, monster_def *m)
{
    while (!cc_at_end(c)) {
        if (cc_is(c, '['))
            m->languages |= cc_enum_mask(c, K_LANGUAGE);
        else if (cc_accept_id(c, "understands"))
            m->understands |= cc_enum_mask(c, K_LANGUAGE);
        else if (cc_accept_id(c, "telepathy"))
            m->telepathy = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        else if (cc_accept_id(c, "note"))
            m->language_note = cc_string(c);
        else if (!cc_accept_id(c, "none")) {
            cc_error(c, "unexpected '%v' in languages", c->tok.text);
            return;
        }
    }
}

static u64 condition_mask(cc *c)
{
    u64 mask = 0;
    const bool list = cc_accept(c, '[');
    do {
        const def_id id = cc_ref(c, K_EFFECT);
        if (id != 0 && db_def(c->db, id)->cat != CAT_CONDITION)
            cc_error(c, "'%s' is not a condition", db_id(c->db, id));
        mask |= bit64(db_index(c->db, id));
        (void)cc_accept(c, ',');
    } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
    if (list)
        cc_expect(c, ']');
    return mask;
}

static i8 parse_size(cc *c)
{
    static const char *const sizes[] = {"tiny", "small", "medium", "large", "huge", "gargantuan"};
    const i32 i = word_index(cc_ident(c), sizes, countof(sizes));
    if (i < 0)
        cc_error(c, "unknown size '%v'", c->prev.text);
    return (i8)imax(i, 0);
}

static bool monster_numbers(cc *c, sv key, monster_def *m)
{
    if (sv_is(key, "size")) { // size medium [or small]
        m->size = parse_size(c);
        m->size_mask = (u8)(1u << m->size);
        while (cc_accept_id(c, "or"))
            m->size_mask |= (u8)(1u << parse_size(c));
    } else if (sv_is(key, "ac")) {
        m->ac = cc_num(c, CX_USE);
    } else if (sv_is(key, "init")) {
        m->init_bonus = (i8)cc_range(c, INT8_MIN, INT8_MAX);
        if (cc_accept_id(c, "score"))
            m->init_score_bonus = (i8)(cc_int(c) - 10 - m->init_bonus);
    } else if (sv_is(key, "hp")) { // hp 150 20d10+40  |  hp 40 + 10*(slot-4)
        const num n = cc_num(c, CX_USE);
        if (c->tok.kind == TK_DICE) {
            const value_src v = cc_expr_value(c, VT_DICE, 0, nullptr);
            m->hp = v.k;
            m->hp_avg = (i16)n.k;
        } else {
            m->hp_fixed = n;
            m->hp_avg = (i16)n.k;
        }
    } else if (sv_is(key, "speed")) {
        parse_speeds(c, m);
    } else if (sv_is(key, "abilities")) {
        for (u32 i = 0; i < 6; i++)
            m->ability[i] = (u8)cc_range(c, 0, UINT8_MAX);
        for (u32 i = 6; i < MAX_ABILITIES && !cc_at_end(c); i++)
            m->ability[i] = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "saves")) {
        while (!cc_at_end(c)) {
            const u32 a = cc_enum(c, K_ABILITY);
            m->save[a % MAX_ABILITIES] = (i8)cc_range(c, INT8_MIN, INT8_MAX);
        }
    } else if (sv_is(key, "skills")) {
        while (!cc_at_end(c)) {
            skill_bonus b = {.skill = (u8)cc_enum(c, K_SKILL)};
            b.bonus = (i8)cc_range(c, INT8_MIN, INT8_MAX);
            slice_push(c, &m->skills, &b);
        }
    } else if (sv_is(key, "cr")) { // cr 1/4 xp 50 [lair 0] pb 2   |   cr none
        if (cc_accept_id(c, "none")) { // not a creature of its own right: nobody can turn into it
            m->has_cr = false;
            m->cr8 = 0;
            m->xp = m->xp_lair = 0;
            return true;
        }
        const i32 n = cc_range(c, 0, 100);
        m->cr8 = cc_accept(c, '/') ? n * 8 / cc_range(c, 1, 8) : n * 8;
        m->has_cr = true;
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "xp"))
                m->xp = cc_int(c);
            else if (cc_accept_id(c, "lair"))
                m->xp_lair = cc_int(c);
            else if (cc_accept_id(c, "pb"))
                m->pb = (i8)cc_range(c, INT8_MIN, INT8_MAX);
            else {
                cc_error(c, "unexpected '%v'", c->tok.text);
                break;
            }
        }
    } else if (sv_is(key, "legendary")) {
        m->legendary = m->legendary_lair = (u8)cc_range(c, 0, UINT8_MAX);
        if (cc_accept_id(c, "lair"))
            m->legendary_lair = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "threshold")) {
        m->threshold = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    } else {
        return false;
    }
    return true;
}

// The part of an id that a stat block and the one it extends may have in common: "slam" of
// "animated_object_large.slam".
static sv own_name(const dnd_content *db, def_id id)
{
    sv v = sv_from(db_id(db, id));
    for (u32 i = 0; i < v.n; i++)
        if (v.p[i] == '.') {
            v = (sv){v.p + i + 1, v.n - i - 1};
            i = (u32)-1;
        }
    return v;
}

// Takes the place of what is inherited under the same name.
static void add_action(cc *c, monster_def *m, def_id id)
{
    slice_push(c, &m->actions, &id); // the list is this stat block's own from here on
    for (u32 i = 0; i + 1 < m->actions.n; i++)
        if (sv_eq(own_name(c->db, m->actions.p[i]), own_name(c->db, id))) {
            m->actions.p[i] = id;
            m->actions.n--;
            return;
        }
}

static void add_trait(cc *c, monster_def *m, const trait_ref *t)
{
    slice_push(c, &m->traits, t);
    for (u32 i = 0; i + 1 < m->traits.n; i++)
        if (sv_eq(own_name(c->db, m->traits.p[i].def), own_name(c->db, t->def))) {
            m->traits.p[i] = *t;
            m->traits.n--;
            return;
        }
}

bool monster_prop(cc *c, sv key, void *data)
{
    if (sv_is(key, "weight")) {
        ((monster_def *)data)->weight = cc_range(c, 1, 1'000'000);
        return true;
    }
    monster_def *m = data;
    if (monster_numbers(c, key, m))
        return true;
    if (sv_is(key, "type")) { // type fiend [demon] or `type humanoid [goblinoid]`
        m->ctype = (u8)cc_enum(c, K_CTYPE);
        if (cc_accept(c, '[')) {
            while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
                const def_id tag = cc_ref(c, K_TAG);
                slice_push(c, &m->tags, &tag);
                (void)cc_accept(c, ',');
            }
            cc_expect(c, ']');
        }
    } else if (sv_is(key, "alignment")) {
        m->alignment = c->tok.kind == TK_STR ? cc_string(c) : cc_ident_id(c);
    } else if (sv_is(key, "resist")) {
        m->resist |= cc_enum_mask(c, K_DAMAGE);
    } else if (sv_is(key, "immune")) {
        m->immune |= cc_enum_mask(c, K_DAMAGE);
    } else if (sv_is(key, "vulnerable")) {
        m->vulnerable |= cc_enum_mask(c, K_DAMAGE);
    } else if (sv_is(key, "immune_condition")) {
        m->cond_immune |= condition_mask(c);
    } else if (sv_is(key, "senses")) {
        parse_senses(c, m);
    } else if (sv_is(key, "languages")) {
        parse_languages(c, m);
    } else if (sv_is(key, "gear")) {
        parse_item_refs(c, &m->gear);
    } else if (sv_is(key, "trait") || sv_is(key, "feature")) {
        trait_ref t = {};
        t.def = parse_def_or_ref(c, K_EFFECT, t.args);
        add_trait(c, m, &t);
    } else if (sv_is(key, "action") || sv_is(key, "bonus_action") || sv_is(key, "reaction") ||
               sv_is(key, "attack") || sv_is(key, "legendary_action") || sv_is(key, "lair_action") ||
               sv_is(key, "free_action")) {
        const def_id id = parse_def_or_ref(c, K_ACTION, nullptr);
        add_action(c, m, id);
    } else if (sv_is(key, "multi")) {
        const def_id id = implicit_def(c, K_ACTION, COST_ACTION, "multiattack");
        if (id == 0)
            return true;
        action_def *a = c->db->defs.data[id].data;
        action_defaults(a, COST_ACTION);
        c->db->defs.data[id].name = cc_intern(c, SV("Multiattack"));
        add_action(c, m, id);
        return action_prop(c, key, a);
    } else {
        return nested_prop(c, key);
    }
    return true;
}
