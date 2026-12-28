// Effect instances: applying, stacking, expiring and ending; concentration and spell instances.
#include "engine/session.h"

// --- expiry ----------------------------------------------------------------------------------------------------------
i64 until_pack(enum until_kind k, ent_id who) { return (i64)((u64)k << 56 | who); }

static void set_expiry(session *s, i64 until, i64 seconds, ent_id source, u8 *kind, u8 *skip,
                       ent_id *of, ent_id *anchor, i64 *expires)
{
    *kind = (u8)((u64)until >> 56);
    *of = (ent_id)(u64)until;
    // "Until the end of your next turn", said during your own turn, means the turn after this one.
    *skip = *kind == UNTIL_TURN_END && is_turn_of(s, *of);
    *expires = seconds > 0 ? s->w.hdr->time + seconds : NEVER;
    const ent_id turn = current_turn(s);
    *anchor = turn != 0 ? turn : source;
}

// --- spell instances -------------------------------------------------------------------------------------------------
status cast_open(session *s, use_ctx *u, cast_id *out)
{
    const cast_rec *open = u->cast != 0 ? cast_get(&s->w, u->cast) : nullptr;
    *out = 0;
    if (open != nullptr && open->ended)
        u->lapsed = true; // Concentration broke, or somebody dispelled it, while the spell was still taking effect
    if (u->lapsed)
        return DND_OK;
    if (open != nullptr) {
        *out = u->cast;
        return DND_OK;
    }
    NEW_ROW(s, TB_CAST, cast_rec, k);
    k->refs = u->opened = u->under_way;
    k->spell = u->spell;
    k->action = u->action;
    k->caster = u->actor;
    k->item = u->item;
    k->level = u->slot;
    k->ability = u->ability;
    k->dc = (i16)u->dc;
    k->atk = (i16)u->atk;
    k->mod = (i8)u->mod;
    k->concentration = u->concentration;
    k->ritual = u->ritual;
    k->ends = u->seconds > 0 ? s->w.hdr->time + u->seconds : NEVER;
    k->pos = u->point;
    u->cast = *out = k->h.id;
    if (u->concentration)
        TRY(start_concentration(s, u->actor, *out));
    return DND_OK;
}

// What somebody concentrates on: a spell or, for some monsters, an action.
static def_id sustained(const cast_rec *k) { return k->spell != 0 ? k->spell : k->action; }

status start_concentration(session *s, ent_id who, cast_id id)
{
    ent *e = E(s, who);
    if (e == nullptr || e->concentration == id)
        return DND_OK;
    TRY(end_concentration(s, who));
    e->concentration = id;
    const cast_rec *k = cast_get(&s->w, id);
    EMIT(s, CONCENTRATION, concentration, sustained(k), .who = who, .spell = sustained(k), .active = true);
    return DND_OK;
}

status end_concentration(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->concentration == 0)
        return DND_OK;
    const cast_id id = e->concentration;
    e->concentration = 0;
    const cast_rec *k = cast_get(&s->w, id);
    if (k == nullptr)
        return DND_OK;
    EMIT(s, CONCENTRATION, concentration, sustained(k), .who = who, .spell = sustained(k), .active = false);
    return cast_end(s, id);
}

status cast_end(session *s, cast_id id)
{
    cast_rec *k = cast_get(&s->w, id);
    if (k == nullptr)
        return DND_OK;
    k->ended = true;
    k->refs++; // keep the record alive while its consequences unwind
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->cast == id)
            TRY(eff_remove(s, f->h.id));
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->cast == id)
            TRY(zone_remove(s, z->h.id));
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (e->summon_cast == id)
            TRY(remove_entity(s, e->h.id));
    return cast_release(s, id);
}

// Keeps the record of a casting while a script that belongs to it runs: it may replace one effect by another.
void cast_hold(session *s, cast_id id)
{
    cast_rec *k = cast_get(&s->w, id);
    if (k != nullptr)
        k->refs++;
}

bool cast_over(session *s, cast_id id)
{
    const cast_rec *k = cast_get(&s->w, id);
    return id != 0 && (k == nullptr || k->ended);
}

status cast_release(session *s, cast_id id)
{
    cast_rec *k = cast_get(&s->w, id);
    if (k == nullptr)
        return DND_OK;
    if (k->refs > 0)
        k->refs--;
    if (k->refs > 0)
        return DND_OK;
    ent *caster = E(s, k->caster);
    if (caster != nullptr && caster->concentration == id) {
        // Nothing is left to sustain.
        caster->concentration = 0;
        EMIT(s, CONCENTRATION, concentration, sustained(k), .who = k->caster, .spell = sustained(k), .active = false);
    }
    row_free(&s->w, TB_CAST, id);
    return DND_OK;
}

