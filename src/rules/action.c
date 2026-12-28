// Performing actions and spells: what is available, choosing targets, paying costs, resolving.
#include "engine/session.h"

// --- enumeration -----------------------------------------------------------------------------------------------------
static bool add_src(action_src *out, u32 *n, u32 cap, action_src v)
{
    for (u32 i = 0; i < *n; i++)
        if (out[i].action == v.action && out[i].item == v.item)
            return true;
    if (*n < cap)
        out[(*n)++] = v;
    return *n < cap;
}

u32 list_actions(session *s, ent *e, action_src *out, u32 cap)
{
    u32 n = 0;
    const dnd_content *db = s->db;
    if (e->kind == ENT_OBJECT)
        return 0;
    const monster_def *m = stat_block(s, e);
    if (m != nullptr)
        for (u32 i = 0; i < m->actions.n; i++)
            add_src(out, &n, cap, (action_src){.action = m->actions.p[i]});
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->actions.n; i++)
            add_src(out, &n, cap, (action_src){.action = d->actions.p[i], .via = f->h.id, .item = f->item});
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *q = db_zone(db, z->def);
        const bool near = q->actions.n > 0 && !z->secret && z->pos.map == e->pos.map &&
                          (distance_point(s, e, z->pos) <= 5 || zone_covers(s, z, e));
        for (u32 i = 0; i < q->actions.n; i++)
            if (z->source == e->h.id || (near && (db_action(db, q->actions.p[i])->flags & AF_OFFERED)))
                add_src(out, &n, cap, (action_src){.action = q->actions.p[i], .zone = z->h.id});
    }
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        const bool works = item_works(s, i);
        for (def_id def = i->def; works && def != 0; def = def == i->base ? 0 : i->base) // +1 or not, it's a sword
            for (u32 k = 0; k < db_item(db, def)->actions.n; k++)
                add_src(out, &n, cap, (action_src){.action = db_item(db, def)->actions.p[k], .item = id});
        id = i->next;
    }
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->kind == ENT_OBJECT && !o->dead && o->monster != 0 && distance_ft(s, e, o) <= 5) {
            const monster_def *q = db_monster(db, o->monster);
            for (u32 i = 0; i < q->actions.n; i++)
                add_src(out, &n, cap, (action_src){.action = q->actions.p[i], .object = o->h.id});
        }
    for (u32 i = 0; i < db->universal.len; i++)
        add_src(out, &n, cap, (action_src){.action = db->universal.data[i]});
    return n;
}

action_src find_action(session *s, ent *e, def_id action)
{
    action_src all[128];
    const u32 n = list_actions(s, e, all, countof(all));
    for (u32 i = 0; i < n; i++)
        if (all[i].action == action)
            return all[i];
    return (action_src){};
}

// --- availability ----------------------------------------------------------------------------------------------------
def_id usage_key(const session *s, def_id action)
{
    const def_id shared = db_action(s->db, action)->shared_use;
    return shared != 0 ? shared : action;
}

i32 action_uses_max(session *s, ent *e, def_id action, eff_id via)
{
    const action_def *a = db_action(s->db, usage_key(s, action));
    const bool lair = map_info(&s->w, e->pos.map)->lair;
    return lair && a->uses_lair > 0 ? a->uses_lair : num_now(s, e->h.id, via, a->uses);
}

static i32 multi_group_of(const action_def *multi, def_id action, const u8 *left)
{
    for (u32 g = 0; g < multi->multi.n; g++) {
        if (left != nullptr && left[g] == 0)
            continue;
        for (u32 i = 0; i < multi->multi.p[g].options.n; i++)
            if (multi->multi.p[g].options.p[i] == action)
                return (i32)g;
    }
    return -1;
}

static def_id multiattack_of(session *s, ent *e)
{
    const monster_def *m = stat_block(s, e);
    for (u32 i = 0; m != nullptr && i < m->actions.n; i++)
        if (db_action(s->db, m->actions.p[i])->flags & AF_MULTI)
            return m->actions.p[i];
    return 0;
}

// Stat block attacks: paid by an open Multiattack, else by the Attack action.
static status stat_block_attack_cost(session *s, ent *e, def_id action, const action_def *a, bool take)
{
    if (!s->w.hdr->combat.active || !e->in_combat)
        return DND_OK;
    turn_state *t = &e->turn;
    if (t->multi != 0) {
        const i32 g = multi_group_of(db_action(s->db, t->multi), action, t->multi_left);
        if (g >= 0) {
            if (take)
                t->multi_left[g]--;
            return DND_OK;
        }
    }
    const def_id multi = multiattack_of(s, e);
    const i32 g = multi != 0 ? multi_group_of(db_action(s->db, multi), action, nullptr) : -1;
    if (g < 0 && a->cost != COST_ATTACK)
        return take ? pay_cost(s, e, a->cost, a->cost_n, (a->flags & AF_MAGIC) != 0, a->flags, action)
                    : check_cost(s, e, a->cost, a->cost_n, (a->flags & AF_MAGIC) != 0, a->flags, action);
    if (!take)
        return check_cost(s, e, COST_ACTION, 1, false, AF_ATTACK, action);
    TRY(pay_cost(s, e, COST_ACTION, 1, false, AF_ATTACK, action));
    if (g >= 0 && !has_flag(s, e, FL_ONE_ATTACK) && !t->haste_attack) {
        const action_def *k = db_action(s->db, multi);
        t->multi = multi;
        for (u32 i = 0; i < countof(t->multi_left); i++)
            t->multi_left[i] = i < k->multi.n ? (u8)imax(num_now(s, e->h.id, 0, k->multi.p[i].count), 0) : 0;
        t->multi_left[g] -= t->multi_left[g] > 0;
    }
    t->haste_attack = false;
    return DND_OK;
}

status monster_cast_cost(session *s, ent *e, def_id spellcasting)
{
    return stat_block_attack_cost(s, e, spellcasting, db_action(s->db, spellcasting), true);
}

