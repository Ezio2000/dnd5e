// Combat: Initiative, turns and rounds, and the action economy.
#include "engine/session.h"

ent_id current_turn(const session *s)
{
    const combat_state *c = &s->w.hdr->combat;
    return c->active && c->current < c->n ? c->order[c->current] : 0;
}

bool is_turn_of(const session *s, ent_id who)
{
    const ent_id cur = current_turn(s);
    if (cur == 0 || who == 0)
        return false;
    if (cur == who)
        return true;
    const ent *e = ent_get(&s->w, who);
    if (e == nullptr || e->turn.shares)
        return e != nullptr;
    const ent *r = !e->independent ? ent_get(&s->w, e->rider) : nullptr; // a controlled mount acts on its rider's turn
    return r != nullptr && (r->h.id == cur || r->turn.shares);
}

// Whoever does something is the one whose turn it is from now on, if several take theirs together.
void step_forward(session *s, ent_id who)
{
    combat_state *c = &s->w.hdr->combat;
    const ent *e = E(s, who);
    if (e == nullptr || !c->active || !e->turn.shares)
        return;
    for (u32 i = 0; i < c->n; i++)
        if (c->order[i] == who && !c->extra[i])
            c->current = i;
}

void reset_turn(session *s, ent *e)
{
    e->turn = (turn_state){};
    const monster_def *m = e->monster != 0 ? db_monster(s->db, e->monster) : nullptr;
    if (m != nullptr) {
        const bool lair = map_info(&s->w, e->pos.map)->lair;
        e->legendary_left = lair ? m->legendary_lair : m->legendary;
    }
}

// --- action economy --------------------------------------------------------------------------------------------------
static bool haste_allows(session *s, u32 flags, def_id action)
{
    const well_known *k = &s->db->wk;
    return (flags & (AF_UTILIZE | AF_ATTACK)) != 0 || action == k->dash || action == k->disengage ||
           action == k->hide;
}

static status action_token(session *s, ent *e, bool magic, u32 flags, def_id action, bool take)
{
    turn_state *t = &e->turn;
    const bool haste_ok = t->extra_haste && !magic && haste_allows(s, flags, action);
    // The limited extra action is spent first, except on attacks, where the full action is worth more.
    if (haste_ok && !(flags & AF_ATTACK)) {
        if (take)
            t->extra_haste = false;
        return DND_OK;
    }
    if (!t->action_used) {
        if (take)
            t->action_used = true;
        return DND_OK;
    }
    if (t->extra_any > 0) {
        if (take)
            t->extra_any--;
        return DND_OK;
    }
    if (t->extra_surge > 0 && !magic) {
        if (take)
            t->extra_surge--;
        return DND_OK;
    }
    if (haste_ok) {
        if (take) {
            t->extra_haste = false;
            t->haste_attack = true;
        }
        return DND_OK;
    }
    return DND_E_NO_ACTION;
}