// --- lookup ----------------------------------------------------------------------------------------------------------
eff_id eff_find(session *s, const ent *e, def_id def, ent_id source)
{
    for (eff_id id = e->eff_first; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        if (f->def == def && (source == 0 || f->source == source) && !(f->state & (EFS_ENDING | EFS_OUTDONE)))
            return id;
        id = f->next;
    }
    return 0;
}

// --- several castings of one spell -----------------------------------------------------------------------------------
// "The effects of the same spell cast multiple times don't combine. Instead, the most potent effect applies while their
// durations overlap", or the most recent one. The others wait. Effects that do something when they begin or that end
// themselves can't: a later one replaces them. Two copies of one magic item get along in the same way.
static bool can_wait(const effect_def *d)
{
    const u32 begin = hook_id(EV_BEGIN, 0);
    return d->cat == CAT_EFFECT && !d->fleeting && !d->keep && !d->multi && d->max_stacks == 0 && d->grants.n == 0 &&
           !(d->hook_mask[begin / 64] & bit64(begin % 64));
}

// Does `f` stem from another casting, or from another copy of the item, than what is being applied?
static bool stems_from_another(const effect *f, const apply_args *a)
{
    if (a->state & EFS_ITEM)
        return (f->state & EFS_ITEM) && f->item != a->item;
    return a->use != nullptr && !a->no_cast && a->state == 0 && f->cast != 0 && f->cast != a->use->cast;
}

static eff_id own_instance(session *s, const ent *e, const apply_args *a)
{
    for (eff_id id = e->eff_first; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        if (f->def == a->def && !(f->state & EFS_ENDING) && !stems_from_another(f, a))
            return id;
        id = f->next;
    }
    return 0;
}

static eff_id active_rival(session *s, const ent *e, const apply_args *a, eff_id newcomer)
{
    for (eff_id id = e->eff_first; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        if (f->def == a->def && id != newcomer && !(f->state & (EFS_ENDING | EFS_OUTDONE)))
            return id;
        id = f->next;
    }
    return 0;
}

// The best of those that wait takes the place of the one that ended.
static void next_in_line(session *s, ent *e, def_id def)
{
    effect *best = nullptr;
    for (eff_id id = e->eff_first; id != 0;) {
        effect *f = eff_get(&s->w, id);
        if (f->def == def && (f->state & EFS_OUTDONE) && !(f->state & EFS_ENDING) &&
            (best == nullptr || f->level > best->level || (f->level == best->level && f->born > best->born)))
            best = f;
        id = f->next;
    }
    if (best == nullptr)
        return;
    best->state &= (u8)~EFS_OUTDONE;
    note(s, e->h.id, "applies_again", def, 0);
}

// --- consequences of changing conditions -----------------------------------------------------------------------------
static void report_conditions(session *s, ent *e)
{
    derive(s, e);
    const u64 now = e->d.conditions, changed = e->told_conditions ^ now;
    e->told_conditions = now;
    FOR_BITS(k, changed)
        EMIT(s, CONDITION, condition, 0, .who = e->h.id, .condition = s->db->conditions[k],
             .active = (now & bit64((u32)k)) != 0);
}

static status enforce_conditions(session *s, ent_id who, u64 before)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead)
        return DND_OK;
    derive(s, e);
    const u64 gained = e->d.conditions & ~before;
    if (has_flag(s, e, FL_CANT_ACT) || has_flag(s, e, FL_NO_CONCENTRATION))
        TRY(end_concentration(s, who));
    if (gained & bit64(db_index(s->db, s->db->wk.unconscious)))
        TRY(drop_held(s, who));
    if (gained != 0) {
        e = E(s, who);
        if (e->flying || e->climbing)
            TRY(settle(s, who));
        // A grappler that can't act lets go.
        if (has_flag(s, e, FL_CANT_ACT))
            FOR_ROWS(&s->w, TB_EFFECT, effect, f)
                if (f->source == who && f->owner != who && f->def == s->db->wk.grappled)
                    TRY(eff_remove(s, f->h.id));
        if (gained & bit64(db_index(s->db, s->db->wk.prone))) { // the rider holds on or is thrown off
            bool stays = false;
            if (e->mount != 0) {
                TRY(keep_saddle(s, who, false, &stays));
                return stays ? eff_remove_def(s, who, s->db->wk.prone, nullptr) : DND_OK;
            }
            if (e->rider != 0)
                TRY(keep_saddle(s, e->rider, false, &stays));
        }
    }
    return DND_OK;
}

// Some conditions come and go with circumstances: who stands where, who is conscious, what protects whom. So do wings
// and the grip on a wall.
status watch_conditions(session *s)
{
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        derive(s, e);
        const u64 before = e->told_conditions;
        const ent_id who = e->h.id;
        if (before != e->d.conditions) {
            report_conditions(s, e);
            TRY(enforce_conditions(s, who, before));
        }
        if ((e = E(s, who)) != nullptr && (e->flying || e->climbing))
            TRY(settle(s, who));
    }
    return DND_OK;
}