static status action_cost(session *s, ent *e, def_id action, const action_def *a, item_id item_, bool take)
{
    const bool magic = (a->flags & AF_MAGIC) != 0;
    // Fast Hands: the Utilize action, or a magic item's Magic action, for a Bonus Action.
    if (a->cost == COST_ACTION && ((a->flags & AF_UTILIZE) || (magic && item_ != 0)) && e->in_combat &&
        !e->turn.bonus_used && has_tagged_effect(s, e, "fast_hands") &&
        check_cost(s, e, COST_BONUS, 1, false, 0, action) == DND_OK)
        return take ? pay_cost(s, e, COST_BONUS, 1, false, 0, action) : DND_OK;
    if (stat_block(s, e) != nullptr &&
        (a->cost == COST_ATTACK || (a->cost == COST_ACTION && !(a->flags & AF_UNIVERSAL))))
        return stat_block_attack_cost(s, e, action, a, take);
    if (a->cost == COST_ATTACK) { // replaces one attack of the Attack action
        if (take)
            return spend_attack(s, e);
        if (e->turn.attack_open && e->turn.attacks_left > 0)
            return DND_OK;
        return check_cost(s, e, COST_ACTION, 1, false, AF_ATTACK, action);
    }
    return take ? pay_cost(s, e, a->cost, a->cost_n, magic, a->flags, action)
                : check_cost(s, e, a->cost, a->cost_n, magic, a->flags, action);
}

status action_ready(session *s, ent *e, const action_src *src)
{
    const def_id action = src->action;
    const eff_id via = src->via;
    const item_id item_ = src->item;
    const action_def *a = db_action(s->db, action);
    const ent_id who = e->h.id, holder = src->object != 0 ? src->object : who; // who counts the uses
    if (e->dead)
        return refuse(s, DND_E_DEAD, "dead", action, who, 0);
    if (has_flag(s, e, FL_CANT_ACT) && !(a->flags & AF_NO_ACT_CHECK))
        return refuse(s, DND_E_INCAPACITATED, "incapacitated", action, who, 0);
    if ((a->flags & AF_VERBAL) && has_flag(s, e, FL_CANT_SPEAK))
        return refuse(s, DND_E_REQUIREMENT, "cannot_speak", action, who, 0);
    if ((a->flags & AF_MAGIC) && (e->null_magic > 0 || has_flag(s, e, FL_NO_MAGIC_ACTION)))
        return refuse(s, DND_E_REQUIREMENT, "no_magic_actions", action, who, 0);
    if ((a->flags & AF_TURN_ONLY) && s->w.hdr->combat.active && !is_turn_of(s, who))
        return refuse(s, DND_E_NOT_TURN, "not_your_turn", action, who, 0);
    if ((a->flags & AF_LAIR_ONLY) && !map_info(&s->w, e->pos.map)->lair)
        return refuse(s, DND_E_REQUIREMENT, "only_in_lair", action, who, 0);
    if (a->form != ATKF_NONE && lacks_weapon(s, e, action))
        return refuse(s, DND_E_REQUIREMENT, "weapon_is_gone", action, who, 0);
    if (a->casts != 0)
        TRY(may_cast(s, who, a->casts, item_ != 0 || (a->flags & AF_BARE) != 0));
    if (a->requires.at != 0) {
        const effect *f = eff_get(&s->w, via);
        rctx c = f != nullptr ? ctx_for_effect(s, f) : ctx_for_entity(s, who);
        c.item = item_;
        c.object = src->object;
        c.zone = src->zone;
        if (!vm_test(&c, a->requires))
            return refuse(s, DND_E_REQUIREMENT,
                          a->requires_text != 0 ? db_str(s->db, a->requires_text) : "requirement_not_met",
                          action, who, 0);
    }
    const item_id counter = usage_item(s, action, item_);
    const def_id key = usage_key(s, action);
    const enum usage_per per = db_action(s->db, key)->per;
    if (per == PER_COOLDOWN) {
        const i64 wait = ready_at(s, holder, counter, key) - s->w.hdr->time;
        if (wait > 0)
            return refuse(s, DND_E_NO_USES, "not_ready_yet", action, who, sat_i32(wait));
    } else if (per == PER_TURN) {
        // Counted against the current turn: the stored value is the turn it was last used in.
        if (uses_spent(s, holder, counter, key) == (i32)(s->w.hdr->turn_no & 0x7FFF))
            return refuse(s, DND_E_NO_USES, "once_per_turn", action, who, 0);
    } else if (per != PER_NONE && uses_spent(s, holder, counter, key) >= action_uses_max(s, e, action, via)) {
        return refuse(s, DND_E_NO_USES, "no_uses_left", action, who, 0);
    }
    if (a->resource != 0 && resource_left(s, e, a->resource) < num_now(s, who, via, a->spend))
        return refuse(s, DND_E_NO_USES, "not_enough_resource", a->resource, who, 0);
    const item *i = item_get(&s->w, item_);
    if (i != nullptr && (a->charges.k > 0 || a->charges.code.at != 0) &&
        i->charges < num_now(s, who, via, a->charges))
        return refuse(s, DND_E_NO_USES, "not_enough_charges", i->def, who, i->charges);
    return action_cost(s, e, action, a, item_, false);
}

bool action_available(session *s, ent *e, const action_src *src) { return action_ready(s, e, src) == DND_OK; }

// --- numbers ---------------------------------------------------------------------------------------------------------
static rctx use_context(session *s, use_ctx *u)
{
    rctx c = u->trigger != nullptr ? *u->trigger : (rctx){.s = s};
    const effect *f = eff_get(&s->w, u->via);
    c.s = s;
    c.self = u->actor;
    c.source = f != nullptr && f->source != 0 ? f->source : u->actor;
    c.eff = u->via;
    c.zone = u->via_zone;
    c.item = u->item;
    c.object = u->object;
    c.use = u;
    return c;
}

