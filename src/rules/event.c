// Event dispatch: finds the hooks that listen to a rule event, and offers triggered actions.
#include "engine/session.h"

constexpr u32 MAX_LISTENERS = 64;

static bool mask_has(const u64 *mask, u32 bit) { return (mask[bit / 64] & bit64(bit % 64)) != 0; }

// --- once per turn / round / rest ------------------------------------------------------------------------------------
static bool once_spent(session *s, effect *f, const hook *h, u32 index)
{
    const u32 bit = 1u << (index & 31);
    switch (h->once) {
    case PER_NONE: return false;
    case PER_TURN: return f->once_turn == s->w.hdr->turn_no && (f->once_turn_mask & bit);
    case PER_ROUND: return f->once_round == s->w.hdr->combat.round && (f->once_round_mask & bit);
    default: return (f->once_rest_mask & bit) != 0;
    }
}

static void once_mark(session *s, effect *f, const hook *h, u32 index)
{
    const u32 bit = 1u << (index & 31);
    switch (h->once) {
    case PER_NONE: break;
    case PER_TURN:
        if (f->once_turn != s->w.hdr->turn_no)
            f->once_turn_mask = 0;
        f->once_turn = s->w.hdr->turn_no;
        f->once_turn_mask |= bit;
        break;
    case PER_ROUND:
        if (f->once_round != s->w.hdr->combat.round)
            f->once_round_mask = 0;
        f->once_round = s->w.hdr->combat.round;
        f->once_round_mask |= bit;
        break;
    default: f->once_rest_mask |= bit; break;
    }
}

void renew_hooks(session *s, effect *f, enum usage_per rest)
{
    const effect_def *d = db_effect(s->db, f->def);
    for (u32 i = 0; i < d->hooks.n; i++) {
        const enum usage_per once = d->hooks.p[i].once;
        if (rest == PER_DAWN    ? once == PER_DAWN
            : rest == PER_LONG ? once != PER_EVER && once != PER_DAWN
                                : once == PER_SHORT)
            f->once_rest_mask &= ~(1u << (i & 31));
    }
}

// What a hook can't do doesn't happen; the event it reacts to goes on.
static status run_body(session *s, rctx *c, code_ref body, def_id def)
{
    const ent_id who = c->self;
    const status st = vm_run(c, body, nullptr);
    if (!is_refusal(st))
        return st;
    note(s, who, "effect_comes_to_nothing", def, st);
    return DND_OK;
}

// --- hooks of one effect ---------------------------------------------------------------------------------------------
// A hook isn't set off again by what it does to the creature it reacts to: oil that burns when its bearer takes Fire
// damage deals Fire damage itself.
static bool already_running(const session *s, const running_hook *h)
{
    for (const running_hook *r = s->hooks; r != nullptr; r = r->outer)
        if (r->eff == h->eff && r->hook == h->hook && r->subject == h->subject)
            return true;
    return false;
}

static status run_hooks_of(session *s, eff_id id, def_id def, u32 hid, const rctx *tmpl)
{
    const effect_def *d = db_effect(s->db, def);
    if (!mask_has(d->hook_mask, hid))
        return DND_OK;
    for (u32 i = 0; i < d->hooks.n; i++) {
        const hook *h = &d->hooks.p[i];
        if (h->id != hid)
            continue;
        effect *f = eff_get(&s->w, id);
        const running_hook here = {.eff = id, .hook = h, .subject = tmpl != nullptr ? tmpl->subject : 0,
                                   .outer = s->hooks};
        if (f == nullptr || once_spent(s, f, h, i) || already_running(s, &here))
            continue;
        // "Ends when the target casts a spell" doesn't mean the spell that made it so.
        if (tmpl != nullptr && tmpl->use != nullptr && tmpl->use->finished && f->born > tmpl->use->mark)
            continue;
        rctx c = tmpl != nullptr ? *tmpl : (rctx){.s = s};
        c.s = s;
        c.self = f->owner;
        c.source = f->source != 0 ? f->source : f->owner;
        c.eff = id;
        c.item = f->item;
        c.zone = f->zone;
        c.cast = f->cast;
        c.hook = true;
        c.harmful = h->damages;
        if (!vm_test(&c, h->when))
            continue;
        if (h->ask) {
            bool yes = false;
            TRY(ask_confirm(s, f->owner, h->prompt != 0 ? db_str(s->db, h->prompt) : "use_feature", def,
                            c.atk != nullptr ? c.atk->target : 0, &yes));
            if (!yes)
                continue;
            f = eff_get(&s->w, id);
        }
        if (f != nullptr)
            once_mark(s, f, h, i);
        s->hooks = &here;
        cast_hold(s, c.cast);
        const status st = run_body(s, &c, h->body, def);
        s->hooks = here.outer;
        TRY(st);
        TRY(cast_release(s, c.cast));
    }
    return DND_OK;
}

