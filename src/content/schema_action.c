// Actions (including attacks and reactions), zones and spells.
#include "content/schema.h"

void action_defaults(action_def *a, enum cost_kind cost)
{
    a->cost = cost;
    a->cost_n = 1;
    a->dc.k = NUM_ABSENT;
    a->atk.k = NUM_ABSENT;
    a->to_hit.k = NUM_ABSENT;
    a->tgt.count.k = 1;
    a->spend.k = 1;
    a->cast_ability = 0xFF;
    a->tgt.max_size = 0xFF;
    a->tgt.kind = TGT_NONE;
    if (cost == COST_ATTACK) {
        a->flags |= AF_ATTACK;
        a->tgt.kind = TGT_ANY;
    }
}

// sphere R | cube S | cone L | line L W | cylinder R H | emanation R | wall L H [T] | ring R H [T],
// then optionally `self` or `at_point`
void parse_area(cc *c, area_spec *a)
{
    static const char *const shapes[] = {AREA_NAMES};
    const i32 s = word_index(cc_ident(c), shapes, countof(shapes));
    if (s <= 0) {
        cc_error(c, "unknown area shape '%v'", c->prev.text);
        return;
    }
    *a = (area_spec){.shape = (enum area_shape)s};
    a->from_self = s == AREA_CONE || s == AREA_LINE || s == AREA_EMANATION;
    if (s == AREA_MAP)
        return;
    const u32 cx = CX_USE;
    a->size = cc_num(c, cx);
    if (s == AREA_LINE || s == AREA_CYLINDER || s == AREA_WALL || s == AREA_RING)
        a->width = cc_num(c, cx);
    if ((s == AREA_WALL || s == AREA_RING) && c->tok.kind == TK_INT)
        a->thick = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    if (cc_accept_id(c, "self"))
        a->from_self = true;
    else if (cc_accept_id(c, "at_point"))
        a->from_self = false;
}

static bool target_word(cc *c, target_spec *t)
{
    static const char *const sizes[] = {"tiny", "small", "medium", "large", "huge", "gargantuan"};
    if (cc_accept_id(c, "count")) {
        t->count = cc_num(c, CX_USE);
    } else if (cc_accept_id(c, "or_point")) {
        t->or_point = true;
    } else if (cc_accept_id(c, "exact")) {
        t->exact = true;
    } else if (cc_accept_id(c, "any_number")) {
        t->unlimited = true;
    } else if (cc_accept_id(c, "optional")) {
        t->optional = true;
    } else if (cc_accept_id(c, "ally") || cc_accept_id(c, "allies")) {
        t->rel = REL_ALLY;
    } else if (cc_accept_id(c, "enemy") || cc_accept_id(c, "enemies")) {
        t->rel = REL_ENEMY;
    } else if (cc_accept_id(c, "other") || cc_accept_id(c, "others")) {
        t->not_self = true; // `other willing` and the like combine
        if (t->rel == REL_ANY)
            t->rel = REL_OTHER;
    } else if (cc_accept_id(c, "willing")) {
        t->rel = REL_WILLING;
    } else if (cc_accept_id(c, "chosen")) {
        t->rel = REL_CHOSEN;
    } else if (cc_accept_id(c, "seen")) {
        t->must_see = true;
    } else if (cc_accept_id(c, "held_inside")) {
        t->held_inside = true;
    } else if (cc_accept_id(c, "repeat")) {
        t->repeat = true;
    } else if (cc_accept_id(c, "ground")) {
        t->ground = true;
    } else if (cc_accept_id(c, "with_self")) {
        t->include_self = true;
    } else if (cc_accept_id(c, "within")) {
        t->spread = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    } else if (cc_accept_id(c, "max_size")) {
        t->max_size = (u8)imax(word_index(cc_ident(c), sizes, countof(sizes)), 0);
    } else if (cc_accept_id(c, "where")) {
        t->filter = cc_expr_code(c, VT_BOOL, CX_USE | CX_IT);
    } else {
        return false;
    }
    return true;
}