static status compute_numbers(session *s, use_ctx *u)
{
    ent *e = E(s, u->actor);
    if (u->ability == NO_INDEX) {
        const effect *f = eff_get(&s->w, u->via);
        const u32 a = spell_ability_of(s, e, u->cls != 0 ? u->cls : f != nullptr ? f->origin : 0);
        u->ability = (u8)a;
    }
    if (u->mod == 0 && u->ability != NO_INDEX)
        u->mod = ability_mod(s, e, u->ability);
    if (u->dc == 0)
        u->dc = e->dc_fixed != 0          ? e->dc_fixed
                : u->ability != NO_INDEX ? spell_dc_of(s, e, u->ability)
                                         : 8 + prof_bonus(s, e);
    if (u->atk == 0)
        u->atk = e->atk_fixed != 0        ? e->atk_fixed
                 : u->ability != NO_INDEX ? spell_attack_of(s, e, u->ability)
                                          : prof_bonus(s, e);
    rctx c = use_context(s, u);
    if (num_present(u->act->dc))
        TRY(num_eval(&c, u->act->dc, &u->dc));
    if (num_present(u->act->to_hit))
        TRY(num_eval(&c, u->act->to_hit, &u->atk));
    TRY(num_eval(&c, u->act->range, &u->range));
    if (u->act->form != ATKF_NONE) // how far the attack can possibly go; disadvantage is judged later
        u->range = imax(u->act->form & ATKF_MELEE ? stat_value(s, e, ST_REACH, 0, u->act->reach, nullptr, nullptr) : 0,
                        u->act->form & ATKF_RANGED ? imax(u->range, u->act->range_long) : 0);
    if (u->range == RANGE_TOUCH)
        u->range = stat_value(s, e, ST_REACH, 0, 5, nullptr, nullptr);
    TRY(num_eval(&c, u->act->tgt.area.size, &u->area_size));
    TRY(num_eval(&c, u->act->tgt.area.width, &u->area_width));
    if (u->how != nullptr && u->how->area != 0)
        u->area_size = u->how->area;
    if (u->sp != nullptr) {
        u->seconds = u->sp->dur.kind == DUR_TIME ? u->sp->dur.seconds
                     : u->sp->dur.kind == DUR_INSTANT ? 0
                                                      : -1;
        u->concentration = u->sp->dur.concentration &&
                           (u->sp->no_conc_from == 0 || u->slot < u->sp->no_conc_from);
        if (u->sp->dur_up.at != 0) {
            i64 v = 0;
            TRY(vm_run(&c, u->sp->dur_up, &v));
            u->seconds = v;
        }
    }
    return DND_OK;
}

// --- targeting -------------------------------------------------------------------------------------------------------
static bool relation_ok(session *s, const use_ctx *u, ent *a, ent *t, enum relation rel)
{
    if (u->act->tgt.not_self && a->h.id == t->h.id)
        return false;
    switch (rel) {
    case REL_ALLY: return is_ally(s, a, t);
    case REL_ENEMY: return is_enemy(s, a, t);
    case REL_OTHER: return a->h.id != t->h.id;
    case REL_WILLING: return is_ally(s, a, t) || has_flag(s, t, FL_CANT_ACT);
    default: return true;
    }
}

static bool passes_filter(session *s, use_ctx *u, ent *t)
{
    const target_spec *g = &u->act->tgt;
    if (g->max_size != 0xFF && size_of(s, t) > g->max_size)
        return false;
    const code_ref own = u->how != nullptr ? u->how->filter : (code_ref){};
    if (g->filter.at == 0 && own.at == 0)
        return true;
    rctx c = use_context(s, u);
    c.it = t->h.id;
    return (g->filter.at == 0 || vm_test(&c, g->filter)) && (own.at == 0 || vm_test(&c, own));
}

static bool magic_use(const use_ctx *u)
{
    return u->spell != 0 || u->from_item || (u->act->flags & AF_MAGIC);
}

ent *begins_at(session *s, const use_ctx *u, ent *actor)
{
    ent *o = u == nullptr ? nullptr : u->courier != 0 ? E(s, u->courier) : u->from != 0 ? E(s, u->from) : nullptr;
    return o != nullptr ? o : actor;
}

// A familiar within 100 feet that can touch the target in the caster's place.
static ent_id courier_for(session *s, const use_ctx *u, ent *a, ent *t)
{
    if (u->spell == 0 || u->act->range.k != RANGE_TOUCH)
        return 0;
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->summoner == a->h.id && !o->dead && !o->turn.reaction_used && distance_ft(s, a, o) <= 100 &&
            distance_ft(s, o, t) <= 5 && !has_flag(s, o, FL_CANT_ACT) && !has_flag(s, o, FL_NO_REACTION) &&
            has_tagged_effect(s, o, "delivers_touch"))
            return o->h.id;
    return 0;
}

// What is on the Ethereal Plane and what isn't can't affect each other, except by what says so.
static bool in_touch(session *s, const use_ctx *u, ent *a, ent *t)
{
    return !on_other_plane(s, a, t) ||
           db_has_tag(s->db, u->spell != 0 ? u->spell : u->action,
                      str_find(&s->db->strings, SV("reaches_other_planes")));
}

// DND_OK, or why `t` can't be a target.
static status judge_target(session *s, use_ctx *u, ent *a, ent *t)
{
    const target_spec *g = &u->act->tgt;
    if (g->kind == TGT_CORPSE ? !t->dead : t->dead)
        return DND_E_TARGET;
    if (u->act->form != ATKF_NONE && t->h.id == a->h.id)
        return DND_E_TARGET; // nobody attacks itself
    if ((g->kind == TGT_CREATURE && t->kind != ENT_CREATURE) || (g->kind == TGT_OBJECT && t->kind != ENT_OBJECT))
        return DND_E_TARGET;
    if (!relation_ok(s, u, a, t, g->rel) || !passes_filter(s, u, t))
        return DND_E_TARGET;
    if (t->h.id == a->h.id)
        return DND_OK;
    if (!in_touch(s, u, a, t))
        return DND_E_TARGET;
    if (g->held_inside && t->carrier != 0) // reaching in: what counts is the creature around it
        t = E(s, t->carrier);
    ent *o = begins_at(s, u, a);
    if (shielded_from(s, o->h.id, magic_use(u), -1, t))
        return DND_E_BLOCKED;
    if (u->range != RANGE_UNLIMITED && distance_ft(s, o, t) > u->range)
        return courier_for(s, u, a, t) != 0 ? DND_OK : DND_E_RANGE;
    if (g->must_see && !can_see(s, o, t))
        return DND_E_NO_SIGHT;
    if (u->range != RANGE_UNLIMITED && cover_between(s, o->pos, o->h.id, t) >= 3)
        return DND_E_BLOCKED; // no clear path to the target
    return DND_OK;
}

bool aims_at_creatures(const action_def *a)
{
    return a->tgt.kind == TGT_CREATURE || a->tgt.kind == TGT_OBJECT || a->tgt.kind == TGT_ANY ||
           a->tgt.kind == TGT_CORPSE;
}