static status cost_step(session *s, ent *e, enum cost_kind k, i32 n, bool magic, u32 flags,
                        def_id action, bool take)
{
    const ent_id who = e->h.id;
    if (k == COST_FREE)
        return DND_OK;
    if (k == COST_ACTION && has_flag(s, e, FL_NO_ACTION))
        return refuse(s, DND_E_NO_ACTION, "cannot_take_actions", 0, who, 0);
    const defn *giver = db_def(s->db, db_def(s->db, action)->parent);
    if (k == COST_ACTION && has_flag(s, e, FL_ONLY_DASH) && action != s->db->wk.dash &&
        !(giver->kind == K_EFFECT && giver->cat == CAT_EFFECT))
        return refuse(s, DND_E_NO_ACTION, "only_the_dash_action", action, who, 0);
    if (k == COST_BONUS && has_flag(s, e, FL_NO_BONUS))
        return refuse(s, DND_E_NO_BONUS, "cannot_take_bonus_actions", 0, who, 0);
    if (!s->w.hdr->combat.active || !e->in_combat) { // nobody counts actions, but there is one Reaction to each event
        if (k == COST_REACTION && e->turn.reaction_used)
            return refuse(s, DND_E_NO_REACTION, "reaction_already_used", 0, who, 0);
        if (k == COST_REACTION && take)
            e->turn.reaction_used = true;
        return DND_OK;
    }
    if (has_flag(s, e, FL_CANT_ACT) && !(flags & AF_NO_ACT_CHECK))
        return refuse(s, DND_E_INCAPACITATED, "incapacitated", 0, who, 0);
    const bool own = is_turn_of(s, who);
    turn_state *t = &e->turn;
    const well_known *wk = &s->db->wk;
    if ((k == COST_ACTION || k == COST_BONUS || k == COST_ATTACK) && is_steered(s, e) && action != wk->dash &&
        action != wk->disengage && action != wk->dodge)
        return refuse(s, DND_E_REQUIREMENT, "controlled_mounts_only_dash_disengage_dodge", action, who, 0);
    switch (k) {
    case COST_ACTION:
        if (!own)
            return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, who, 0);
        if ((has_flag(s, e, FL_LIMITED_ACTION) && t->bonus_used) ||
            (has_flag(s, e, FL_MOVE_OR_ACT) && (t->moved > 0 || t->bonus_used)))
            return refuse(s, DND_E_NO_ACTION, "only_one_thing_this_turn", 0, who, 0);
        if (action_token(s, e, magic, flags, action, take) != DND_OK)
            return refuse(s, DND_E_NO_ACTION, "action_already_used", 0, who, 0);
        if (take && magic)
            t->magic_actions++;
        return DND_OK;
    case COST_BONUS:
        if (!own)
            return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, who, 0);
        if (t->bonus_used)
            return refuse(s, DND_E_NO_BONUS, "bonus_action_already_used", 0, who, 0);
        if ((has_flag(s, e, FL_LIMITED_ACTION) && t->action_used) ||
            (has_flag(s, e, FL_MOVE_OR_ACT) && (t->moved > 0 || t->action_used)))
            return refuse(s, DND_E_NO_BONUS, "only_one_thing_this_turn", 0, who, 0);
        if (take)
            t->bonus_used = true;
        return DND_OK;
    case COST_REACTION:
        if (t->reaction_used || has_flag(s, e, FL_NO_REACTION))
            return refuse(s, DND_E_NO_REACTION, "reaction_already_used", 0, who, 0);
        if (take)
            t->reaction_used = true;
        return DND_OK;
    case COST_LEGENDARY:
        if (own || e->legendary_left < n)
            return refuse(s, DND_E_NO_USES, "no_legendary_actions", 0, who, n);
        if (take)
            e->legendary_left = (u8)(e->legendary_left - n);
        return DND_OK;
    case COST_MOVE:
        if (!own)
            return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, who, 0);
        if (movement_left(s, e, MM_WALK) < n)
            return refuse(s, DND_E_NO_MOVEMENT, "not_enough_movement", 0, who, n);
        if (take)
            t->moved = (i16)(t->moved + n);
        return DND_OK;
    case COST_OBJECT:
        if (!own || t->object_used)
            return cost_step(s, e, COST_ACTION, 1, false, flags | AF_UTILIZE, action, take);
        if (take)
            t->object_used = true;
        return DND_OK;
    case COST_TIME: return refuse(s, DND_E_STATE, "takes_too_long_in_combat", 0, who, 0);
    default: return DND_OK;
    }
}

status check_cost(session *s, ent *e, enum cost_kind k, i32 n, bool magic, u32 flags, def_id action)
{
    return cost_step(s, e, k, n, magic, flags, action, false);
}
status pay_cost(session *s, ent *e, enum cost_kind k, i32 n, bool magic, u32 flags, def_id action)
{
    return cost_step(s, e, k, n, magic, flags, action, true);
}