status run_effect_hooks(session *s, eff_id id, u32 hid, const rctx *ctx)
{
    const effect *f = eff_get(&s->w, id);
    if (f == nullptr)
        return DND_OK;
    const def_id def = f->def;
    TRY(run_hooks_of(s, id, def, hid, ctx));
    const effect_def *d = db_effect(s->db, def);
    FOR_BITS(k, d->conditions)
        if (d->cat != CAT_CONDITION || (u32)k != d->cond_index)
            TRY(run_hooks_of(s, id, s->db->conditions[k], hid, ctx));
    return DND_OK;
}

static status run_hooks_for(session *s, ent_id who, u32 hid, const rctx *ctx)
{
    ent *e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    derive(s, e);
    if (!mask_has(e->d.hook_mask, hid))
        return DND_OK;
    // Snapshot the listeners: hooks may add or end effects.
    struct {
        eff_id id;
        def_id def;
    } list[MAX_LISTENERS];
    u32 n = 0;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
        if (!mask_has(d->hook_mask, hid))
            continue;
        if (n == MAX_LISTENERS)
            return DND_E_LIMIT;
        list[n].id = f->h.id;
        list[n++].def = def;
    }
    for (u32 i = 0; i < n; i++)
        TRY(run_hooks_of(s, list[i].id, list[i].def, hid, ctx));
    return DND_OK;
}

// --- hooks of zones --------------------------------------------------------------------------------------------------
status run_zone_hooks(session *s, zone_id id, u32 hid, const rctx *tmpl)
{
    const zone *over = zone_get(&s->w, id);
    const cast_rec *k = over != nullptr ? cast_get(&s->w, over->cast) : nullptr;
    if (k != nullptr && k->ended && hid != hook_id(EV_END, 0))
        return DND_OK; // the spell is over: those it lets go of don't fall into it again
    const zone *z = zone_get(&s->w, id);
    if (z == nullptr)
        return DND_OK;
    const zone_def *d = db_zone(s->db, z->def);
    if (!mask_has(d->hook_mask, hid))
        return DND_OK;
    for (u32 i = 0; i < d->hooks.n; i++) {
        const hook *h = &d->hooks.p[i];
        z = zone_get(&s->w, id);
        if (h->id != hid || z == nullptr)
            continue;
        rctx c = tmpl != nullptr ? *tmpl : (rctx){.s = s};
        c.s = s;
        c.self = c.source = z->source;
        c.eff = 0;
        c.zone = id;
        c.cast = z->cast;
        c.hook = true;
        c.harmful = true; // nobody wants to give in to clouds, storms and traps
        if (!vm_test(&c, h->when))
            continue;
        cast_hold(s, c.cast);
        TRY(run_body(s, &c, h->body, z->def));
        TRY(cast_release(s, c.cast));
    }
    return DND_OK;
}

status run_def_hooks(session *s, def_id def, u32 hid, const rctx *ctx)
{
    const effect_def *d = db_effect(s->db, def);
    for (u32 i = 0; i < d->hooks.n; i++) {
        const hook *h = &d->hooks.p[i];
        rctx c = *ctx;
        if (h->id != hid || !vm_test(&c, h->when))
            continue;
        if (h->ask) {
            bool yes = false;
            TRY(ask_confirm(s, c.self, h->prompt != 0 ? db_str(s->db, h->prompt) : "use_feature", def,
                            c.atk != nullptr ? c.atk->target : 0, &yes));
            if (!yes)
                continue;
        }
        TRY(run_body(s, &c, h->body, def));
    }
    return DND_OK;
}

// --- dispatch --------------------------------------------------------------------------------------------------------
status fire(session *s, event_id ev, fire_args *a)
{
    static const struct {
        bool seen, answered;
    } events[EV_COUNT] = {
#define X(n, s, c, a, b, d) [EV_##n] = {sizeof d > 1, ((c) & CX_ANSWER) != 0},
        EVENT_LIST(X)
#undef X
    };
    const bool seen = events[ev].seen && !a->unseen;
    a->ctx.s = s;
    a->ctx.subject = a->role[0];
    for (u32 r = 0; r < 2; r++)
        if (a->role[r] != 0)
            TRY(run_hooks_for(s, a->role[r], hook_id(ev, r), &a->ctx));
    const ent_id skip = a->skip != 0 ? a->skip : a->role[0];
    if (seen) {
        const ent *at = E(s, a->role[0] != 0 ? a->role[0] : a->role[1]);
        FOR_ROWS(&s->w, TB_ENT, ent, o)
            if (!o->dead && o->h.id != skip && at != nullptr && same_map(o, at))
                TRY(run_hooks_for(s, o->h.id, hook_id(ev, 2), &a->ctx));
        FOR_ROWS(&s->w, TB_ZONE, zone, z)
            TRY(run_zone_hooks(s, z->h.id, hook_id(ev, 2), &a->ctx));
    }
    if (events[ev].answered && !a->unanswered) {
        for (u32 r = 0; r < 2; r++)
            if (a->role[r] != 0)
                TRY(offer_reactions(s, ev, r, a->role[r], &a->ctx));
        if (seen) {
            FOR_ROWS(&s->w, TB_ENT, ent, o)
                if (!o->dead && o->h.id != skip)
                    TRY(offer_reactions(s, ev, 2, o->h.id, &a->ctx));
        }
    }
    return DND_OK;
}