// Whom the action or spell could be aimed at right now. For menus: nothing is asked and nothing changes.
const action_def *aimed_as(const session *s, const action_def *a)
{
    return a->casts != 0 && a->tgt.kind == TGT_NONE ? &db_spell(s->db, a->casts)->act : a;
}

u32 possible_targets(session *s, ent *e, const action_src *src, def_id spell, ent_id *out, u32 cap)
{
    const spell_def *sp = spell != 0 ? db_spell(s->db, spell) : nullptr;
    const action_def *a = sp != nullptr ? &sp->act : aimed_as(s, db_action(s->db, src->action));
    use_ctx u = {.actor = e->h.id, .act = a, .spell = spell, .sp = sp, .ability = a->cast_ability};
    if (sp != nullptr) {
        const spell_access k = find_spell(s, e, spell);
        u.slot = sp->level;
        u.cls = k.cls;
        u.ability = k.ability;
        if (src != nullptr && (u.how = item_casts(s, src->item, spell)) != nullptr) {
            u.item = src->item;
            u.from_item = true;
            u.dc = u.how->dc;
            u.slot = (u8)imax(u.how->level, sp->level);
        }
    } else {
        u.action = src->action;
        u.via = src->via;
        u.via_zone = src->zone;
        u.item = src->item;
        u.object = src->object;
        u.from_item = src->item != 0 && src->via == 0;
        inherit_numbers(s, e, &u);
    }
    if (!aims_at_creatures(a) || compute_numbers(s, &u) != DND_OK)
        return 0;
    u32 n = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, t)
        if (judge_target(s, &u, e, t) == DND_OK && n++ < cap)
            out[n - 1] = t->h.id;
    return n;
}

static status refuse_target(session *s, status why, def_id cause, ent_id who, i32 range)
{
    const char *key = why == DND_E_RANGE      ? "out_of_range"
                      : why == DND_E_NO_SIGHT ? "cannot_see_target"
                      : why == DND_E_BLOCKED  ? "total_cover"
                                              : "invalid_target";
    return refuse(s, why, key, cause, who, why == DND_E_RANGE ? range : 0);
}

static status pick_place(session *s, use_ctx *u, const dnd_command *cmd, bool direction);

// Darts and rays without a target of their own go where the others go.
static void share_out(use_ctx *u, i32 count)
{
    const u32 named = u->n;
    while (u->act->tgt.repeat && !u->act->tgt.unlimited && named > 0 && (i32)u->n < count) {
        u->targets[u->n] = u->targets[u->n % named];
        u->n++;
    }
}

static status pick_entities(session *s, use_ctx *u, const dnd_command *cmd)
{
    const target_spec *g = &u->act->tgt;
    ent *a = E(s, u->actor);
    rctx c = use_context(s, u);
    i32 count = 1;
    TRY(num_eval(&c, g->count, &count));
    count += u->extra_targets;
    if (g->unlimited)
        count = MAX_TARGETS;
    count = iclamp(count, 1, MAX_TARGETS);
    const def_id cause = u->spell != 0 ? u->spell : u->action;
    dnd_command wall;
    if (cmd != nullptr && cmd->has_point && cmd->target_count == 0 && cmd->target == 0 &&
        (g->kind == TGT_ANY || g->kind == TGT_OBJECT)) {
        ent_id section = 0;
        TRY(wall_section(s, to_point(s, cmd->point, u->actor), &section));
        a = E(s, u->actor);
        if (section != 0) {
            wall = *cmd;
            wall.target = section;
            cmd = &wall;
        }
    }
    if (cmd != nullptr && (cmd->target_count > 0 || cmd->target != 0)) {
        const u32 n = cmd->target_count > 0 ? cmd->target_count : 1;
        if (n > (u32)count)
            return refuse(s, DND_E_TARGET, "too_many_targets", cause, u->actor, count);
        const ent *first = E(s, cmd->target_count > 0 ? cmd->targets[0] : cmd->target);
        const i32 spread = g->spread > 0 ? g->spread : u->spread;
        for (u32 i = 0; i < n; i++) {
            const ent_id id = cmd->target_count > 0 ? cmd->targets[i] : cmd->target;
            if (spread > 0 && i > 0 && E(s, id) != nullptr && distance_ft(s, E(s, id), (ent *)first) > spread)
                return refuse(s, DND_E_RANGE, "targets_too_far_apart", cause, id, spread);
            ent *t = E(s, id);
            const status why = t != nullptr ? judge_target(s, u, a, t) : DND_E_TARGET;
            if (why != DND_OK)
                return refuse_target(s, why, cause, id, u->range);
            for (u32 k = 0; k < i && !g->repeat; k++)
                if (u->targets[k] == id)
                    return refuse(s, DND_E_TARGET, "duplicate_target", cause, id, 0);
            u->targets[u->n++] = id;
        }
        share_out(u, count);
        return DND_OK;
    }
    if (g->or_point && cmd != nullptr && cmd->has_point)
        return pick_place(s, u, cmd, false);
    ent_id list[256];
    u32 n = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, t)
        if (n < countof(list) && judge_target(s, u, a, t) == DND_OK)
            list[n++] = t->h.id;
    const bool nobody_will_do = g->or_point || g->optional;
    if (n == 0 && !nobody_will_do)
        return refuse(s, DND_E_TARGET, "no_valid_target", cause, u->actor, 0);
    const i32 max = g->repeat ? count : imin(count, (i32)n);
    if (n > 0)
        TRY(ask_entities(s, u->actor, "targets", cause, list, n, g->repeat ? max : nobody_will_do ? 0 : 1, max,
                         g->repeat, u->targets, &u->n));
    return u->n == 0 && g->or_point ? pick_place(s, u, cmd, false) : DND_OK;
}

// Which way a wall runs from its point: a spell that may take other shapes asks only once it turns out to be one.
status ask_wall_direction(session *s, use_ctx *u, def_id cause, i32 size, i32 width)
{
    if (u->has_dir || u->point.map == 0)
        return DND_OK;
    const dnd_decision q = {.kind = DND_DECIDE_DIRECTION, .entity = u->actor, .prompt = "wall_direction",
                            .def = cause, .origin = {u->point.x, u->point.y, u->point.z, u->point.map, 0},
                            .area_shape = AREA_WALL, .area_size = size, .area_width = width};
    i64 v[2] = {};
    u32 n = 0;
    TRY(ask(s, &q, v, 2, &n));
    u->dir_x = iclamp((i32)v[0], -1'000, 1'000);
    u->dir_y = iclamp((i32)v[1], -1'000, 1'000);
    u->has_dir = true;
    return DND_OK;
}