// --- Initiative ------------------------------------------------------------------------------------------------------
test_ctx initiative_test(session *s, ent *e)
{
    test_ctx t = {.kind = TEST_INIT, .roller = e->h.id, .ability = 1, .skill = NO_INDEX, .quiet = true};
    if (e->monster != 0)
        test_term(&t, e->monster, nullptr, db_monster(s->db, e->monster)->init_bonus, 0, 0);
    else
        test_term(&t, s->db->enum_def[K_ABILITY][1], nullptr, ability_mod(s, e, 1), 0, 0);
    if (e->surprised && option(s, "surprise_costs_a_turn") == 0)
        t.dis++;
    return t;
}

static status roll_initiative(session *s, ent *e, i32 *out)
{
    test_ctx t = initiative_test(s, e);
    const monster_def *m = e->monster != 0 ? db_monster(s->db, e->monster) : nullptr;
    if (option(s, "initiative_scores") != 0) { // fixed scores instead of rolling
        TRY(preview_test(s, &t));
        *out = 10 + t.bonus + (m != nullptr ? m->init_score_bonus : 0) + 5 * test_edge(&t);
        return DND_OK;
    }
    TRY(run_test(s, &t, nullptr, nullptr));
    *out = t.total;
    return DND_OK;
}

static bool acts_before(session *s, ent *a, ent *b)
{
    if (a->init != b->init)
        return a->init > b->init;
    const i32 da = ability_score(s, a, 1), db = ability_score(s, b, 1);
    if (da != db)
        return da > db;
    if (a->pc != b->pc)
        return a->pc;
    return id_index(a->h.id) < id_index(b->h.id);
}

// Drops the places of the departed and of second turns, or only that of `just`.
static void tidy_order(session *s, ent_id just)
{
    combat_state *c = &s->w.hdr->combat;
    u32 n = 0, current = c->current;
    for (u32 i = 0; i < c->n; i++) {
        const ent *e = E(s, c->order[i]);
        if (just != 0 ? c->order[i] == just : c->extra[i] || e == nullptr || !e->in_combat) {
            current -= i < c->current;
            continue;
        }
        c->order[n] = c->order[i];
        c->extra[n++] = c->extra[i];
    }
    c->n = n;
    c->current = current;
}

static void insert_place(combat_state *c, u32 at, ent_id who, bool extra)
{
    for (u32 i = c->n; i > at; i--) {
        c->order[i] = c->order[i - 1];
        c->extra[i] = c->extra[i - 1];
    }
    c->order[at] = who;
    c->extra[at] = extra;
    c->n++;
}

// Ties are settled by people: the creature gets this count and acts first among those who have the same.
status set_initiative(session *s, ent_id who, i32 total)
{
    combat_state *c = &s->w.hdr->combat;
    ent *e = E(s, who);
    if (!c->active || e == nullptr || !e->in_combat)
        return refuse(s, DND_E_STATE, "not_in_combat", 0, who, 0);
    const ent_id now = current_turn(s);
    const bool now_extra = c->current < c->n && c->extra[c->current];
    u32 from = 0;
    while (from < c->n && (c->order[from] != who || c->extra[from]))
        from++;
    for (u32 i = from; i + 1 < c->n; i++) {
        c->order[i] = c->order[i + 1];
        c->extra[i] = c->extra[i + 1];
    }
    c->n -= from < c->n;
    e->init = (i16)iclamp(total, -100, 100);
    u32 at = 0;
    while (at < c->n && (E(s, c->order[at]) == nullptr || c->extra[at] || E(s, c->order[at])->init > e->init))
        at++;
    insert_place(c, at, who, false);
    for (u32 i = 0; i < c->n; i++) // whoever is acting goes on acting
        if (c->order[i] == now && c->extra[i] == now_extra)
            c->current = i;
    EMIT(s, INITIATIVE, initiative, 0, .who = who, .total = e->init);
    return ride_along(s, who);
}