// --- applying --------------------------------------------------------------------------------------------------------
// A creature that has just grown needs a larger space: one that includes where it stood, if possible.
static status make_room(session *s, ent_id who, def_id cause)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE || e->carrier != 0 || e->mount != 0 ||
        can_stand(s, e, e->pos, false))
        return DND_OK;
    const point here = e->pos;
    point to = nearest_free(s, e, here);
    const enum grid_kind g = grid_of(&s->w, here.map);
    const i32 n = space_of(s, e);
    for (u32 i = space_size(g, n); i-- > 0;) {
        point p = space_with(g, here, n, i);
        if (g == GRID_FREE)
            p.z = usual_level(s, e, p);
        if (can_stand(s, e, p, false))
            to = p;
    }
    EMIT(s, PUSHED, pushed, cause, .who = who, .from = {here.x, here.y, here.z, here.map, 0},
         .to = {to.x, to.y, to.z, to.map, 0});
    return relocate(s, who, to, true);
}

static void link_effect(session *s, ent *e, effect *f)
{
    e->null_magic += flag_in(db_effect(s->db, f->def)->flags, FL_ANTIMAGIC);
    f->prev = e->eff_last;
    if (e->eff_last != 0)
        eff_get(&s->w, e->eff_last)->next = f->h.id;
    else
        e->eff_first = f->h.id;
    e->eff_last = f->h.id;
}

static void unlink_effect(session *s, ent *e, effect *f)
{
    e->null_magic -= flag_in(db_effect(s->db, f->def)->flags, FL_ANTIMAGIC);
    if (f->prev != 0)
        eff_get(&s->w, f->prev)->next = f->next;
    else
        e->eff_first = f->next;
    if (f->next != 0)
        eff_get(&s->w, f->next)->prev = f->prev;
    else
        e->eff_last = f->prev;
}

static i64 default_seconds(const effect_def *d, const apply_args *a)
{
    if (a->seconds > 0)
        return a->seconds;
    if (d->dur.kind == DUR_TIME)
        return d->dur.seconds;
    if (a->until != 0 || (a->state & EFS_PERMANENT) || d->dur.kind == DUR_DISPELLED)
        return 0;
    return a->use != nullptr ? a->use->seconds : 0;
}