static status pick_place(session *s, use_ctx *u, const dnd_command *cmd, bool direction)
{
    const target_spec *g = &u->act->tgt;
    ent *a = begins_at(s, u, E(s, u->actor)); // where it all starts from
    const def_id cause = u->spell != 0 ? u->spell : u->action;
    if (cmd != nullptr && cmd->has_point) {
        u->point = (point){.x = cmd->point.x, .y = cmd->point.y, .z = cmd->point.z,
                           .map = cmd->point.map != 0 ? cmd->point.map : a->pos.map};
        u->point.corner = corner_named(grid_of(&s->w, u->point.map), cmd->point.corner);
        u->has_point = true;
    }
    if (cmd != nullptr && (cmd->dir_x != 0 || cmd->dir_y != 0)) {
        u->dir_x = iclamp(cmd->dir_x, INT16_MIN, INT16_MAX); // zones don't keep more
        u->dir_y = iclamp(cmd->dir_y, INT16_MIN, INT16_MAX);
        u->has_dir = true;
    }
    const bool wall = g->area.shape == AREA_WALL; // its direction starts at the chosen point
    if (direction && !wall) {
        if (!u->has_dir && u->has_point) {
            direction_to(grid_of(&s->w, a->pos.map), a->pos, space_of(s, a), u->point, &u->dir_x, &u->dir_y);
            u->has_dir = u->dir_x != 0 || u->dir_y != 0;
        }
        if (!u->has_dir && a->pos.map != 0) {
            const dnd_decision q = {.kind = DND_DECIDE_DIRECTION, .entity = u->actor, .prompt = "direction",
                                    .def = cause, .origin = {a->pos.x, a->pos.y, a->pos.z, a->pos.map, 0},
                                    .area_shape = (u32)g->area.shape, .area_size = u->area_size,
                                    .area_width = u->area_width};
            i64 v[2] = {};
            u32 n = 0;
            TRY(ask(s, &q, v, 2, &n));
            u->dir_x = (i32)v[0];
            u->dir_y = (i32)v[1];
            u->has_dir = true;
        }
        u->dir_x = iclamp(u->dir_x, -1'000, 1'000);
        u->dir_y = iclamp(u->dir_y, -1'000, 1'000);
        if (g->area.from_self) {
            u->point = a->pos;
            u->has_point = true;
        }
        if (g->area.from_self)
            return DND_OK;
    }
    if (!u->has_point && a->pos.map != 0) {
        const dnd_decision q = {.kind = DND_DECIDE_POINT, .entity = u->actor, .prompt = "point", .subject = u->from,
                                .def = cause, .origin = {a->pos.x, a->pos.y, a->pos.z, a->pos.map, 0},
                                .range = u->range, .in_sight = g->must_see, .area_shape = (u32)g->area.shape,
                                .area_size = u->area_size, .area_width = u->area_width};
        i64 v[4] = {};
        u32 n = 0;
        TRY(ask(s, &q, v, 4, &n));
        u->point = answer_point(s, &q, v, n);
        u->has_point = true;
    }
    if (a->pos.map == 0)
        u->point = (point){};
    else if (map_cell(&s->w, u->point.map, u->point.x, u->point.y) == nullptr)
        return refuse(s, DND_E_ARG, "not_on_the_map", cause, u->actor, 0);
    if (u->range != RANGE_UNLIMITED && distance_point(s, a, u->point) > u->range)
        return refuse(s, DND_E_RANGE, "out_of_range", cause, u->actor, u->range);
    if (g->must_see && !can_see_point(s, a, u->point))
        return refuse(s, DND_E_NO_SIGHT, "cannot_see_point", cause, u->actor, 0);
    // Placed beyond an obstruction, the origin comes into being on the near side. A door or a wall itself may be meant.
    const bool surface = g->kind == TGT_POINT && faces(s, a->pos, u->point, false);
    if (u->range != RANGE_UNLIMITED && !g->exact && !surface && !line_clear(s, a->pos, u->point, false)) {
        const enum grid_kind grid = grid_of(&s->w, a->pos.map);
        const i32 steps = cells_apart(grid, a->pos, u->point);
        point last = a->pos;
        for (i32 i = 1; i <= steps; i++) {
            point p = on_the_way(grid, a->pos, u->point, i, steps);
            p.z = u->point.z;
            p.corner = u->point.corner;
            const terrain_def *t = terrain_at(s, p);
            if (t == nullptr || t->blocks_move || !line_clear(s, a->pos, p, false))
                break;
            last = p;
        }
        if (grid == GRID_FREE)
            last.z = (i16)imax(last.z, height_at(s, last));
        u->point = last;
    }
    return direction && wall ? ask_wall_direction(s, u, cause, u->area_size, u->area_width) : DND_OK;
}