static status insert_combatant(session *s, ent_id who, i32 total, ent_id right_after)
{
    combat_state *c = &s->w.hdr->combat;
    tidy_order(s, who); // somebody who fell and is back takes a new place
    if (c->n == MAX_ORDER)
        return refuse(s, DND_E_LIMIT, "too_many_combatants", 0, who, 0);
    ent *e = E(s, who);
    e->init = (i16)total;
    e->in_combat = true;
    e->flying |= in_the_air(s, e->pos);
    u32 at = 0;
    if (right_after != 0) {
        while (at < c->n && c->order[at] != right_after)
            at++;
        at = umin(at + 1, c->n);
    } else {
        while (at < c->n) {
            ent *o = E(s, c->order[at]);
            if (o != nullptr && acts_before(s, e, o))
                break;
            at++;
        }
    }
    insert_place(c, at, who, false);
    if (at <= c->current && c->n > 1 && c->round > 0)
        c->current++; // keep pointing at the same creature
    EMIT(s, INITIATIVE, initiative, 0, .who = who, .total = total, .surprised = e->surprised);
    e->turn.reaction_used |= e->surprised;
    e->surprised = e->surprised && option(s, "surprise_costs_a_turn") != 0; // until its first turn is over
    return DND_OK;
}

status join_combat(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->in_combat || !s->w.hdr->combat.active || e->kind == ENT_OBJECT)
        return DND_OK;
    reset_turn(s, e);
    if (e->summoner != 0) { // summoned creatures share their summoner's Initiative
        const ent *o = E(s, e->summoner);
        if (o != nullptr && o->in_combat)
            return insert_combatant(s, who, o->init, e->summoner);
    }
    i32 total = 0;
    TRY(roll_initiative(s, e, &total));
    return insert_combatant(s, who, total, 0);
}

status ride_along(session *s, ent_id rider)
{
    const ent *r = E(s, rider);
    ent *m = steered_mount(s, r);
    if (m == nullptr || !s->w.hdr->combat.active || !r->in_combat || !m->in_combat)
        return DND_OK;
    reset_turn(s, m); // it can move and act even on the turn it is mounted
    return insert_combatant(s, m->h.id, r->init, rider);
}

status leave_combat(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e != nullptr && !e->pc)
        e->in_combat = false; // stays in the order so that turn bookkeeping is undisturbed
    return DND_OK;
}

// --- turns -----------------------------------------------------------------------------------------------------------
static status source_hooks(session *s, event_id ev, ent_id who)
{
    // "At the start of each of the caster's turns..." for effects sitting on somebody else.
    const u32 hid = hook_id(ev, 1);
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        const effect_def *d = db_effect(s->db, f->def);
        if (f->source == who && (d->hook_mask[hid / 64] & bit64(hid % 64)) &&
            !(f->state & (EFS_ENDING | EFS_OUTDONE))) {
            rctx c = {.s = s, .who = who};
            TRY(run_effect_hooks(s, f->h.id, hid, &c));
        }
    }
    return DND_OK;
}

static status turn_event(session *s, event_id ev, ent_id who)
{
    fire_args a = {.role = {who}, .ctx = {.s = s, .who = who}};
    TRY(source_hooks(s, ev, who));
    return fire(s, ev, &a);
}

static status recharge_rolls(session *s, ent_id who)
{
    ent *e = E(s, who);
    for (u32 row = e->use_first; row != 0;) {
        use_count *u = row_at(&s->w, TB_USE, row);
        row = u->next;
        const defn *d = db_def(s->db, u->key);
        if (d->kind != K_ACTION || u->used == 0)
            continue;
        const action_def *a = d->data;
        if (a->per != PER_RECHARGE)
            continue;
        i32 r = 0;
        TRY(roll_die(s, who, "recharge", 6, &r));
        if (r >= a->recharge) {
            u->used = 0;
            EMIT(s, RESOURCE, resource, 0, .who = who, .resource = u->key, .used = 0, .maximum = 1);
        }
    }
    return DND_OK;
}

