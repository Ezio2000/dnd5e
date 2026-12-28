// Script functions: applying, ending and inspecting effects.
#include "rules/api/api.h"

// --- effects ---------------------------------------------------------------------------------------------------------
FN(apply)
{
    session *s = c->s;
    const ent_id target = aim(c, a[0]);
    if (glances_off(c, target) || kept_out(c, target))
        return DND_OK;
    const effect *f = eff_get(&s->w, c->eff);
    const zone *z = zone_get(&s->w, c->zone);
    use_ctx *u = own_use(c);
    const bool lasting = u != nullptr && u->potency == POTENCY_LASTING;
    const apply_args k = {.def = (def_id)a[1], .source = a[11] != 0 ? (ent_id)a[11] : dealer_of(c), .use = u,
                          .by = u == nullptr ? f : nullptr, .by_zone = u == nullptr && f == nullptr ? z : nullptr,
                          .seconds = lasting ? 100 * 365 * (i64)86'400 : potent(u, a[2]),
                          .until = lasting ? 0 : a[3], .dc = (i32)a[4], .level = (i32)a[5],
                          .stacks = (i32)a[6], .vars = {a[7]}, .n_vars = a[7] != 0, .no_cast = a[8] != 0,
                          .linked = a[9] != 0, .parent = (eff_id)a[10], .item = c->item,
                          .cast = u == nullptr ? c->cast : 0};
    eff_id id = 0;
    TRY(eff_apply(s, target, &k, &id));
    *ret = id;
    return DND_OK;
}
FN(expose_)
{
    return expose(c->s, (ent_id)a[0], (def_id)a[1], (i32)a[2], (i32)a[3], a[4] != 0 ? (ent_id)a[4] : dealer_of(c));
}
FN(remove)
{
    bool any = false;
    TRY(eff_remove_def(c->s, (ent_id)a[0], (def_id)a[1], &any));
    *ret = any;
    return DND_OK;
}
FN(remove_tagged) // ends every effect with a tag: "curse", "poison", "contagion"
{
    const str_id tag = (str_id)a[1];
    for (bool again = true; again;) {
        again = false;
        const ent *e = who(c, a[0]);
        for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0;) {
            const effect *f = eff_get(&c->s->w, id);
            if (db_has_tag(c->s->db, f->def, tag) && !(f->state & (EFS_PERMANENT | EFS_ENDING))) {
                TRY(eff_remove(c->s, id));
                *ret = again = true;
                break;
            }
            id = f->next;
        }
    }
    return DND_OK;
}
FN(end) { return c->eff != 0 ? eff_remove(c->s, c->eff) : zone_remove(c->s, c->zone); }
FN(end_effect) { return eff_remove(c->s, (eff_id)a[0]); }
FN(end_spell) // ends everything the current spell sustains
{
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    const cast_id k = f != nullptr ? f->cast : z != nullptr ? z->cast : 0;
    if (k != 0)
        return cast_end(c->s, k);
    return f != nullptr ? eff_remove(c->s, c->eff) : zone_remove(c->s, c->zone);
}
FN(drop_concentration) { return end_concentration(c->s, (ent_id)a[0]); }
FN(start_of) { *ret = until_pack(UNTIL_TURN_START, (ent_id)a[0]); return DND_OK; }
FN(end_of) { *ret = until_pack(UNTIL_TURN_END, (ent_id)a[0]); return DND_OK; }
FN(this_turn) { *ret = until_pack(UNTIL_THIS_TURN, 0); return DND_OK; }
FN(until_short_rest) { *ret = until_pack(UNTIL_SHORT_REST, 0); return DND_OK; }
FN(until_long_rest) { *ret = until_pack(UNTIL_LONG_REST, 0); return DND_OK; }
FN(until_dawn) { *ret = until_pack(UNTIL_DAWN, 0); return DND_OK; }
FN(set_var)
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr && a[1] >= 0 && a[1] < EFFECT_VARS)
        f->vars[a[1]] = a[2];
    return DND_OK;
}
FN(get_var)
{
    const effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr && a[1] >= 0 && a[1] < EFFECT_VARS)
        *ret = f->vars[a[1]];
    return DND_OK;
}
FN(extend) // new time limit for an effect: now + seconds
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr)
        f->expires = c->s->w.hdr->time + a[1];
    return DND_OK;
}
FN(until_end_of) // the effect now lasts until the end of the creature's next turn
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f != nullptr) {
        f->until = UNTIL_TURN_END;
        f->until_ent = (ent_id)a[1];
        f->until_skip = is_turn_of(c->s, f->until_ent);
    }
    return DND_OK;
}
FN(grapple)
{
    // Seizes a creature: escape DC and the reach within which it can be held; with `limbs` only so many at a time.
    if (a[4] > 0) {
        const ent_id by = a[3] != 0 ? (ent_id)a[3] : dealer_of(c);
        i64 busy = 0;
        FOR_ROWS(&c->s->w, TB_EFFECT, effect, f)
            busy += f->def == c->s->db->wk.grappled && f->source == by && f->owner != (ent_id)a[0];
        if (busy >= a[4])
            return DND_OK;
    }
    const apply_args k = {.def = c->s->db->wk.grappled, .source = a[3] != 0 ? (ent_id)a[3] : dealer_of(c),
                          .dc = (i32)a[1], .vars = {a[2]}, .n_vars = 1, .no_cast = true};
    eff_id id = 0;
    TRY(eff_apply(c->s, (ent_id)a[0], &k, &id));
    *ret = id;
    return DND_OK;
}
FN(remove_by_type) // ends what creatures of these types imposed
{
    const i64 *types;
    const u32 n = list_get(c->s, a[2], &types);
    const u64 want = conditions_of(c->s->db, (def_id)a[1]);
    for (bool again = true; again;) {
        again = false;
        const ent *e = who(c, a[0]);
        for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0 && !again;) {
            const effect *f = eff_get(&c->s->w, id);
            const ent *by = E(c->s, f->source);
            bool fits = false;
            for (u32 i = 0; i < n && by != nullptr; i++)
                fits |= types[i] == by->ctype;
            if (fits && !(f->state & (EFS_PERMANENT | EFS_ENDING)) && (conditions_of(c->s->db, f->def) & want)) {
                TRY(eff_remove(c->s, id));
                *ret = again = true;
                break;
            }
            id = f->next;
        }
    }
    return DND_OK;
}
FN(lose_stack)
{
    effect *f = eff_get(&c->s->w, (eff_id)a[0]);
    if (f == nullptr)
        return DND_OK;
    if (f->stacks <= 1)
        return eff_remove(c->s, (eff_id)a[0]);
    f->stacks--;
    ent *e = E(c->s, f->owner);
    mark_dirty(c->s, e);
    EMIT(c->s, EFFECT_GAINED, effect_gained, 0, .who = f->owner, .source = f->source, .effect = f->def,
         .effect_id = (i32)f->h.id, .stacks = f->stacks);
    return DND_OK;
}
// Whether Dispel Magic cast at `level` ends the spell: automatically up to its level, else by a check
// against 10 + the spell's level. Some spells resist.
static status dispel_check(rctx *c, const cast_rec *k, def_id def, i64 level, bool *ok)
{
    session *s = c->s;
    const str_id never = str_find(&s->db->strings, SV("undispellable"));
    const str_id ninth = str_find(&s->db->strings, SV("dispel_needs_level_9"));
    *ok = false;
    if ((never != 0 && db_has_tag(s->db, def, never)) || (ninth != 0 && level < 9 && db_has_tag(s->db, def, ninth)))
        return DND_OK;
    *ok = k->level <= level;
    if (*ok)
        return DND_OK;
    const use_ctx *u = own_use(c);
    const u32 ability = u != nullptr ? u->ability : NO_INDEX;
    return ability_check(s, dealer_of(c), ability, NO_INDEX, 0, 10 + k->level, 0, cause_of(c), 0, ok, nullptr);
}
FN(dispel) // ongoing spells on a creature or object
{
    session *s = c->s;
    const ent_id t = (ent_id)a[0];
    FOR_ROWS(&s->w, TB_CAST, cast_rec, k) {
        if (k->spell == 0)
            continue;
        def_id here = 0;
        const cast_id id = k->h.id;
        FOR_ROWS(&s->w, TB_EFFECT, effect, f)
            if (f->owner == t && f->cast == id)
                here = f->def;
        FOR_ROWS(&s->w, TB_ZONE, zone, z)
            if (z->cast == id && z->host == t && z->source != dealer_of(c))
                here = z->def;
        const ent *e = E(s, t);
        const bool summoned = e != nullptr && e->summon_cast == id;
        if (summoned)
            here = k->spell;
        if (here == 0)
            continue;
        bool ok = false;
        TRY(dispel_check(c, k, here, a[1], &ok));
        if (ok) {
            // Only the spell's grip on this target ends: of several summoned creatures one. A zone ends as a whole.
            *ret = true;
            if (summoned) {
                TRY(remove_entity(s, t));
                return DND_OK;
            }
            bool sustained = false;
            FOR_ROWS(&s->w, TB_EFFECT, effect, f)
                if (f->owner == t && f->cast == id) {
                    sustained = true;
                    TRY(eff_remove(s, f->h.id));
                }
            if (!sustained)
                TRY(cast_end(s, id));
        }
    }
    return DND_OK;
}
FN(dispel_at) // ... and on a place
{
    session *s = c->s;
    const point p = point_unpack(a[0]);
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const cast_rec *k = cast_get(&s->w, z->cast);
        const area_inst area = zone_area(s, z);
        if (k == nullptr || k->spell == 0 || !(area_has_cell(s, &area, p) || point_distance(s, z->pos, p) == 0))
            continue;
        bool ok = false;
        const cast_id id = z->cast;
        TRY(dispel_check(c, k, z->def, a[1], &ok));
        if (ok) {
            TRY(cast_end(s, id));
            *ret = true;
        }
    }
    return DND_OK;
}
FN(dispel_zone)
{
    const zone *z = zone_get(&c->s->w, (zone_id)a[0]);
    return z == nullptr ? DND_OK : z->cast != 0 ? cast_end(c->s, z->cast) : zone_remove(c->s, (zone_id)a[0]);
}
FN(hide)
{
    // Records the Stealth total that a searching creature has to beat.
    const apply_args k = {.def = c->s->db->wk.hidden, .source = (ent_id)a[0], .dc = (i32)a[1], .no_cast = true};
    return eff_apply(c->s, (ent_id)a[0], &k, nullptr);
}
// "The target is immune to this creature's Stench for 24 hours."
FN(immunize)
{
    const apply_args k = {.def = db_find(c->s->db, K_EFFECT, "seasoned"),
                          .source = a[3] != 0 ? (ent_id)a[3] : dealer_of(c),
                          .seconds = a[2], .vars = {a[1]}, .n_vars = 1, .no_cast = true, .on_corpse = true};
    return eff_apply(c->s, (ent_id)a[0], &k, nullptr);
}
FN(immunized)
{
    const ent *e = who(c, a[0]);
    const def_id def = db_find(c->s->db, K_EFFECT, "seasoned");
    for (eff_id id = e != nullptr ? e->eff_first : 0; id != 0;) {
        const effect *f = eff_get(&c->s->w, id);
        if (f->def == def && f->vars[0] == a[1] && f->source == (a[2] != 0 ? (ent_id)a[2] : dealer_of(c)))
            *ret = true;
        id = f->next;
    }
    return DND_OK;
}
FN(can_hide)
{
    // Heavily Obscured or behind substantial cover, and out of every enemy's sight.
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    *ret = true;
    if (has_tagged_effect(c->s, e, "hides_behind_creatures"))
        FOR_ROWS(&c->s->w, TB_ENT, ent, big)
            if (big->kind == ENT_CREATURE && !big->dead && size_of(c->s, big) > size_of(c->s, e) &&
                distance_ft(c->s, big, e) <= 5)
                return DND_OK;
    FOR_ROWS(&c->s->w, TB_ENT, ent, o)
        if (!o->dead && is_enemy(c->s, o, e) && same_map(o, e) && can_see(c->s, o, e) &&
            cover_between(c->s, o->pos, o->h.id, e) < 2)
            *ret = false;
    return DND_OK;
}