static status pick_area(session *s, use_ctx *u, const dnd_command *cmd)
{
    const target_spec *g = &u->act->tgt;
    const enum area_shape shape = g->area.shape;
    ent *a = E(s, u->actor);
    const bool directional = shape == AREA_CONE || shape == AREA_LINE || shape == AREA_WALL ||
                             (shape == AREA_CUBE && g->area.from_self);
    if (shape == AREA_EMANATION || (g->area.from_self && !directional)) {
        u->point = begins_at(s, u, a)->pos;
        u->has_point = true;
    } else {
        TRY(pick_place(s, u, cmd, directional));
    }
    a = E(s, u->actor);
    if (a->pos.map == 0 && shape != AREA_EMANATION) { // no grid: the table decides who is caught
        ent_id list[128];
        u32 n = 0;
        if (cmd != nullptr && cmd->target_count > 0) {
            for (u32 i = 0; i < cmd->target_count && u->n < MAX_TARGETS; i++)
                if (E(s, cmd->targets[i]) != nullptr)
                    u->targets[u->n++] = cmd->targets[i];
            return DND_OK;
        }
        FOR_ROWS(&s->w, TB_ENT, ent, t)
            if (!t->dead && t->pos.map == 0 && n < countof(list) && relation_ok(s, u, a, t, g->rel) &&
                passes_filter(s, u, t))
                list[n++] = t->h.id;
        return n == 0 ? DND_OK
                      : ask_entities(s, u->actor, "area_targets", u->spell != 0 ? u->spell : u->action, list,
                                     n, 0, imin((i32)n, MAX_TARGETS), false, u->targets, &u->n);
    }
    const area_inst area = {.shape = shape, .origin = u->point, .dir_x = u->dir_x, .dir_y = u->dir_y,
                            .size = u->area_size, .width = u->area_width, .thick = g->area.thick,
                            .host = shape == AREA_EMANATION ? begins_at(s, u, a)->h.id : 0};
    ent_id all[256];
    const u32 n = area_entities(s, &area, all, countof(all));
    ent_id fit[MAX_TARGETS];
    u32 k = 0;
    for (u32 i = 0; i < n && k < MAX_TARGETS; i++) {
        ent *t = E(s, all[i]);
        const bool self = all[i] == u->actor;
        // The origin of a self-centered area isn't part of it unless the rule says so.
        if (self && g->area.from_self && !g->include_self)
            continue;
        if (relation_ok(s, u, a, t, g->rel) && passes_filter(s, u, t) && in_touch(s, u, a, t) &&
            !shielded_from(s, u->actor, magic_use(u), -1, t))
            fit[k++] = all[i];
    }
    if (g->area.from_self && g->include_self) {
        bool have = false;
        for (u32 i = 0; i < k; i++)
            have |= fit[i] == u->actor;
        if (!have && k < MAX_TARGETS && passes_filter(s, u, a))
            fit[k++] = u->actor;
    }
    if (g->rel == REL_CHOSEN && k > 0)
        return ask_entities(s, u->actor, "choose_affected", u->spell != 0 ? u->spell : u->action, fit, k, 0,
                            (i32)k, false, u->targets, &u->n);
    memcpy(u->targets, fit, k * sizeof(ent_id));
    u->n = k;
    return DND_OK;
}

static status acquire_targets(session *s, use_ctx *u, const dnd_command *cmd)
{
    if (u->n > 0) { // supplied by the caller
        rctx c = use_context(s, u);
        i32 count = 1;
        TRY(num_eval(&c, u->act->tgt.count, &count));
        share_out(u, iclamp(count + u->extra_targets, 1, MAX_TARGETS));
        return DND_OK;
    }
    switch (u->act->tgt.kind) {
    case TGT_SELF:
        u->targets[0] = u->actor;
        u->n = 1;
        return DND_OK;
    case TGT_CREATURE:
    case TGT_OBJECT:
    case TGT_ANY:
    case TGT_CORPSE: return pick_entities(s, u, cmd);
    case TGT_POINT: return pick_place(s, u, cmd, false);
    case TGT_AREA:
    case TGT_CELLS: return pick_area(s, u, cmd);
    default: return DND_OK;
    }
}

// --- the pipeline ----------------------------------------------------------------------------------------------------
static status pay_usage(session *s, use_ctx *u)
{
    ent *e = E(s, u->actor);
    const action_def *a = u->act;
    const def_id key = usage_key(s, u->action);
    const action_def *limit = db_action(s->db, key);
    const item_id counter = usage_item(s, u->action, u->item);
    const ent_id holder = u->object != 0 ? u->object : u->actor;
    if (limit->per == PER_COOLDOWN) {
        rctx c = use_context(s, u);
        i32 seconds = 0;
        TRY(num_eval(&c, limit->uses, &seconds));
        TRY(cool_down(s, holder, counter, key, seconds));
    } else if (limit->per == PER_TURN) {
        const i32 stamp = (i32)(s->w.hdr->turn_no & 0x7FFF);
        TRY(uses_add(s, holder, counter, key, stamp - uses_spent(s, holder, counter, key)));
    } else if (limit->per != PER_NONE) {
        TRY(uses_add(s, holder, counter, key, 1));
        EMIT(s, RESOURCE, resource, 0, .who = holder, .resource = key,
             .used = uses_spent(s, holder, counter, key), .maximum = action_uses_max(s, e, u->action, u->via));
    }
    if (a->resource != 0) {
        rctx c = use_context(s, u);
        i32 n = 0;
        TRY(num_eval(&c, a->spend, &n));
        if (resource_left(s, e, a->resource) < n)
            return refuse(s, DND_E_NO_USES, "not_enough_resource", a->resource, u->actor, n);
        TRY(resource_change(s, e, a->resource, -n));
    }
    item *i = item_get(&s->w, u->item);
    if (i != nullptr && (a->charges.k > 0 || a->charges.code.at != 0)) {
        i32 n = num_now(s, u->actor, u->via, a->charges);
        if (a->charges_max > 0 && imin(a->charges_max, i->charges) > n)
            TRY(ask_number(s, u->actor, "charges", i->def, n, imin(a->charges_max, i->charges), &n));
        u->charges = n;
        TRY(spend_charges(s, u->item, n));
    }
    return DND_OK;
}

static status emit_use(session *s, const use_ctx *u)
{
    if (u->has_point)
        turn_toward(s, u->actor, u->point);
    else if (u->n > 0 && E(s, u->targets[0]) != nullptr)
        turn_toward(s, u->actor, E(s, u->targets[0])->pos);
    static const char *const costs[] = {"action", "bonus", "reaction", "free", "attack",
                                        "legendary", "movement", "time", "lair", "object"};
    if (u->spell != 0) {
        EMIT(s, SPELL_CAST, spell_cast, u->action, .who = u->actor, .spell = u->spell, .level = u->slot,
             .slot_spent = u->slot_spent != 0, .ritual = u->ritual, .with_item = u->from_item ? u->item : 0);
    } else {
        EMIT(s, ACTION, action, 0, .who = u->actor, .action = u->action, .cost = costs[u->cost],
             .with_item = u->item);
    }
    return DND_OK;
}

static status announce(session *s, use_ctx *u, event_id ev, bool *cancel)
{
    fire_args a = {.role = {u->actor, u->n > 0 && u->targets[0] != u->actor ? u->targets[0] : 0},
                   .ctx = {.s = s, .use = u, .cancel = cancel}};
    if (u->trigger != nullptr) { // keep the original event visible to counter-reactions
        a.ctx.atk = u->trigger->atk;
        a.ctx.test = u->trigger->test;
        a.ctx.dmg = u->trigger->dmg;
    }
    return fire(s, ev, &a);
}