static status open_turn(session *s, ent_id who)
{
    TRY(eff_expire_turn(s, who, true));
    TRY(recharge_uses(s, E(s, who), PER_ROUND));
    TRY(recharge_rolls(s, who));
    TRY(death_save(s, who));
    TRY(turn_event(s, EV_TURN_START, who));
    TRY(zones_turn(s, who, true));
    TRY(ice_underfoot(s, who, true));
    return eff_saves(s, who, SAVE_TURN_START);
}

static status start_turn(session *s, ent_id who, bool shares)
{
    ent *e = E(s, who);
    reset_turn(s, e);
    e->turn.shares = shares;
    if (e->surprised) {
        e->turn.action_used = e->turn.bonus_used = e->turn.reaction_used = e->turn.object_used = true;
        e->turn.moved = INT16_MAX / 2;
        note(s, who, "surprised", 0, 0);
    }
    ent *m = steered_mount(s, e); // has its turn together with its rider
    if (m != nullptr) {
        reset_turn(s, m);
        m->acted_round = s->w.hdr->combat.round;
    }
    FOR_ROWS(&s->w, TB_ENT, ent, o) // some take a Reaction on every turn of a fight
        if (o->turn.reaction_used && o->in_combat && has_tagged_effect(s, o, "reacts_every_turn"))
            o->turn.reaction_used = false;
    EMIT(s, TURN_STARTED, turn_started, 0, .who = who, .round = (i32)s->w.hdr->combat.round);
    TRY(open_turn(s, who));
    m = steered_mount(s, E(s, who));
    return m != nullptr ? open_turn(s, m->h.id) : DND_OK;
}

// The turn of whoever comes next in the order. With shared turns that is everybody on the same side who follows without
// an enemy in between.
static status begin_turns(session *s)
{
    combat_state *c = &s->w.hdr->combat;
    ent_id group[MAX_ORDER] = {c->order[c->current]};
    u32 n = 1;
    const ent *first = E(s, group[0]);
    s->w.hdr->turn_no++;
    for (u32 i = c->current + 1; i < c->n && option(s, "shared_turns") != 0 && !c->extra[c->current]; i++) {
        const ent *e = E(s, c->order[i]);
        if (e == nullptr || e->dead || !e->in_combat || is_steered(s, e) || e->acted_round == c->round)
            continue; // no turn of its own, or not any more
        if (c->extra[i] || e->team != first->team)
            break;
        group[n++] = c->order[i];
    }
    for (u32 i = 0; i < n && n > 1; i++)
        E(s, group[i])->acted_round = c->round;
    for (u32 i = 0; i < n; i++)
        if (E(s, group[i]) != nullptr)
            TRY(start_turn(s, group[i], n > 1));
    return DND_OK;
}

static status crowded_space(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || e->pos.map == 0 || e->carrier != 0 || can_stand(s, e, e->pos, false) ||
        size_of(s, e) == SZ_TINY)
        return DND_OK;
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->h.id != who && !o->dead && distance_ft(s, e, o) == 0 && size_of(s, o) >= size_of(s, e) &&
            size_of(s, o) != SZ_TINY && o->h.id != e->mount && o->h.id != e->rider) {
            const apply_args p = {.def = s->db->wk.prone, .source = who, .no_cast = true};
            return eff_apply(s, who, &p, nullptr);
        }
    return DND_OK;
}