status eff_apply(session *s, ent_id target, const apply_args *a, eff_id *out)
{
    eff_id ignored;
    if (out == nullptr)
        out = &ignored;
    *out = 0;
    ent *e = E(s, target);
    const effect_def *d = db_effect(s->db, a->def);
    const bool on_corpse = a->on_corpse || db_has_tag(s->db, a->def, str_find(&s->db->strings, SV("beyond_revival"))) ||
                           db_has_tag(s->db, a->def, str_find(&s->db->strings, SV("posthumous"))) ||
                           (a->use != nullptr && a->use->act != nullptr &&
                                            a->use->act->tgt.kind == TGT_CORPSE);
    if (e == nullptr || a->def == 0 ||
        (e->dead && !(a->state & EFS_PERMANENT) && !on_corpse))
        return DND_OK;
    derive(s, e);
    if (d->cat == CAT_CONDITION && (e->d.cond_immune & bit64(d->cond_index))) {
        note(s, target, "immune_to_condition", a->def, 0);
        return DND_OK;
    }
    if (d->lead != 0 && (e->d.cond_immune & bit64(d->lead - 1))) {
        note(s, target, "immune_to_condition", s->db->conditions[d->lead - 1], 0);
        return DND_OK;
    }
    if (flag_in(d->flags, FL_ETHEREAL) && !(a->state & (EFS_PERMANENT | EFS_ZONE))) { // planar travel can be barred
        bool ok = false;
        TRY(may_teleport(s, target, (point){.map = MAP_ELSEWHERE}, &ok));
        if (!ok) {
            note(s, target, "effect_prevented", a->def, 0);
            return DND_OK;
        }
    }
    const effect *by = a->by;
    const zone *bz = a->by_zone;
    const ent_id source = a->source != 0                    ? a->source
                          : a->use != nullptr               ? a->use->actor
                          : by != nullptr && by->source != 0 ? by->source
                          : bz != nullptr                   ? bz->source
                                                            : target;
    // Stacking.
    const bool per_source = d->cat == CAT_CONDITION || d->multi;
    eff_id old = d->multi && (a->state & (EFS_PERMANENT | EFS_ITEM)) ? 0
                                                                     : eff_find(s, e, a->def, per_source ? source : 0);
    if (can_wait(d))
        old = own_instance(s, e, a);
    if (d->multi && old != 0 && a->n_vars > 0) { // instances about different things coexist
        old = 0;
        for (eff_id id = e->eff_first; id != 0;) {
            const effect *f = eff_get(&s->w, id);
            if (f->def == a->def && f->source == source && f->vars[0] == a->vars[0] && !(f->state & EFS_ENDING))
                old = id;
            id = f->next;
        }
    }
    if (old != 0) {
        effect *f = eff_get(&s->w, old);
        if (d->max_stacks > 0) {
            f->stacks = (u8)imin(f->stacks + imax(a->stacks, 1), d->max_stacks);
            mark_dirty(s, e);
            EMIT(s, EFFECT_GAINED, effect_gained, 0, .who = target, .source = source,
                 .effect = a->def, .effect_id = (i32)old, .stacks = f->stacks);
            *out = old;
            return DND_OK;
        }
        const i32 level = a->level > 0 ? a->level : a->use != nullptr ? a->use->slot : 0;
        const bool lasting = d->cat == CAT_CONDITION && f->until == UNTIL_NONE && f->expires == NEVER &&
                             f->cast == 0 && f->parent == 0; // knocked prone while lying on the ground
        const cast_id same = a->no_cast ? 0 : a->use != nullptr ? a->use->cast : a->cast;
        const bool again = same != 0 && f->cast == same && a->until == 0 && a->seconds == 0 && f->until == UNTIL_NONE &&
                           !a->linked && a->parent == 0 && memcmp(f->vars, a->vars, a->n_vars * sizeof f->vars[0]) == 0;
        if (d->keep || lasting || again || (f->state & EFS_PERMANENT) || (f->level > level && a->use != nullptr)) {
            *out = old; // the more potent (or permanent) instance keeps applying
            return DND_OK;
        }
        TRY(eff_remove(s, old));
        e = E(s, target);
    }
    const u64 before = (derive(s, e), e->d.conditions);

    cast_id cast = 0;
    if (a->use != nullptr && !a->no_cast && !(a->state & EFS_PERMANENT) &&
        (a->use->seconds != 0 || a->use->concentration)) {
        TRY(cast_open(s, a->use, &cast));
        if (a->use->lapsed)
            return DND_OK;
        e = E(s, target);
    } else if (a->cast != 0 && !a->no_cast) {
        if (cast_over(s, a->cast))
            return DND_OK; // damage has just broken the Concentration, and the spell is over
        cast = a->cast;
    } else if (by != nullptr && !a->no_cast) {
        cast = by->cast;
    } else if (bz != nullptr && !a->no_cast) {
        cast = bz->cast;
    }
    NEW_ROW(s, TB_EFFECT, effect, f);
    f->born = ++s->w.hdr->births;
    f->since = s->w.hdr->time;
    f->def = a->def;
    f->owner = target;
    f->source = source;
    f->item = a->item != 0 ? a->item : a->use != nullptr ? a->use->item : by != nullptr ? by->item : 0;
    f->zone = bz != nullptr ? bz->h.id : 0;
    f->parent = a->parent != 0 ? a->parent : a->linked && by != nullptr ? by->h.id : 0;
    const effect *feature = a->use != nullptr ? eff_get(&s->w, a->use->via) : by; // whose class levels count
    f->origin = a->origin != 0 ? a->origin : feature != nullptr ? feature->origin : 0;
    f->state = a->state;
    f->stacks = (u8)imax(a->stacks, 1);
    f->level = (u8)(a->level > 0            ? a->level
                    : a->use != nullptr     ? a->use->slot
                    : by != nullptr         ? by->level
                    : bz != nullptr         ? bz->level
                                            : 0);
    f->dc = (i16)(a->dc > 0             ? a->dc
                  : a->use != nullptr   ? a->use->dc
                  : by != nullptr       ? by->dc
                  : bz != nullptr       ? bz->dc
                                        : 0);
    f->atk = (i16)(a->use != nullptr ? a->use->atk : by != nullptr ? by->atk : 0);
    if (d->magical || (a->use != nullptr && (a->use->spell != 0 || a->use->cast != 0 ||
                                             (a->use->act != nullptr && (a->use->act->flags & AF_MAGIC)))) ||
        (by != nullptr && (by->state & EFS_MAGICAL)) || (bz != nullptr && bz->cast != 0))
        f->state |= EFS_MAGICAL;
    if (cast != 0) {
        cast_rec *k = cast_get(&s->w, cast);
        if (k != nullptr) {
            f->cast = cast;
            k->refs++;
        }
    }
    set_expiry(s, a->until, default_seconds(d, a), source, &f->until, &f->until_skip, &f->until_ent,
               &f->anchor, &f->expires);
    if (f->cast != 0 && f->expires == NEVER && f->until == 0 && d->dur.kind != DUR_DISPELLED)
        f->expires = cast_get(&s->w, f->cast)->ends;
    link_effect(s, e, f);
    const eff_id id = f->h.id;

    // Variables: explicit arguments first, then initializers.
    rctx c = ctx_for_effect(s, f);
    c.use = a->use;
    const item *thing = (a->state & EFS_ITEM) ? item_get(&s->w, f->item) : nullptr;
    if (thing != nullptr && db_item(s->db, thing->def)->effect != a->def)
        thing = nullptr;
    if (thing != nullptr)
        f->once_rest_mask = thing->once_mask;
    for (u32 i = 0; i < d->n_vars; i++) {
        if (i < a->n_vars)
            f->vars[i] = a->vars[i];
        else if (thing != nullptr && thing->has_vars)
            f->vars[i] = thing->vars[i]; // items remember the state they are in
        else
            TRY(vm_run(&c, d->var_init[i], &f->vars[i]));
    }
    // Somebody may veto the effect before it takes hold.
    if (!(a->state & EFS_PERMANENT)) {
        bool cancel = false;
        fire_args fa = {.role = {target, source}, .ctx = {.s = s, .that = id, .cancel = &cancel,
                                                          .use = a->use}};
        TRY(fire(s, EV_APPLY, &fa));
        if (cancel) {
            f = eff_get(&s->w, id);
            e = E(s, target);
            if (f != nullptr) {
                unlink_effect(s, e, f);
                const cast_id kc = f->cast;
                row_free(&s->w, TB_EFFECT, id);
                TRY(cast_release(s, kc));
            }
            note(s, target, "effect_prevented", a->def, 0);
            return DND_OK;
        }
    }
    e = E(s, target);
    mark_dirty(s, e);
    f = eff_get(&s->w, id);
    effect *rival = can_wait(d) ? eff_get(&s->w, active_rival(s, e, a, id)) : nullptr;
    const bool waits = rival != nullptr && rival->level > f->level;
    if (rival != nullptr)
        (waits ? f : rival)->state |= EFS_OUTDONE;
    if (!(a->state & (EFS_PERMANENT | EFS_ITEM | EFS_ZONE)) && !d->secret)
        EMIT(s, EFFECT_GAINED, effect_gained, a->use != nullptr ? a->use->spell : 0, .who = target,
             .source = source, .effect = a->def, .effect_id = (i32)id,
             .seconds = f->expires == NEVER ? 0 : sat_i32(f->expires - s->w.hdr->time),
             .stacks = f->stacks);
    if (waits) {
        note(s, target, "outdone", a->def, rival->level);
        *out = id;
        return DND_OK;
    }
    report_conditions(s, e);
    for (u32 i = 0; i < d->grants.n; i++) {
        apply_args g = {.def = d->grants.p[i], .source = source, .parent = id, .origin = f->origin,
                        .state = a->state, .item = f->item, .no_cast = true};
        TRY(eff_apply(s, target, &g, nullptr));
        f = eff_get(&s->w, id);
        if (f == nullptr)
            return DND_OK;
    }
    TRY(run_effect_hooks(s, id, hook_id(EV_BEGIN, 0), &c));
    TRY(enforce_conditions(s, target, before));
    if (flag_in(d->flags, FL_ETHEREAL)) {
        TRY(check_grapples(s, target));
        TRY(zones_after_crossing(s, target));
    }
    if (d->stats.w[ST_SIZE / 64] & bit64((u32)ST_SIZE % 64))
        TRY(make_room(s, target, a->def));
    if (eff_get(&s->w, id) != nullptr && !(a->state & EFS_PERMANENT)) {
        fire_args fa = {.role = {target, source}, .ctx = {.s = s, .that = id}};
        TRY(fire(s, EV_GAINED, &fa));
    }
    *out = eff_get(&s->w, id) != nullptr ? id : 0;
    e = E(s, target);
    return e != nullptr ? clamp_hp(s, e) : DND_OK;
}