static void parse_target(cc *c, target_spec *t)
{
    static const char *const kinds[] = {"none", "self", "creature", "object", "any",
                                        "point", "area", "corpse", "item", "cells"};
    const i32 k = word_index(cc_ident(c), kinds, countof(kinds));
    if (k < 0) {
        cc_error(c, "unknown target kind '%v'", c->prev.text);
        return;
    }
    t->kind = (enum target_kind)k;
    while (!cc_at_end(c))
        if (!target_word(c, t)) {
            cc_error(c, "unexpected '%v' in target", c->tok.text);
            return;
        }
}

void parse_damage_terms(cc *c, action_def *a, u32 cx)
{
    do {
        const value_src v = cc_expr_value(c, VT_DMG, cx, nullptr);
        const dmg_term t = {.dice = v.is_const ? v.k : 0, .code = v.code};
        slice_push(c, &a->damage, &t);
    } while (cc_accept(c, ','));
}

static void parse_attack_line(cc *c, action_def *a, enum attack_form form)
{
    // melee +9 reach 10   |   ranged +5 range 80 320   |   melee_or_ranged +5 reach 5 range 20 60
    a->form = form;
    a->reach = 5;
    if (cc_is(c, '+') || cc_is(c, '-') || c->tok.kind == TK_INT) {
        a->atk.k = cc_int(c);
    } else if (cc_accept_id(c, "using")) {
        a->atk = cc_num(c, CX_USE);
    }
    while (!cc_at_end(c)) {
        if (cc_accept_id(c, "reach")) {
            a->reach = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        } else if (cc_accept_id(c, "range")) {
            a->range.k = cc_int(c);
            a->range_long = c->tok.kind == TK_INT ? cc_int(c) : a->range.k;
        } else {
            cc_error(c, "unexpected '%v' in attack", c->tok.text);
            return;
        }
    }
    a->tgt.kind = TGT_ANY;
}

static void parse_range(cc *c, action_def *a)
{
    if (cc_accept_id(c, "touch"))
        a->range.k = RANGE_TOUCH;
    else if (cc_accept_id(c, "self"))
        a->range.k = 0;
    else if (cc_accept_id(c, "unlimited") || cc_accept_id(c, "sight"))
        a->range.k = RANGE_UNLIMITED;
    else
        a->range = cc_num(c, CX_USE);
}

static u32 trigger_context(const action_def *a)
{
    static const u32 cx[] = {
#define X(n, s, k, x, y, z) k,
        EVENT_LIST(X)
#undef X
    };
    u32 shared = ~0u; // scripts may only touch what every trigger provides
    for (u32 i = 0; i < a->triggers.n; i++)
        shared &= cx[a->triggers.p[i].hook / EV_ROLES];
    return a->triggers.n > 0 ? shared : 0;
}

static u32 use_context(const cc *c, const action_def *a)
{
    u32 cx = CX_USE | trigger_context(a);
    for (def_id s = c->scope; s != 0; s = db_def(c->db, s)->parent) {
        if (db_def(c->db, s)->kind == K_EFFECT)
            cx |= CX_EFF;
        if (db_def(c->db, s)->kind == K_ZONE)
            cx |= CX_ZONE;
    }
    return cx;
}

static bool cost_prop(cc *c, action_def *a)
{
    static const struct {
        const char *word;
        enum cost_kind cost;
    } costs[] = {
        {"action", COST_ACTION}, {"bonus", COST_BONUS}, {"reaction", COST_REACTION},
        {"free", COST_FREE}, {"attack", COST_ATTACK}, {"legendary", COST_LEGENDARY},
        {"move", COST_MOVE}, {"lair", COST_LAIR}, {"object", COST_OBJECT},
    };
    if (c->tok.kind == TK_INT) { // `time 10 minutes`
        a->cost = COST_TIME;
        a->minutes = ceil_div(cc_int(c), 60);
        return true;
    }
    const sv w = cc_ident(c);
    for (u32 i = 0; i < countof(costs); i++) {
        if (sv_is(w, costs[i].word)) {
            a->cost = costs[i].cost;
            if (c->tok.kind == TK_INT)
                a->cost_n = (u8)cc_range(c, 0, UINT8_MAX);
            return true;
        }
    }
    cc_error(c, "unknown cost '%v'", w);
    return true;
}