static status legendary_actions(session *s, ent_id after)
{
    // Immediately after another creature's turn, each legendary creature may act.
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        const ent_id who = e->h.id;
        if (who == after || e->dead || !e->in_combat || e->legendary_left == 0 || e->monster == 0 ||
            has_flag(s, e, FL_CANT_ACT))
            continue;
        const monster_def *m = db_monster(s->db, e->monster);
        dnd_option opts[16];
        u32 n = 0;
        for (u32 i = 0; i < m->actions.n && n < countof(opts) - 1; i++) {
            const def_id id = m->actions.p[i];
            if (db_action(s->db, id)->cost == COST_LEGENDARY && action_available(s, e, &(action_src){.action = id}))
                opts[n++] = (dnd_option){.label = db_id(s->db, id), .def = id,
                                         .value = db_action(s->db, id)->cost_n};
        }
        if (n == 0)
            continue;
        opts[n] = (dnd_option){.label = "decline"};
        u32 pick = n;
        TRY(ask_option(s, who, "legendary_action", 0, opts, n + 1, &pick));
        if (pick == n)
            continue;
        const status st = use_action(s, who, opts[pick].def, nullptr);
        if (st != DND_OK && !is_refusal(st))
            return st;
        if (st != DND_OK) // nobody in reach after all: the moment passes
            note(s, who, "action_came_to_nothing", opts[pick].def, 0);
    }
    return DND_OK;
}

static status next_turn(session *s)
{
    combat_state *c = &s->w.hdr->combat;
    for (u32 tries = 0; tries <= 2 * c->n && c->active; tries++) {
        c->current++;
        if (c->current >= c->n) {
            tidy_order(s, 0);
            c->current = 0;
            c->round++;
            s->w.hdr->time += 6;
            EMIT(s, ROUND_STARTED, round_started, 0, .round = (i32)c->round);
            TRY(burn_items(s, 6));
            TRY(eff_expire_time(s));
            FOR_ROWS(&s->w, TB_ENT, ent, e)
                if (e->in_combat && !e->dead)
                    TRY(fire_simple(s, EV_ROUND_START, e->h.id));
        }
        const ent *e = E(s, c->order[c->current]);
        if (e != nullptr && !e->dead && e->in_combat && !is_steered(s, e) &&
            (e->acted_round != c->round || c->round == 0))
            return begin_turns(s);
    }
    return DND_OK;
}

static status close_turn(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e != nullptr && !e->dead) {
        TRY(turn_event(s, EV_TURN_END, who));
        TRY(zones_turn(s, who, false));
        TRY(eff_saves(s, who, SAVE_TURN_END));
        TRY(crowded_space(s, who));
        TRY(wind_brings_down(s, who));
        TRY(breathe(s, who, 6));
    }
    TRY(eff_expire_turn(s, who, false));
    e = E(s, who);
    if (e != nullptr) { // actions left open don't carry over
        e->turn.reaction_used &= !e->surprised;
        e->surprised = false;
        e->turn.attack_open = false;
        e->turn.attacks_left = 0;
        e->turn.multi = 0;
    }
    return DND_OK;
}

status end_turn(session *s, ent_id who)
{
    combat_state *c = &s->w.hdr->combat;
    if (!c->active)
        return refuse(s, DND_E_STATE, "not_in_combat", 0, 0, 0);
    if (who != 0 && !is_turn_of(s, who))
        return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, who, 0);
    step_forward(s, who);
    who = current_turn(s);
    const ent *m = steered_mount(s, E(s, who));
    if (m != nullptr && m->in_combat)
        TRY(close_turn(s, m->h.id));
    TRY(close_turn(s, who));
    EMIT(s, TURN_ENDED, turn_ended, 0, .who = who);
    TRY(legendary_actions(s, who));
    ent *e = E(s, who);
    if (e != nullptr) {
        const bool shared = e->turn.shares;
        e->turn.shares = false;
        e->extra_turn = e->extra_turns > 0 && !e->dead;
        if (e->extra_turn) { // several turns in a row
            e->extra_turns--;
            s->w.hdr->turn_no++;
            return start_turn(s, who, shared);
        }
        e->extra_turns = 0;
    }
    for (u32 i = 0; i < c->n; i++) { // somebody else hasn't finished yet
        const ent *o = E(s, c->order[i]);
        if (o == nullptr || o->dead || !o->in_combat || !o->turn.shares)
            continue;
        c->current = i;
        return DND_OK;
    }
    return next_turn(s);
}