static status resolve(session *s, use_ctx *u)
{
    rctx c = use_context(s, u);
    if (u->act->form != ATKF_NONE) { // a stat block attack
        for (u32 i = 0; i < u->n; i++) {
            const attack_req r = {.attacker = u->actor, .target = u->targets[i], .action = u->action};
            atk_ctx *a = arena_new(&s->tmp, atk_ctx);
            if (a == nullptr)
                return DND_E_NOMEM;
            TRY(attack_prepare(s, &r, a));
            TRY(attack_resolve(s, a));
        }
        return DND_OK;
    }
    if (u->act->casts != 0) {
        i32 level = 0;
        TRY(num_eval(&c, u->act->cast_level, &level));
        TRY(may_cast(s, u->actor, u->act->casts, needs_no_components(u)));
        return cast_free(s, u, u->actor, u->act->casts, level, u->targets, u->n, u->point, u->has_point,
                         u->trigger, u->act->tgt.kind == TGT_NONE ? u->cmd : nullptr, needs_no_components(u));
    }
    TRY(vm_run(&c, u->act->use, nullptr));
    if (u->attack != nullptr) {
        TRY(attack_finish(s, u->attack));
        u->attack = nullptr;
    }
    return DND_OK;
}

static status finish_item(session *s, use_ctx *u)
{
    const item *i = item_get(&s->w, u->item);
    if (i == nullptr || !u->from_item || u->spilled)
        return DND_OK;
    return db_item(s->db, i->def)->consumable ? take_item(s, u->item, 1) : DND_OK;
}

status declare_use(session *s, use_ctx *u)
{
    if (u->declared)
        return DND_OK;
    u->declared = true;
    TRY(compute_numbers(s, u));
    return announce(s, u, EV_DECLARE, nullptr);
}

// A ball of fire sets what lies on the ground alight even if it hits nobody.
static status sweep_ground(session *s, const use_ctx *u)
{
    const action_def *a = u->act;
    if (a->elements != 0 && a->tgt.kind == TGT_AREA && u->has_point && s->db->reactive) {
        const area_inst area = {.shape = a->tgt.area.shape, .origin = u->point, .dir_x = u->dir_x, .dir_y = u->dir_y,
                                .size = u->area_size, .width = u->area_width, .thick = a->tgt.area.thick,
                                .host = a->tgt.area.shape == AREA_EMANATION ? u->actor : 0};
        FOR_BITS(t, a->elements)
            TRY(expose_area(s, &area, db_def(s->db, s->db->enum_def[K_DAMAGE][t])->id, u->actor));
    }
    return react_now(s);
}

static status run_use(session *s, use_ctx *u, const dnd_command *cmd)
{
    ent *e = E(s, u->actor);
    TRY(declare_use(s, u));
    TRY(acquire_targets(s, u, cmd));
    e = E(s, u->actor);
    if (u->spell != 0) {
        for (u32 i = 0; i < u->n && u->courier == 0 && u->act->range.k == RANGE_TOUCH; i++) {
            ent *t = E(s, u->targets[i]);
            if (t != nullptr && distance_ft(s, e, t) > u->range)
                u->courier = courier_for(s, u, e, t);
        }
        if (u->courier != 0)
            E(s, u->courier)->turn.reaction_used = true;
        if (!u->free)
            TRY(check_slot(s, e, u));
        if (!u->readied && !u->from_item)
            TRY(pay_cost(s, e, u->cost, 1, u->cost == COST_ACTION, 0, 0));
        else if (u->from_item && u->cost != COST_FREE)
            TRY(pay_cost(s, e, u->cost, 1, u->cost == COST_ACTION, 0, 0));
        if (u->concentration)
            TRY(end_concentration(s, u->actor));
        TRY(emit_use(s, u));
        bool countered = false;
        TRY(announce(s, u, EV_CAST, &countered));
        if (countered || u->cancelled) { // the slot isn't expended (as a rule), the action is
            if (u->wasted && !u->free)
                TRY(take_slot(s, u));
            EMIT(s, SPELL_FAILED, spell_failed, 0, .who = u->actor, .spell = u->spell, .reason = "countered");
            return DND_OK;
        }
        if (!u->free)
            TRY(take_slot(s, u));
        // Speaking the words gives a hidden caster away.
        if (u->sp->components & COMP_V && !u->no_components && !u->subtle)
            TRY(eff_remove_def(s, u->actor, s->db->wk.hidden, nullptr));
    } else {
        if (!u->readied)
            TRY(action_cost(s, e, u->action, u->act, u->item, true));
        TRY(pay_usage(s, u));
        TRY(emit_use(s, u));
        bool stopped = false;
        TRY(announce(s, u, EV_USE, &stopped));
        if (stopped)
            return finish_item(s, u);
        if (u->cost == COST_TIME)
            TRY(pass_time(s, (i64)u->act->minutes * 60)); // the work itself
    }
    if (E(s, u->actor) == nullptr || E(s, u->actor)->dead)
        return DND_OK;
    u->mark = s->w.hdr->births;
    TRY(resolve(s, u));
    TRY(sweep_ground(s, u));
    if ((db_def(s->db, u->spell != 0 ? u->spell : u->action)->flags & DEFF_NARRATIVE) != 0) {
        const def_id what = u->spell != 0 ? u->spell : u->action;
        // What the game master describes is sustained like anything else: it takes Concentration and its time runs out.
        if (u->spell != 0 && u->cast == 0 && (u->concentration || u->seconds != 0)) {
            const apply_args a = {.def = s->db->wk.described, .source = u->actor, .use = u};
            TRY(eff_apply(s, u->actor, &a, nullptr));
        }
        EMIT(s, NARRATIVE, narrative, what, .who = u->actor, .rule = what,
             .text = db_str(s->db, db_def(s->db, what)->text));
    }
    e = E(s, u->actor);
    if (u->spell != 0 && u->sp->level > 0 && e != nullptr)
        e->spell_turn = s->w.hdr->turn_no;
    TRY(finish_item(s, u));
    u->finished = true;
    return announce(s, u, u->spell != 0 ? EV_CASTED : EV_USED, nullptr);
}