static void parse_multi(cc *c, action_def *a)
{
    // multi tentacle*2, consume_memories|dominate_mind
    a->flags |= AF_MULTI;
    do {
        multi_group g = {.count.k = 1};
        const bool paren = cc_accept(c, '(');
        do {
            const def_id id = cc_ref(c, K_ACTION);
            slice_push(c, &g.options, &id);
        } while (cc_accept(c, '|'));
        if (paren)
            cc_expect(c, ')');
        if (cc_accept(c, '*'))
            g.count = cc_num(c, CX_USE);
        slice_push(c, &a->multi, &g);
    } while (cc_accept(c, ','));
}

static void parse_spell_uses(cc *c, action_def *a)
{
    // spells at_will [a b]   |   spells 2 [fireball level 4, fly self]
    monster_spell base = {};
    if (!cc_accept_id(c, "at_will"))
        base.uses = (u8)cc_range(c, 0, UINT8_MAX);
    cc_expect(c, '[');
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        monster_spell m = base;
        m.spell = cc_ref(c, K_SPELL);
        if (cc_accept_id(c, "level"))
            m.level = (u8)cc_range(c, 0, UINT8_MAX);
        if (cc_accept_id(c, "self"))
            m.self_only = true;
        slice_push(c, &a->spells, &m);
        (void)cc_accept(c, ',');
    }
    cc_expect(c, ']');
}