status grant_effect(session *s, ent_id who, def_id def, def_id origin, const i32 args[4], eff_id *out)
{
    const effect_def *d = db_effect(s->db, def);
    effect *have = eff_get(&s->w, eff_find(s, E(s, who), def, 0));
    if (have != nullptr && (have->state & EFS_PERMANENT)) { // gained again: features don't stack, picks do
        have->stacks += d->repeatable;
        if (out != nullptr)
            *out = have->h.id;
        return DND_OK;
    }
    apply_args a = {.def = def, .source = who, .origin = origin, .state = EFS_PERMANENT};
    for (u32 i = 0; i < d->n_params && i < 4 && args != nullptr; i++)
        a.vars[a.n_vars++] = args[i];
    return eff_apply(s, who, &a, out);
}

// The rules of the world that every creature is subject to.
status grant_innate(session *s, ent_id who)
{
    for (u32 i = 0; i < s->db->innate.len; i++)
        TRY(grant_effect(s, who, s->db->innate.data[i], 0, nullptr, nullptr));
    return DND_OK;
}

// --- ending ----------------------------------------------------------------------------------------------------------
// Back from the Ethereal Plane: out of an occupied space into the nearest free one, which some magic makes painful.
static status back_in_the_world(session *s, ent_id who, def_id from)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE || has_flag(s, e, FL_ETHEREAL) ||
        can_stand(s, e, e->pos, false))
        return DND_OK;
    const point here = e->pos, to = nearest_free(s, e, here);
    const i32 feet = point_distance(s, here, to);
    EMIT(s, TELEPORTED, teleported, from, .who = who, .from = {here.x, here.y, here.z, here.map, 0},
         .to = {to.x, to.y, to.z, to.map, 0});
    TRY(relocate(s, who, to, true));
    if (!db_has_tag(s->db, from, str_find(&s->db->strings, SV("painful_return"))))
        return DND_OK;
    return deal_simple(s, who, 0, dice_make(0, 1, 2 * feet), db_index(s->db, s->db->wk.force), from, false, nullptr);
}