// --- table -----------------------------------------------------------------------------------------------------------
static const builtin TABLE[] = {
    // effects
    {"apply", 0,
     "t:ent, what:effect, dur:int=0, until:until=0, dc:int=0, level:int=0, stacks:int=0, var:var=0, "
     "free:bool=0, linked:bool=0, tied_to:eff=0, by:ent=0 -> eff",
     apply,
     "Applies an effect. Within a spell it shares the spell's duration, DC and Concentration unless free. "
     "It ends with the effect that applies it (linked) or with another one (tied_to). `by`: somebody else is "
     "its source, e.g. the creature one is charmed by."},
    {"expose", 0, "t:ent, what:effect, level:int=1, dc:int=0, by:ent=0", expose_,
     "Contact with a poison, contagion, curse or trap: runs its `exposure`, where `self` is the victim, `actor` "
     "whom it came from, `slot` the level and `dc` a DC other than the usual one."},
    {"remove", 0, "t:ent, what:effect -> bool", remove, "Ends an effect or condition."},
    {"remove_tagged", 0, "t:ent, tag:str -> bool", remove_tagged, "Ends all effects with a tag (curse, poison...)."},
    {"end", 0, "", end, "Ends this effect or zone."},
    {"end_effect", 0, "e:eff", end_effect, "Ends a specific effect."},
    {"end_spell", 0, "", end_spell, "Ends the spell behind this effect for everyone."},
    {"end_concentration", 0, "t:ent", drop_concentration, "Breaks a creature's Concentration."},
    {"start_of", 0, "t:ent -> until", start_of, "Until the start of the creature's next turn."},
    {"end_of", 0, "t:ent -> until", end_of, "Until the end of the creature's next turn."},
    {"this_turn", 0, "-> until", this_turn, "Until the end of the current turn."},
    {"until_short_rest", 0, "-> until", until_short_rest, "Until the next Short or Long Rest."},
    {"until_long_rest", 0, "-> until", until_long_rest, "Until the next Long Rest."},
    {"until_dawn", 0, "-> until", until_dawn, "Until the next dawn."},
    {"set_var", 0, "e:eff, slot:int, value:var", set_var, "Writes a variable of another effect."},
    {"get_var", 0, "e:eff, slot:int -> var", get_var, "Reads a variable of another effect."},
    {"extend", 0, "e:eff, seconds:int", extend, "New duration counted from now."},
    {"until_end_of", 0, "e:eff, t:ent", until_end_of, "The effect lasts until the end of the creature's next turn."},
    {"remove_by_type", 0, "t:ent, what:effect, types:ints -> bool", remove_by_type,
     "Ends a condition imposed by creatures of the listed types."},
    {"lose_stack", 0, "e:eff", lose_stack, "One level less of a stacking effect; it ends with the last one."},
    {"grapple", 0, "t:ent, dc:int, reach:int=5, by:ent=0, limbs:int=0 -> eff", grapple,
     "Seizes a creature, at most `limbs` of them at a time if given."},
    {"dispel", 0, "t:ent, level:int -> bool", dispel, "Dispel Magic on a creature."},
    {"dispel_at", 0, "p:point, level:int -> bool", dispel_at, "Dispel Magic on the spells that cover a point."},
    {"dispel_zone", 0, "z:zone", dispel_zone, "Ends the spell that made a zone."},
    {"immunize", 0, "t:ent, key:str, dur:int=86400, from:ent=0", immunize,
     "The creature can't be affected by this ability of the actor (or `from`) for a while (24 hours)."},
    {"immunized", 0, "t:ent, key:str, from:ent=0 -> bool", immunized,
     "It was made immune to that ability of the actor (or `from`)."},
    {"hide", 0, "t:ent, total:int", hide, "Hides with a Stealth total."},
    {"can_hide", 0, "t:ent -> bool", can_hide, "Circumstances allow hiding."},
};
const builtin_table API_EFFECTS = {TABLE, countof(TABLE)};