bool action_prop(cc *c, sv key, void *data)
{
    action_def *a = data;
    static const struct {
        const char *word;
        u32 flag;
    } flags[] = {
        {"magic", AF_MAGIC}, {"utilize", AF_UTILIZE}, {"universal", AF_UNIVERSAL},
        {"while_incapacitated", AF_NO_ACT_CHECK}, {"offered", AF_OFFERED}, {"verbal", AF_VERBAL}, {"hand", AF_HAND},
        {"hidden", AF_HIDDEN}, {"lair_only", AF_LAIR_ONLY}, {"turn_only", AF_TURN_ONLY},
        {"ignores_cover", AF_NO_COVER}, {"no_components", AF_BARE},
    };
    for (u32 i = 0; i < countof(flags); i++) {
        if (sv_is(key, flags[i].word)) {
            a->flags |= flags[i].flag;
            return true;
        }
    }
    const u32 cx = use_context(c, a);
    if (sv_is(key, "cost") || sv_is(key, "time"))
        return cost_prop(c, a);
    if (sv_is(key, "uses")) {
        a->uses = cc_num(c, cx & ~CX_USE);
        if (!cc_accept_id(c, "per"))
            cc_error(c, "expected 'per'");
        a->per = parse_per(c);
        if (cc_accept_id(c, "lair"))
            a->uses_lair = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "cooldown")) { // cooldown 5 days
        a->uses = cc_num(c, cx);
        a->per = PER_COOLDOWN;
    } else if (sv_is(key, "to_hit")) {
        a->to_hit = cc_num(c, CX_USE | (cx & CX_EFF));
    } else if (sv_is(key, "recharge")) {
        a->per = PER_RECHARGE;
        a->uses.k = 1;
        a->recharge = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "shares")) {
        a->shared_use = cc_ref(c, K_ACTION);
    } else if (sv_is(key, "spend")) {
        a->resource = cc_ref(c, K_RESOURCE);
        if (!cc_at_end(c))
            a->spend = cc_num(c, cx);
    } else if (sv_is(key, "charges")) {
        a->charges = cc_num(c, 0);
        if (cc_accept_id(c, "up_to"))
            a->charges_max = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "range")) {
        parse_range(c, a);
    } else if (sv_is(key, "target")) {
        parse_target(c, &a->tgt);
    } else if (sv_is(key, "area")) {
        parse_area(c, &a->tgt.area);
        if (a->tgt.kind == TGT_NONE)
            a->tgt.kind = TGT_AREA;
        while (!cc_at_end(c))
            if (!target_word(c, &a->tgt)) {
                cc_error(c, "unexpected '%v' in area", c->tok.text);
                break;
            }
    } else if (sv_is(key, "dc")) {
        a->dc = cc_num(c, CX_USE | (cx & CX_EFF));
    } else if (sv_is(key, "trigger")) {
        do {
            u32 tcx = 0;
            trigger_spec t = {.hook = (u8)parse_event(c, &tcx)};
            if (!(tcx & CX_ANSWER))
                cc_error(c, "nothing can be done in response to this event");
            tcx &= ~CX_ANSWER;
            if (cc_accept_id(c, "when"))
                t.when = cc_expr_code(c, VT_BOOL, tcx | (cx & CX_EFF));
            slice_push(c, &a->triggers, &t);
        } while (cc_accept(c, '|'));
    } else if (sv_is(key, "requires")) {
        a->requires = cc_expr_code(c, VT_BOOL, cx & (CX_EFF | CX_ZONE));
        if (c->tok.kind == TK_STR)
            a->requires_text = cc_string(c);
    } else if (sv_is(key, "use")) {
        a->use = cc_block_code(c, cx);
        a->flags |= c->calls & (AF_SAVES | AF_DAMAGES | AF_STRIKES);
        a->elements = (c->calls & AF_DAMAGES) != 0 ? c->types : 0;
    } else if (sv_is(key, "melee")) {
        parse_attack_line(c, a, ATKF_MELEE);
    } else if (sv_is(key, "ranged")) {
        parse_attack_line(c, a, ATKF_RANGED);
    } else if (sv_is(key, "melee_or_ranged")) {
        parse_attack_line(c, a, ATKF_BOTH);
    } else if (sv_is(key, "hit")) {
        parse_damage_terms(c, a, CX_USE);
    } else if (sv_is(key, "extra")) { // extra 2d6 piercing when charged(self) >= 20
        const value_src v = cc_expr_value(c, VT_DMG, CX_USE, nullptr);
        extra_damage x = {.what = {.dice = v.is_const ? v.k : 0, .code = v.code}};
        if (cc_accept_id(c, "when"))
            x.when = cc_expr_code(c, VT_BOOL, CX_USE | CX_ATK | CX_TEST);
        slice_push(c, &a->extra, &x);
    } else if (sv_is(key, "with_advantage")) { // with_advantage when has(target, grappled, self)
        if (!cc_accept_id(c, "when"))
            cc_error(c, "expected 'when'");
        a->edge = cc_expr_code(c, VT_BOOL, CX_USE | CX_ATK | CX_TEST);
    } else if (sv_is(key, "on_hit")) {
        a->on_hit = cc_block_code(c, cx | CX_ATK | CX_TEST | CX_DMG);
    } else if (sv_is(key, "on_miss")) {
        a->on_miss = cc_block_code(c, cx | CX_ATK | CX_TEST | CX_DMG);
    } else if (sv_is(key, "props")) {
        a->wprops |= parse_wprops(c);
    } else if (sv_is(key, "multi")) {
        parse_multi(c, a);
    } else if (sv_is(key, "spells")) {
        parse_spell_uses(c, a);
    } else if (sv_is(key, "casting")) { // casting int [dc 14] [attack +6] [no_components]
        a->cast_ability = (u8)cc_enum(c, K_ABILITY);
        a->flags |= AF_MAGIC;
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "dc"))
                a->dc.k = cc_int(c);
            else if (cc_accept_id(c, "no_components"))
                a->flags |= AF_BARE;
            else if (cc_accept_id(c, "attack"))
                a->cast_attack = (i8)cc_range(c, INT8_MIN, INT8_MAX);
            else {
                cc_error(c, "unexpected '%v'", c->tok.text);
                break;
            }
        }
    } else if (sv_is(key, "casts")) { // casts fireball [level EXPR]
        a->casts = cc_ref(c, K_SPELL);
        if (cc_accept_id(c, "level"))
            a->cast_level = cc_num(c, cx);
    } else {
        return nested_prop(c, key);
    }
    return true;
}

// --- zones -----------------------------------------------------------------------------------------------------------
static bool inside_prop(cc *c, sv key, void *data) { return effect_prop(c, key, data); }

// Conditions about what a creature is hold for good; whatever else they ask about may change at any time.
bool may_change(const dnd_content *db, code_ref code)
{
    for (u32 i = code.at; i < db->code.len; i++) {
        const enum opcode op = ins_op(db->code.data[i]);
        const i32 arg = ins_arg(db->code.data[i]);
        if (op == OP_CALL || op == OP_HOST || op == OP_FN ||
            (op == OP_PROP && arg != P_E_TYPE && arg != P_E_SIZE && arg != P_Z_SOURCE) ||
            (op == OP_FIELD && (arg == F_MY_TURN || arg == F_IN_COMBAT || arg == F_NOW || arg == F_ROUND ||
                                arg == F_IN_LAIR)))
            return true;
        i += op == OP_PUSH32 ? 1 : op == OP_PUSH64 ? 2 : 0;
    }
    return false;
}