// --- starting and ending ---------------------------------------------------------------------------------------------
// Thief's Reflexes: another turn during the first round, at Initiative minus 10.
static void second_turns(session *s)
{
    combat_state *c = &s->w.hdr->combat;
    for (u32 i = 0; i < c->n && c->n < MAX_ORDER; i++) {
        ent *e = E(s, c->order[i]);
        if (c->extra[i] || e == nullptr || !has_tagged_effect(s, e, "acts_twice_in_first_round"))
            continue;
        const i32 init = e->init - 10;
        u32 at = i + 1;
        while (at < c->n && E(s, c->order[at]) != nullptr && E(s, c->order[at])->init >= init)
            at++;
        insert_place(c, at, e->h.id, true);
    }
}

status start_combat(session *s, const dnd_command *cmd)
{
    combat_state *c = &s->w.hdr->combat;
    if (c->active)
        return refuse(s, DND_E_STATE, "already_in_combat", 0, 0, 0);
    ent_id list[MAX_ORDER];
    u32 n = 0;
    if (cmd->target_count > 0) {
        for (u32 i = 0; i < cmd->target_count && n < MAX_ORDER; i++)
            list[n++] = cmd->targets[i];
    } else {
        FOR_ROWS(&s->w, TB_ENT, ent, e)
            if (!e->dead && e->kind == ENT_CREATURE && e->pos.map != MAP_ELSEWHERE && n < MAX_ORDER)
                list[n++] = e->h.id;
    }
    if (n < 1)
        return refuse(s, DND_E_ARG, "nobody_to_fight", 0, 0, 0);
    *c = (combat_state){.active = true};
    EMIT(s, COMBAT_STARTED, combat_started, 0, .participants = (i32)n);
    // Identical monsters on one side share a single roll.
    struct {
        def_id monster;
        u16 team;
        i32 total;
    } groups[32];
    u32 n_groups = 0;
    const bool grouped = option(s, "group_initiative") != 0;
    for (u32 i = 0; i < n; i++) {
        ent *e = E(s, list[i]);
        if (e == nullptr || e->dead || e->kind == ENT_OBJECT)
            continue;
        reset_turn(s, e);
        i32 total = 0;
        bool shared = false;
        for (u32 g = 0; g < n_groups && grouped && e->monster != 0 && !e->surprised; g++)
            if (groups[g].monster == e->monster && groups[g].team == e->team) {
                total = groups[g].total;
                shared = true;
            }
        if (!shared) {
            TRY(roll_initiative(s, e, &total));
            if (e->monster != 0 && n_groups < countof(groups) && !e->surprised) {
                groups[n_groups].monster = e->monster;
                groups[n_groups].team = e->team;
                groups[n_groups++].total = total;
            }
        }
        TRY(insert_combatant(s, list[i], total, 0));
    }
    if (c->n == 0)
        return refuse(s, DND_E_TARGET, "nobody_to_fight", 0, 0, 0);
    for (u32 i = 0; i < n; i++)
        TRY(ride_along(s, list[i]));
    c->round = 1;
    c->current = 0;
    EMIT(s, ROUND_STARTED, round_started, 0, .round = 1);
    for (u32 i = 0; i < c->n; i++)
        TRY(fire_simple(s, EV_COMBAT_START, c->order[i]));
    second_turns(s);
    return begin_turns(s);
}

status end_combat(session *s)
{
    combat_state *c = &s->w.hdr->combat;
    if (!c->active)
        return refuse(s, DND_E_STATE, "not_in_combat", 0, 0, 0);
    const i32 rounds = (i32)c->round;
    c->active = false;
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (!e->in_combat)
            continue;
        e->in_combat = false;
        reset_turn(s, e);
        TRY(fire_simple(s, EV_COMBAT_END, e->h.id));
    }
    *c = (combat_state){};
    EMIT(s, COMBAT_ENDED, combat_ended, 0, .rounds = rounds);
    s->w.hdr->time += 6;
    s->w.hdr->turn_no++;
    return eff_expire_time(s);
}