status perform(session *s, use_ctx *u, const dnd_command *cmd)
{
    const cast_id ongoing = u->cast; // an action that is part of a spell cast before
    cast_hold(s, ongoing);
    u->under_way = true;
    u->cmd = cmd;
    const status st = run_use(s, u, cmd);
    u->under_way = false;
    if ((u->opened || ongoing != 0) && (st == DND_OK || is_refusal(st)))
        TRY(cast_release(s, ongoing != 0 ? ongoing : u->cast));
    return st;
}

// An action that is part of something else and costs nothing of its own. Nobody in reach is no reason to undo the rest.
status perform_free(session *s, ent_id who, def_id action, ent_id target, const dnd_command *aim, bool *done)
{
    *done = false;
    const action_def *d = db_action(s->db, action);
    const def_id key = usage_key(s, action);
    ent *e = E(s, who);
    if (e == nullptr || (db_action(s->db, key)->per != PER_NONE &&
                         uses_spent(s, who, 0, key) >= action_uses_max(s, e, action, 0)))
        return DND_OK;
    use_ctx u = {.actor = who, .action = action, .act = d, .ability = d->cast_ability, .cost = COST_FREE,
                 .readied = true,
                 .targets = {target}, .n = target != 0};
    inherit_numbers(s, e, &u);
    status st = DND_E_TARGET;
    if (aim != nullptr &&
        (aim->target != 0 || aim->target_count > 0 || aim->has_point || aim->dir_x != 0 || aim->dir_y != 0)) {
        use_ctx aimed = u;
        st = perform(s, &aimed, aim);
    }
    if (is_refusal(st)) // nobody was named, or somebody who doesn't fit (any more)
        st = perform(s, &u, nullptr);
    *done = st == DND_OK;
    return is_refusal(st) ? DND_OK : st;
}

// Whether that would make sense, whatever the action may cost otherwise.
bool could_perform(session *s, ent *e, def_id action, ent_id target)
{
    rctx c = ctx_for_entity(s, e->h.id);
    if (!vm_test(&c, db_action(s->db, action)->requires))
        return false;
    ent_id fits[64];
    const u32 n = possible_targets(s, e, &(action_src){.action = action}, 0, fits, countof(fits));
    for (u32 i = 0; i < n; i++)
        if (fits[i] == target)
            return true;
    return false;
}

// A spell turned back on somebody (Ring of Spell Turning): same numbers, nobody casts or sustains it.
status bounce_spell(session *s, const use_ctx *spell, ent_id by, ent_id onto)
{
    if (spell == nullptr || spell->spell == 0 || E(s, by) == nullptr || E(s, onto) == nullptr)
        return DND_OK;
    use_ctx u = *spell;
    u.actor = by;
    u.n = 1;
    u.targets[0] = onto;
    u.protected_mask = 0;
    u.heightened = u.glancing = u.courier = 0;
    u.via = u.via_zone = 0;
    u.cast = 0;
    u.trigger = nullptr;
    u.attack = nullptr;
    u.concentration = false;
    u.opened = false;
    u.mark = s->w.hdr->births;
    note(s, by, "spell_turned_back", spell->spell, 0);
    const status st = resolve(s, &u);
    if (u.opened && (st == DND_OK || is_refusal(st))) // see perform()
        TRY(cast_release(s, u.cast));
    return st;
}

// Later uses of an ongoing spell keep its numbers, and what they create lasts no longer than it does.
void inherit_numbers(session *s, const ent *e, use_ctx *u)
{
    const effect *f = eff_get(&s->w, u->via);
    const zone *z = zone_get(&s->w, u->via_zone);
    if (f == nullptr && z == nullptr) { // the stat block of a summoned creature
        u->slot = (u8)imax(e->summon_level, 0);
        u->mod = e->mod_fixed;
        return;
    }
    u->slot = f != nullptr ? f->level : z->level;
    const cast_id cast = f != nullptr ? f->cast : z->cast;
    const i64 expires = f != nullptr ? f->expires : z->expires;
    if (z != nullptr && f == nullptr) {
        u->dc = z->dc;
        u->atk = z->atk;
    }
    const cast_rec *k = cast_get(&s->w, cast);
    if (k == nullptr)
        return;
    u->dc = k->dc;
    u->atk = k->atk;
    u->ability = k->ability;
    u->mod = k->mod;
    u->cast = cast;
    u->seconds = expires == NEVER ? -1 : i64_max(expires - s->w.hdr->time, 1);
}

status use_action(session *s, ent_id actor, def_id action, const dnd_command *cmd)
{
    ent *e = E(s, actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, actor, 0);
    if (db_def(s->db, action)->kind != K_ACTION)
        return refuse(s, DND_E_ARG, "not_an_action", action, actor, 0);
    action_src src = find_action(s, e, action);
    if (cmd != nullptr && cmd->item != 0) { // a specific item among several of the same kind
        action_src all[128];
        const u32 n = list_actions(s, e, all, countof(all));
        for (u32 i = 0; i < n; i++)
            if (all[i].action == action && all[i].item == cmd->item)
                src = all[i];
    } else if (cmd != nullptr && src.object != 0 && cmd->target != 0) { // or a specific object
        action_src all[128];
        const u32 n = list_actions(s, e, all, countof(all));
        for (u32 i = 0; i < n; i++)
            if (all[i].action == action && all[i].object == cmd->target)
                src = all[i];
    }
    if (src.action == 0)
        return refuse(s, DND_E_REQUIREMENT, "action_not_available", action, actor, 0);
    const action_def *a = db_action(s->db, action);
    if (a->flags & AF_MULTI)
        return refuse(s, DND_E_ARG, "use_the_individual_attacks", action, actor, 0);
    if (a->triggers.n > 0 && (cmd == nullptr || cmd->c == 0))
        return refuse(s, DND_E_REQUIREMENT, "needs_its_trigger", action, actor, 0);
    TRY(action_ready(s, e, &src));
    const item *what = src.item == 0 && cmd != nullptr ? item_get(&s->w, cmd->item) : nullptr; // to be thrown, say
    if (src.item == 0 && cmd != nullptr && cmd->item != 0 && (what == nullptr || what->owner != actor))
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", action, actor, 0);
    use_ctx u = {.actor = actor, .action = action, .act = a, .via = src.via,
                 .item = what != nullptr ? cmd->item : src.item,
                 .via_zone = src.zone, .object = src.object, .ability = a->cast_ability, .cost = a->cost,
                 .from_item = src.item != 0 && src.via == 0};
    inherit_numbers(s, e, &u);
    return perform(s, &u, cmd);
}