// reacts fire -> burning_ground [spreads] [for 2 rounds] [releases smoke] [{ script }]
static void parse_reaction(cc *c, zone_def *z)
{
    str_id elements[8];
    u32 n = 0;
    if (cc_accept(c, '[')) {
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF && n < countof(elements)) {
            elements[n++] = cc_ident_id(c);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else {
        elements[n++] = cc_ident_id(c);
    }
    reaction r = {.stays = !cc_accept(c, OP2('-', '>'))};
    if (!r.stays && !cc_accept_id(c, "none"))
        r.becomes = cc_ref(c, K_ZONE);
    while (!cc_at_end(c)) {
        if (cc_accept_id(c, "spreads")) {
            r.spreads = true;
        } else if (cc_accept_id(c, "for")) {
            r.lasts = cc_range(c, 1, INT32_MAX);
        } else if (cc_accept_id(c, "releases")) {
            r.releases = cc_ref(c, K_ZONE);
        } else if (cc_is(c, '{')) {
            r.code = cc_block_code(c, CX_ZONE);
            break;
        } else {
            cc_error(c, "unexpected '%v'", c->tok.text);
            break;
        }
    }
    for (u32 i = 0; i < n; i++) {
        r.element = elements[i];
        slice_push(c, &z->reactions, &r);
    }
}

bool zone_prop(cc *c, sv key, void *data)
{
    zone_def *z = data;
    static const char *const covers[] = {"none", "half", "three_quarters", "total"};
    if (sv_is(key, "area")) {
        parse_area(c, &z->area);
        z->attached |= z->area.shape == AREA_EMANATION;
    } else if (sv_is(key, "affects")) {
        target_spec t = {.max_size = 0xFF};
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "when")) {
                z->filter = cc_expr_code(c, VT_BOOL, CX_ZONE | CX_WHO);
                z->fickle = may_change(c->db, z->filter);
            }
            else if (cc_accept_id(c, "any"))
                t.rel = REL_ANY;
            else if (!target_word(c, &t)) {
                cc_error(c, "unexpected '%v'", c->tok.text);
                break;
            }
        }
        z->rel = t.rel;
    } else if (sv_is(key, "on")) {
        hook h[MAX_EVENTS_PER_HOOK];
        const u32 n = parse_hooks(c, CX_ZONE, h);
        for (u32 i = 0; i < n; i++) {
            slice_push(c, &z->hooks, &h[i]);
            z->hook_mask[h[i].id / 64] |= bit64(h[i].id % 64);
        }
    } else if (sv_is(key, "inside")) {
        if (z->inside == 0)
            z->inside = implicit_def(c, K_EFFECT, CAT_EFFECT, "inside");
        const def_id saved = c->scope;
        const var_decl *vars = c->vars;
        if (z->inside != 0) {
            effect_def *e = c->db->defs.data[z->inside].data;
            c->scope = z->inside;
            c->vars = e->vars; // every creature inside has variables of its own
            parse_body(c, inside_prop, e);
            c->scope = saved;
            c->vars = vars;
        }
    } else if (sv_is(key, "obscured")) {
        z->obscured = cc_accept_id(c, "heavy") ? 2 : (cc_accept_id(c, "light"), 1);
    } else if (sv_is(key, "difficult")) { // difficult [feet of movement per foot]
        z->difficult = c->tok.kind == TK_INT ? (u8)iclamp(cc_int(c), 1, 100) : 2;
    } else if (sv_is(key, "darkness")) {
        z->magic_dark = true;
    } else if (sv_is(key, "silence")) {
        z->silence = true;
    } else if (sv_is(key, "blocks_move")) {
        z->blocks_move = true;
    } else if (sv_is(key, "blocks_sight")) {
        z->blocks_sight = true;
    } else if (sv_is(key, "blocks_line")) {
        z->blocks_line = true;
    } else if (sv_is(key, "confines")) {
        z->confines = true;
    } else if (sv_is(key, "expels")) {
        z->expels = true;
    } else if (sv_is(key, "stops_missiles")) {
        z->stops_missiles = true;
    } else if (sv_is(key, "wards_spells")) { // wards_spells LEVEL
        z->wards = cc_num(c, CX_ZONE);
    } else if (sv_is(key, "bars_teleport")) { // bars_teleport [save cha]
        z->bars_teleport = true;
        if (cc_accept_id(c, "save"))
            z->teleport_save = (u8)(cc_enum(c, K_ABILITY) + 1);
    } else if (sv_is(key, "attached")) {
        z->attached = true;
    } else if (sv_is(key, "antimagic")) {
        z->antimagic = true;
    } else if (sv_is(key, "once_per_turn")) {
        z->once_per_turn = true;
    } else if (sv_is(key, "secret")) {
        z->secret = true;
    } else if (sv_is(key, "detect")) { // detect perception 15
        z->detect_skill = (u8)cc_enum(c, K_SKILL);
        z->detect_dc = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "cover")) {
        z->cover = (u8)imax(word_index(cc_ident(c), covers, countof(covers)), 0);
    } else if (sv_is(key, "light")) {
        z->light_bright = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        z->light_dim = cc_at_end(c) ? 0 : (i16)cc_range(c, INT16_MIN, INT16_MAX);
    } else if (sv_is(key, "lit")) {
        z->lit = cc_accept_id(c, "dim") ? 2 : (cc_accept_id(c, "bright"), 3);
    } else if (sv_is(key, "vars") || sv_is(key, "var")) {
        parse_vars(c, z->vars, z->var_init, &z->n_vars);
    } else if (sv_is(key, "section")) { // section FEET OBJECT: an attack on the wall strikes one of these
        z->section_cells = (u8)(cc_range(c, 5, 20) / 5);
        z->section = cc_ref(c, K_MONSTER);
    } else if (sv_is(key, "endures")) {
        z->endures = true;
    } else if (sv_is(key, "surface")) {
        z->surface = true;
    } else if (sv_is(key, "hazard")) {
        z->hazard = true;
    } else if (sv_is(key, "element")) {
        z->element = cc_ident_id(c);
    } else if (sv_is(key, "lasts")) {
        z->lasts = cc_range(c, 1, INT32_MAX);
    } else if (sv_is(key, "leaves")) {
        z->leaves = cc_ref(c, K_ZONE);
    } else if (sv_is(key, "reacts")) {
        parse_reaction(c, z);
    } else if (sv_is(key, "action") || sv_is(key, "bonus_action") || sv_is(key, "free_action") ||
               sv_is(key, "reaction")) {
        const def_id id = parse_def_or_ref(c, K_ACTION, nullptr);
        slice_push(c, &z->actions, &id);
    } else {
        return nested_prop(c, key);
    }
    return true;
}