status fire_simple(session *s, event_id ev, ent_id self)
{
    fire_args a = {.role = {self}};
    return fire(s, ev, &a);
}

// --- triggered actions -----------------------------------------------------------------------------------------------
static void mark_trigger(ent *e, const action_def *a)
{
    for (u32 i = 0; i < a->triggers.n; i++)
        e->d.trigger_mask[a->triggers.p[i].hook / 64] |= bit64(a->triggers.p[i].hook % 64);
}

void derive_triggers(session *s, ent *e)
{
    action_src src[128];
    const u32 n = list_actions(s, e, src, countof(src));
    for (u32 i = 0; i < n; i++)
        mark_trigger(e, db_action(s->db, src[i].action));
    def_id spells[256];
    const u32 k = list_spells(s, e, spells, countof(spells));
    for (u32 i = 0; i < k; i++)
        mark_trigger(e, &db_spell(s->db, spells[i])->act);
}

static bool trigger_matches(session *s, ent_id who, const action_def *a, u32 hid, eff_id via, item_id item,
                            const rctx *trigger)
{
    rctx c = *trigger;
    c.self = who;
    const effect *f = eff_get(&s->w, via);
    c.source = f != nullptr && f->source != 0 ? f->source : who;
    c.eff = via;
    c.item = item;
    for (u32 i = 0; i < a->triggers.n; i++)
        if (a->triggers.p[i].hook == hid && vm_test(&c, a->triggers.p[i].when))
            return true;
    return false;
}

status offer_reactions(session *s, event_id ev, u32 role, ent_id who, rctx *trigger)
{
    constexpr u32 MAX_OFFERS = 16;
    const u32 hid = hook_id(ev, role);
    // A creature may answer one event several times (a free trigger and a Reaction), each once.
    def_id used[MAX_OFFERS];
    u32 n_used = 0;
    for (;;) {
        ent *e = E(s, who);
        if (e == nullptr || e->dead)
            return DND_OK;
        derive(s, e);
        if (!mask_has(e->d.trigger_mask, hid) || n_used == MAX_OFFERS)
            return DND_OK;
        ent *cause = E(s, trigger_subject(who, trigger));
        if (cause != nullptr && on_other_plane(s, e, cause))
            return DND_OK;
        dnd_option opts[MAX_OFFERS + 1];
        action_src src[MAX_OFFERS];
        def_id spell_of[MAX_OFFERS] = {};
        u32 n = 0;
        action_src all[128];
        const u32 total = list_actions(s, e, all, countof(all));
        for (u32 i = 0; i < total && n < MAX_OFFERS; i++) {
            const action_def *a = db_action(s->db, all[i].action);
            bool again = false;
            for (u32 k = 0; k < n_used; k++)
                again |= used[k] == all[i].action;
            if (again || !trigger_matches(s, who, a, hid, all[i].via, all[i].item, trigger) ||
                !action_available(s, e, &all[i]))
                continue;
            opts[n] = (dnd_option){.label = db_id(s->db, all[i].action), .def = all[i].action};
            src[n++] = all[i];
        }
        def_id spells[256];
        const u32 n_spells = list_spells(s, e, spells, countof(spells));
        for (u32 i = 0; i < n_spells && n < MAX_OFFERS; i++) {
            const action_def *a = &db_spell(s->db, spells[i])->act;
            bool again = false;
            for (u32 k = 0; k < n_used; k++)
                again |= used[k] == spells[i];
            if (again || !trigger_matches(s, who, a, hid, 0, 0, trigger) || !spell_available(s, e, spells[i]))
                continue;
            opts[n] = (dnd_option){.label = db_id(s->db, spells[i]), .def = spells[i]};
            src[n] = (action_src){};
            spell_of[n++] = spells[i];
        }
        if (n == 0)
            return DND_OK;
        opts[n] = (dnd_option){.label = "decline"};
        const ent_id subject = trigger->atk != nullptr    ? (trigger->atk->attacker == who
                                                                 ? trigger->atk->target
                                                                 : trigger->atk->attacker)
                               : trigger->use != nullptr  ? trigger->use->actor
                               : trigger->mover != 0      ? trigger->mover
                               : trigger->dmg != nullptr  ? trigger->dmg->dealer
                               : trigger->test != nullptr ? trigger->test->roller
                                                          : 0;
        dnd_decision q = {.kind = DND_DECIDE_OPTION, .entity = who, .prompt = "react",
                          .subject = subject, .min = 1, .max = 1, .options = opts,
                          .option_count = n + 1, .def = n == 1 ? opts[0].def : 0};
        i64 pick = 0;
        u32 got = 0;
        TRY(ask(s, &q, &pick, 1, &got));
        if (pick < 0 || pick >= n)
            return DND_OK;
        used[n_used++] = opts[pick].def;
        const status st = trigger_use(s, who, spell_of[pick] != 0 ? (action_src){} : src[pick], spell_of[pick],
                                      trigger);
        if (is_refusal(st))
            note(s, who, "action_came_to_nothing", opts[pick].def, st);
        else
            TRY(st);
    }
}