status eff_remove(session *s, eff_id id)
{
    effect *f = eff_get(&s->w, id);
    if (f == nullptr || (f->state & EFS_ENDING))
        return DND_OK;
    f->state |= EFS_ENDING;
    const ent_id owner = f->owner, source = f->source;
    const def_id def = f->def;
    const bool quiet = (f->state & (EFS_PERMANENT | EFS_ITEM | EFS_ZONE)) != 0, waited = f->state & EFS_OUTDONE;
    ent *e = E(s, owner);
    if (e != nullptr) {
        rctx c = ctx_for_effect(s, f);
        if (!waited)
            TRY(run_effect_hooks(s, id, hook_id(EV_END, 0), &c));
        f = eff_get(&s->w, id);
        e = E(s, owner);
        if (f == nullptr || e == nullptr)
            return DND_OK;
        derive(s, e);
        const u64 before = e->d.conditions;
        item *thing = (f->state & EFS_ITEM) ? item_get(&s->w, f->item) : nullptr;
        if (thing != nullptr && db_item(s->db, thing->def)->effect == def) {
            memcpy(thing->vars, f->vars, sizeof thing->vars);
            thing->has_vars = db_effect(s->db, def)->n_vars > 0;
            thing->once_mask = f->once_rest_mask;
        }
        if (e->form_eff == id)
            TRY(assume_form(s, owner, 0, 0));
        e = E(s, owner);
        unlink_effect(s, e, f);
        mark_dirty(s, e);
        if (!waited)
            next_in_line(s, e, def);
        if (!quiet && !db_effect(s->db, def)->secret)
            EMIT(s, EFFECT_LOST, effect_lost, 0, .who = owner, .effect = def, .effect_id = (i32)id);
        // The row stays readable for `lost` listeners until the end of this function.
        report_conditions(s, e);
        if (!quiet && !waited) {
            fire_args fa = {.role = {owner, source}, .ctx = {.s = s, .that = id}};
            TRY(fire(s, EV_LOST, &fa));
        }
        TRY(enforce_conditions(s, owner, before)); // what had kept others at bay may be what is lost
        e = E(s, owner);
        if (e != nullptr) {
            TRY(clamp_hp(s, e));
            if (e->flying || def == s->db->wk.grappled) // let go in the air
                TRY(settle(s, owner));
            if (flag_in(db_effect(s->db, def)->flags, FL_ETHEREAL)) {
                TRY(back_in_the_world(s, owner, def));
                if (E(s, owner) != nullptr && !has_flag(s, E(s, owner), FL_ETHEREAL)) {
                    TRY(check_grapples(s, owner));
                    TRY(zones_after_crossing(s, owner));
                }
            }
        }
    }
    f = eff_get(&s->w, id);
    if (f == nullptr)
        return DND_OK;
    const cast_id cast = f->cast;
    row_free(&s->w, TB_EFFECT, id);
    FOR_ROWS(&s->w, TB_EFFECT, effect, child)
        if (child->parent == id)
            TRY(eff_remove(s, child->h.id));
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->parent == id)
            TRY(zone_remove(s, z->h.id));
    return cast_release(s, cast);
}

i32 dc_of_source(session *s, ent_id by)
{
    ent *e = E(s, by);
    if (e != nullptr && e->dc_fixed != 0)
        return e->dc_fixed;
    const u32 ability = e != nullptr ? spell_ability_of(s, e, 0) : NO_INDEX;
    return ability != NO_INDEX ? spell_dc_of(s, e, ability) : 10;
}