// --- spells ----------------------------------------------------------------------------------------------------------
bool spell_prop(cc *c, sv key, void *data)
{
    spell_def *s = data;
    if (sv_is(key, "level")) {
        s->level = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "school")) {
        s->school = (u8)cc_enum(c, K_SCHOOL);
    } else if (sv_is(key, "classes")) {
        cc_expect(c, '[');
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
            const def_id id = cc_ref(c, K_CLASS);
            slice_push(c, &s->classes, &id);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else if (sv_is(key, "ritual")) {
        s->ritual = true;
    } else if (sv_is(key, "components")) {
        while (!cc_at_end(c)) {
            if (cc_accept_id(c, "V"))
                s->components |= COMP_V;
            else if (cc_accept_id(c, "S"))
                s->components |= COMP_S;
            else if (cc_accept_id(c, "M"))
                s->components |= COMP_M;
            else if (cc_accept_id(c, "cost"))
                s->material_cp = cc_int(c);
            else if (cc_accept_id(c, "consumed"))
                s->consumed = true;
            else if (c->tok.kind == TK_STR)
                s->material = cc_string(c);
            else {
                cc_error(c, "unexpected '%v' in components", c->tok.text);
                break;
            }
        }
    } else if (sv_is(key, "duration")) {
        parse_duration(c, &s->dur);
    } else if (sv_is(key, "duration_by_slot")) {
        s->dur_up = cc_expr_code(c, VT_INT, CX_USE);
    } else if (sv_is(key, "no_concentration_from")) {
        s->no_conc_from = (u8)cc_range(c, 0, UINT8_MAX);
    } else {
        return action_prop(c, key, &s->act);
    }
    return true;
}