// A creature comes into contact with a poison, a contagion or the like.
status expose(session *s, ent_id who, def_id def, i32 level, i32 dc, ent_id by)
{
    const effect_def *d = db_effect(s->db, def);
    if (E(s, who) == nullptr || E(s, who)->dead)
        return DND_OK;
    if (by == 0)
        by = who;
    if (d->exposure.at == 0) {
        const apply_args a = {.def = def, .source = by, .dc = dc > 0 ? dc : dc_of_source(s, by), .no_cast = true};
        return eff_apply(s, who, &a, nullptr);
    }
    use_ctx u = {.actor = by, .action = def, .ability = NO_INDEX, .slot = (u8)iclamp(level, 0, 20), .dc = dc,
                 .n = 1, .targets = {who}};
    rctx c = ctx_for_entity(s, who);
    c.use = &u;
    return vm_run(&c, d->exposure, nullptr);
}

// Some effects resist being ended by anything but their own terms (Contagion).
static status lets_go(session *s, eff_id id, bool *ok)
{
    const effect *f = eff_get(&s->w, id);
    const str_id tag = str_find(&s->db->strings, SV("stubborn"));
    *ok = true;
    if (tag == 0 || !db_has_tag(s->db, f->def, tag))
        return DND_OK;
    return saving_throw(s, &(save_req){.who = f->owner, .ability = 2, .dc = f->dc, .source = f->source,
                                       .cause = f->def, .magic = true, .spell = f->cast != 0,
                                       .against = conditions_of(s->db, f->def)}, ok, nullptr);
}

status eff_remove_def(session *s, ent_id who, def_id def, bool *removed)
{
    if (removed != nullptr)
        *removed = false;
    const ent *e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    eff_id kept[8]; // effects that wouldn't let go
    u32 n_kept = 0;
    const str_id silent = str_find(&s->db->strings, SV("silent_poison")); // hasn't made itself felt yet
    // Restart after each removal: ending one effect may end others.
    for (;;) {
        e = E(s, who);
        eff_id found = 0;
        for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0 && found == 0;) {
            const effect *f = eff_get(&s->w, id);
            const effect_def *d = db_effect(s->db, f->def);
            const effect_def *w = db_effect(s->db, def);
            bool same = f->def == def || (w->cat == CAT_CONDITION && !(f->state & EFS_PERMANENT) &&
                                          (d->conditions & bit64(w->cond_index)) && d->cat != CAT_CONDITION) ||
                        (def == s->db->wk.poisoned && silent != 0 && db_has_tag(s->db, f->def, silent));
            for (u32 i = 0; i < n_kept; i++)
                same &= kept[i] != id;
            if (same && !(f->state & EFS_ENDING))
                found = id;
            id = f->next;
        }
        if (found == 0)
            return DND_OK;
        bool ok = true;
        TRY(lets_go(s, found, &ok));
        if (!ok) {
            if (n_kept == countof(kept))
                return DND_OK;
            kept[n_kept++] = found;
            continue;
        }
        if (removed != nullptr)
            *removed = true;
        TRY(eff_remove(s, found));
    }
}

status add_exhaustion(session *s, ent_id who, i32 levels, def_id cause)
{
    ent *e = E(s, who);
    const def_id def = s->db->wk.exhaustion;
    if (e == nullptr || levels == 0 || e->dead)
        return DND_OK;
    const eff_id id = eff_find(s, e, def, 0);
    if (levels < 0) {
        if (id == 0)
            return DND_OK;
        effect *f = eff_get(&s->w, id);
        const i32 left = imax(f->stacks + levels, has_tagged_effect(s, e, "keeps_exhaustion") ? 1 : 0);
        if (left == f->stacks)
            return DND_OK;
        if (left <= 0)
            return eff_remove(s, id);
        f->stacks = (u8)left;
        mark_dirty(s, e);
        EMIT(s, EFFECT_GAINED, effect_gained, cause, .who = who, .effect = def,
             .effect_id = (i32)id, .stacks = f->stacks);
        return DND_OK;
    }
    const apply_args a = {.def = def, .source = who, .stacks = levels, .no_cast = true};
    TRY(eff_apply(s, who, &a, nullptr));
    e = E(s, who);
    derive(s, e);
    return e->d.exhaustion >= db_effect(s->db, def)->max_stacks ? kill_entity(s, who, 0, def) : DND_OK;
}

// --- the passage of turns and time -----------------------------------------------------------------------------------
static bool turn_expired(session *s, u8 until, u8 *skip, ent_id until_ent, ent_id anchor, i64 expires,
                         ent_id who, bool start)
{
    if (until == UNTIL_THIS_TURN && !start)
        return true;
    if (until == UNTIL_TURN_START && start && until_ent == who)
        return true;
    if (until == UNTIL_TURN_END && !start && until_ent == who) {
        if (*skip == 0)
            return true;
        (*skip)--;
        return false;
    }
    return start && anchor == who && expires <= s->w.hdr->time;
}

// The time of an effect is up. A spell that `endures` needs no Concentration from now on and ends when it is dispelled.
static status time_is_up(session *s, effect *f)
{
    if (!db_effect(s->db, f->def)->endures)
        return eff_remove(s, f->h.id);
    f->expires = NEVER;
    f->until = UNTIL_NONE;
    cast_rec *k = cast_get(&s->w, f->cast);
    ent *caster = k != nullptr ? E(s, k->caster) : nullptr;
    if (caster == nullptr || caster->concentration != k->h.id)
        return DND_OK;
    k->concentration = false;
    caster->concentration = 0;
    EMIT(s, CONCENTRATION, concentration, sustained(k), .who = k->caster, .spell = sustained(k), .active = false);
    return DND_OK;
}

static status zone_time_is_up(session *s, zone *z)
{
    if (!db_zone(s->db, z->def)->endures) {
        const zone_id id = z->h.id;
        TRY(surface_fades(s, id));
        return zone_remove(s, id);
    }
    z->expires = NEVER; // from now on it just stands there
    z->until = UNTIL_NONE;
    const cast_id cast = z->cast;
    z->cast = 0;
    return cast_release(s, cast);
}

status eff_expire_turn(session *s, ent_id who, bool start)
{
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (turn_expired(s, f->until, &f->until_skip, f->until_ent, f->anchor, f->expires, who, start))
            TRY(time_is_up(s, f));
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (turn_expired(s, z->until, &z->until_skip, z->until_ent, z->anchor, z->expires, who, start))
            TRY(zone_time_is_up(s, z));
    return DND_OK;
}

static bool waits_for_turn(session *s, ent_id anchor)
{
    const ent *a = E(s, anchor);
    return s->w.hdr->combat.active && a != nullptr && a->in_combat && !a->dead;
}

status eff_expire_time(session *s)
{
    const i64 now = s->w.hdr->time;
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->expires <= now && !waits_for_turn(s, f->anchor))
            TRY(time_is_up(s, f));
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->expires <= now && !waits_for_turn(s, z->anchor))
            TRY(zone_time_is_up(s, z));
    if (s->w.hdr->combat.active)
        return DND_OK;
    // Outside combat nobody takes turns: what lasts until some turn is over as soon as time passes.
    FOR_ROWS(&s->w, TB_EFFECT, effect, g)
        if (g->until >= UNTIL_TURN_START && g->until <= UNTIL_THIS_TURN)
            TRY(eff_remove(s, g->h.id));
    FOR_ROWS(&s->w, TB_ZONE, zone, k)
        if (k->until >= UNTIL_TURN_START && k->until <= UNTIL_THIS_TURN) {
            const zone_id id = k->h.id;
            TRY(surface_fades(s, id));
            TRY(zone_remove(s, id));
        }
    return DND_OK;
}

status eff_expire_until(session *s, ent_id who, enum until_kind k)
{
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->until == k && (f->until_ent == who || (f->until_ent == 0 && f->owner == who)))
            TRY(eff_remove(s, f->h.id));
    return DND_OK;
}

status eff_saves(session *s, ent_id who, enum save_timing when)
{
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        const effect_def *d = db_effect(s->db, f->def);
        if (f->owner != who || !(d->save_when & when) || (f->state & (EFS_ENDING | EFS_OUTDONE)))
            continue;
        const eff_id id = f->h.id;
        rctx c = ctx_for_effect(s, f);
        i32 dc = f->dc;
        if (d->save_dc.at != 0) {
            i64 v = 0;
            TRY(vm_run(&c, d->save_dc, &v));
            dc = sat_i32(v);
        }
        // The creature picks its best option when several abilities qualify.
        ent *e = E(s, who);
        u32 best = NO_INDEX;
        FOR_BITS(a, d->save_abilities)
            if (best == NO_INDEX || save_bonus(s, e, (u32)a, nullptr) > save_bonus(s, e, best, nullptr))
                best = (u32)a;
        bool ok = false;
        const save_req r = {.who = who, .ability = best, .dc = dc, .source = f->source, .cause = f->def,
                            .magic = (f->state & EFS_MAGICAL) != 0, .spell = f->cast != 0,
                            .against = conditions_of(s->db, f->def)};
        TRY(saving_throw(s, &r, &ok, nullptr));
        f = eff_get(&s->w, id);
        if (ok && f != nullptr && ++f->saves_ok >= d->save_needed)
            TRY(eff_remove(s, id));
    }
    return DND_OK;
}
