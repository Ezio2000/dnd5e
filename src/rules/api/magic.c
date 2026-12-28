// Script functions: resources, the action economy and spellcasting.
#include "rules/api/api.h"

// --- resources and the action economy ----------------------------------------------------------------------------------------------------------
FN(left)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? resource_left(c->s, e, (def_id)a[0]) : 0;
    return DND_OK;
}
FN(spend)
{
    ent *e = who(c, c->self);
    if (e == nullptr || resource_left(c->s, e, (def_id)a[0]) < a[1])
        return DND_OK;
    *ret = true;
    return resource_change(c->s, e, (def_id)a[0], -(i32)a[1]);
}
FN(regain)
{
    ent *e = who(c, c->self);
    return e != nullptr ? resource_change(c->s, e, (def_id)a[0], (i32)a[1]) : DND_OK;
}
FN(regain_uses)
{
    return uses_add(c->s, c->self, usage_item(c->s, (def_id)a[0], c->item), (def_id)a[0], -(i32)a[1]);
}
FN(uses_left)
{
    ent *e = who(c, c->self);
    if (e != nullptr)
        *ret = i64_max(action_uses_max(c->s, e, (def_id)a[0], find_action(c->s, e, (def_id)a[0]).via) -
                           uses_spent(c->s, c->self, usage_item(c->s, (def_id)a[0], c->item), (def_id)a[0]),
                       0);
    return DND_OK;
}
FN(stored_levels_) { *ret = stored_levels(c->s, (item_id)a[0]); return DND_OK; }
FN(store_spell_)
{
    bool ok = false;
    TRY(store_spell(c->s, (item_id)a[0], (ent_id)a[1], (i32)a[2], &ok));
    *ret = ok;
    return DND_OK;
}
FN(cool_down_) // the action may have started a cooldown of its own already
{
    const def_id act = (def_id)a[0];
    i32 seconds = sat_i32(a[1]);
    if (seconds == 0 && db_action(c->s->db, act)->per == PER_COOLDOWN)
        TRY(num_eval(c, db_action(c->s->db, act)->uses, &seconds));
    return seconds == 0 ? DND_OK : cool_down(c->s, c->self, usage_item(c->s, act, c->item), act, seconds);
}
FN(highest_slot)
{
    ent *e = who(c, c->self);
    for (u32 lv = 1; e != nullptr && lv <= 9; lv++)
        if (slots_max(c->s, e, lv) > 0)
            *ret = lv;
    if (e != nullptr && pact_max(c->s, e) > 0)
        *ret = i64_max(*ret, pact_level(c->s, e));
    return DND_OK;
}
FN(slots_of)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? slots_left(c->s, e, (u32)a[0]) : 0;
    return DND_OK;
}
constexpr i64 PACT_SLOT = 16; // added to a slot level to mean a Pact Magic slot of that level

FN(lose_slot)
{
    ent *e = who(c, c->self);
    const bool pact = a[0] == 0 || a[0] > PACT_SLOT;
    if (e == nullptr || a[0] < 0 || a[0] > PACT_SLOT + 9 ||
        (pact ? pact_max(c->s, e) <= e->pact_used : slots_left(c->s, e, (u32)a[0]) <= 0))
        return DND_OK;
    *ret = true;
    const u32 turn = e->slot_turn;
    TRY(spend_slot(c->s, e, pact ? (u32)pact_level(c->s, e) : (u32)a[0], pact));
    e->slot_turn = turn; // not spent to cast a spell
    return DND_OK;
}
FN(gain_slot)
{
    ent *e = who(c, c->self);
    if (e != nullptr)
        regain_slot(c->s, e, (u32)a[0], (i32)a[1]);
    return DND_OK;
}
FN(pick_slot) // chooses a slot level the actor has: spent = 1 lists expended slots instead
{
    session *s = c->s;
    ent *e = who(c, c->self);
    static const char *const labels[] = {"", "slot_1", "slot_2", "slot_3", "slot_4", "slot_5",
                                         "slot_6", "slot_7", "slot_8", "slot_9"};
    dnd_option o[12];
    u32 n = 0;
    for (u32 lv = (u32)a[1]; e != nullptr && lv <= 9 && lv <= (u32)a[2]; lv++)
        if (a[0] != 0 ? e->slots_used[lv] > 0 : slots_left(s, e, lv) > 0)
            o[n++] = (dnd_option){.label = labels[lv], .value = lv};
    if (e != nullptr && a[0] == 0 && pact_max(s, e) > e->pact_used && pact_level(s, e) >= a[1] &&
        pact_level(s, e) <= a[2])
        o[n++] = (dnd_option){.label = "pact_slot", .value = PACT_SLOT + pact_level(s, e)};
    if (n == 0)
        return DND_OK;
    o[n] = (dnd_option){.label = "none"};
    u32 pick = 0;
    TRY(ask_option(s, c->self, "slot", cause_of(c), o, n + 1, &pick));
    *ret = o[pick].value;
    return DND_OK;
}
FN(action_surge)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        if (a[1] == 2)
            e->turn.extra_haste = true;
        else if (a[1] == 1)
            e->turn.extra_surge++;
        else
            e->turn.extra_any++;
    }
    return DND_OK;
}
FN(lose_action)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->turn.action_used = true;
        e->turn.extra_any = e->turn.extra_surge = 0;
        e->turn.extra_haste = false;
    }
    return DND_OK;
}
FN(take_extra_turns)
{
    ent *e = who(c, a[0]);
    if (e != nullptr && e->in_combat)
        e->extra_turns = (u8)iclamp((i32)a[1], 0, 20);
    return DND_OK;
}
FN(taking_extra_turn)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr && e->extra_turn;
    return DND_OK;
}
FN(spare_reactions)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.spare_reactions = (u8)iclamp((i32)a[1], 0, 20);
    return DND_OK;
}
FN(lose_reaction)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.reaction_used = true;
    return DND_OK;
}
FN(refresh_reaction)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.reaction_used = false;
    return DND_OK;
}
FN(refresh_bonus)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.bonus_used = false;
    return DND_OK;
}
FN(acted) // has the creature used: 0 action, 1 Bonus Action, 2 Reaction, 3 cleave
{
    const ent *e = who(c, a[0]);
    if (e != nullptr)
        *ret = a[1] == 0 ? e->turn.action_used : a[1] == 1 ? e->turn.bonus_used
               : a[1] == 2 ? e->turn.reaction_used : e->turn.cleave_done;
    return DND_OK;
}
FN(mark_cleave)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->turn.cleave_done = true;
    return DND_OK;
}
FN(attacks_made)
{
    const ent *e = who(c, a[0]);
    *ret = e != nullptr ? e->turn.attacks_made : 0;
    return DND_OK;
}
FN(extra_attack)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->turn.attack_open = true;
        e->turn.attacks_left = (u8)(e->turn.attacks_left + a[1]);
    }
    return DND_OK;
}
FN(regain_legendary)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        e->legendary_left = (u8)(e->legendary_left + a[1]);
    return DND_OK;
}
FN(inspire)
{
    bool gained = false;
    TRY(give_inspiration(c->s, (ent_id)a[0], cause_of(c), &gained));
    *ret = gained;
    return DND_OK;
}

// --- spells ------------------------------------------------------------------------------------------------------------------------------------------
FN(cast)
{
    ent_id t = (ent_id)a[2];
    const point p = point_unpack(a[3]);
    const effect *f = eff_get(&c->s->w, c->eff);
    use_ctx parent = {.ability = NO_INDEX, .dc = f != nullptr ? f->dc : 0, .atk = f != nullptr ? f->atk : 0};
    use_ctx *u = own_use(c);
    // Reaction spells see the event that the action casting them responds to.
    const bool responds = db_def(c->s->db, (def_id)a[0])->kind == K_SPELL &&
                          db_spell(c->s->db, (def_id)a[0])->act.triggers.n > 0;
    const bool bare = a[4] != 0 || needs_no_components(u);
    const status able = may_cast(c->s, actor_of(c), (def_id)a[0], bare);
    // Whoever sets out to cast it had better free a hand first; what merely comes of something else goes on without.
    if (is_refusal(able) && (c->hook || u == nullptr || u->actor != actor_of(c) || u->trigger != nullptr)) {
        EMIT(c->s, SPELL_FAILED, spell_failed, cause_of(c), .who = actor_of(c), .spell = (def_id)a[0],
             .reason = c->s->err_key);
        return DND_OK;
    }
    TRY(able);
    rctx *seen = responds && u != nullptr ? u->trigger : nullptr;
    // An action that aims at nobody itself hands on the aim it was given.
    const dnd_command *q = t == 0 && a[3] == 0 && u != nullptr && u->act->tgt.kind == TGT_NONE ? u->cmd : nullptr;
    if (q != nullptr && (q->target != 0 || q->target_count > 0 || q->has_point || q->dir_x != 0 || q->dir_y != 0)) {
        const status st = cast_free(c->s, u, actor_of(c), (def_id)a[0], (i32)a[1], nullptr, 0, p, false, seen, q, bare);
        if (!is_refusal(st))
            return st;
    }
    return cast_free(c->s, u != nullptr ? u : &parent, actor_of(c), (def_id)a[0], (i32)a[1], &t, t != 0, p,
                     a[3] != 0, seen, nullptr, bare);
}
FN(learn)
{
    const caster_spec *k = nullptr;
    const ent *e = who(c, c->self);
    const effect *f = eff_get(&c->s->w, c->eff);
    if (e == nullptr)
        return DND_OK;
    if (f != nullptr)
        k = caster_spec_of(c->s, e, f->origin);
    return learn_spell(c->s, c->self, (def_id)a[0], k != nullptr ? f->origin : 0, KN_ALWAYS,
                       k != nullptr ? k->ability : NO_INDEX, PER_NONE);
}
// Metamagic and similar: change the spell being declared.
FN(scale_range)
{
    if (c->use->range != RANGE_UNLIMITED)
        c->use->range = c->use->range == 5 ? (i32)a[1] : sat_i32(c->use->range * a[0]);
    return DND_OK;
}
FN(add_range)
{
    if (c->use->range != RANGE_UNLIMITED)
        c->use->range = sat_i32(c->use->range + a[0]);
    return DND_OK;
}
FN(cast_from)
{
    if (who(c, a[0]) != nullptr)
        c->use->from = (ent_id)a[0];
    return DND_OK;
}
FN(scale_duration)
{
    if (c->use->seconds > 0)
        c->use->seconds = i64_min(c->use->seconds * a[0], a[1]);
    return DND_OK;
}
FN(as_bonus_action) { c->use->cost = COST_BONUS; return DND_OK; }
static bool this_turn(const session *s, u32 turn) { return s->w.hdr->combat.active && turn == s->w.hdr->turn_no; }
FN(may_quicken) // not after a spell of level 1+ on the same turn
{
    const ent *e = E(c->s, c->use->actor);
    *ret = c->use->cost == COST_ACTION && e != nullptr && !(e->in_combat && this_turn(c->s, e->spell_turn));
    return DND_OK;
}
FN(quicken) // ... and no spell of level 1+ after it
{
    ent *e = E(c->s, c->use->actor);
    c->use->cost = COST_BONUS;
    if (e != nullptr)
        e->quick_turn = c->s->w.hdr->turn_no;
    return DND_OK;
}
FN(as_action) { c->use->cost = COST_ACTION; return DND_OK; }
FN(pact_slots)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? pact_max(c->s, e) - e->pact_used : 0;
    return DND_OK;
}
FN(pact_slots_max)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? pact_max(c->s, e) : 0;
    return DND_OK;
}
FN(pact_slot_level)
{
    ent *e = who(c, c->self);
    *ret = e != nullptr ? pact_level(c->s, e) : 0;
    return DND_OK;
}
FN(without_components) // 0 all but costly materials, 1 only the material
{
    if (a[0] == 0)
        c->use->subtle = true;
    else
        c->use->no_material = true;
    return DND_OK;
}
FN(without_concentration) { c->use->concentration = false; return DND_OK; }
FN(more_targets)
{
    c->use->extra_targets += (i32)a[0];
    c->use->spread = (i32)a[1];
    return DND_OK;
}
FN(raise_slot) { c->use->slot = (u8)(c->use->slot + a[0]); return DND_OK; }
FN(swap_damage)
{
    const i64 *types;
    const u32 n = list_get(c->s, a[0], &types);
    for (u32 i = 0; i < n; i++)
        c->use->swap_mask |= bit64((u32)types[i] & 63);
    c->use->swap_to = (u8)a[1];
    return DND_OK;
}
FN(raise_dc) { c->use->dc += (i32)a[0]; return DND_OK; }
FN(set_duration) { c->use->seconds = a[0]; return DND_OK; }
FN(reroll_dice) // rolls the worst damage dice again; the new results stand
{
    dmg_ctx *d = c->dmg;
    u64 done[MAX_DMG] = {}; // dice already rerolled, the first 64 of every term
    for (i64 left = a[0]; left > 0; left--) {
        i32 best = 0, term = -1, die = -1;
        for (u32 i = 0; i < d->n; i++) {
            const i32 n = imin(dice_n(d->t[i].dice), 64), sides = dice_sides(d->t[i].dice);
            for (i32 k = 0; d->t[i].faces != nullptr && !(dice_flags(d->t[i].dice) & DF_MINUS) && k < n; k++) {
                const i32 gain = sides + 1 - 2 * d->t[i].faces[k]; // twice the expected improvement
                if (!(done[i] & bit64((u32)k)) && gain > best) {
                    best = gain;
                    term = (i32)i;
                    die = k;
                }
            }
        }
        if (term < 0)
            return DND_OK;
        dmg_roll *t = &d->t[term];
        i32 r = 0;
        TRY(roll_die(c->s, d->dealer, "damage", dice_sides(t->dice), &r));
        t->value += imax(r, t->min_die) - imax(t->faces[die], t->min_die);
        t->faces[die] = (u8)r;
        done[term] |= bit64((u32)die);
    }
    return DND_OK;
}
FN(damage_types)
{
    i64 types[MAX_DMG];
    u32 n = 0;
    for (u32 i = 0; i < c->dmg->n; i++) {
        bool dup = c->dmg->t[i].value <= 0;
        for (u32 k = 0; k < n; k++)
            dup |= types[k] == c->dmg->t[i].type;
        if (!dup)
            types[n++] = c->dmg->t[i].type;
    }
    return list_new(c->s, types, n, ret);
}
FN(protect)
{
    ent_id ids[256];
    use_ctx *u = !c->hook && c->use != nullptr && c->use->trigger != nullptr && c->use->trigger->use != nullptr
                     ? c->use->trigger->use // a Reaction shields from what it responds to
                     : c->use;
    const u32 n = u != nullptr ? ids_of(c, a[0], ids, countof(ids)) : 0;
    for (u32 i = 0; i < n; i++)
        for (u32 k = 0; k < u->n; k++)
            if (u->targets[k] == ids[i])
                u->protected_mask |= bit64(k);
    return DND_OK;
}
FN(bounce)
{
    const use_ctx *u = c->use != nullptr && c->use->trigger != nullptr ? c->use->trigger->use : c->use;
    return bounce_spell(c->s, u, c->self, (ent_id)a[0]);
}
FN(heighten) { c->use->heightened = (ent_id)a[0]; return DND_OK; }
FN(keep_slot)
{
    if (c->cancel != nullptr)
        *c->cancel = true;
    return DND_OK;
}
FN(release_readied) { return release_ready(c->s, c->self, nullptr, c); }

// --- table -------------------------------------------------------------------------------------
FN(concentrate)
{
    use_ctx *u = own_use(c);
    if (u == nullptr || u->cast != 0)
        return DND_OK;
    u->concentration = true;
    if (a[0] > 0)
        u->seconds = a[0];
    cast_id id;
    return cast_open(c->s, u, &id);
}

static const builtin TABLE[] = {
    // resources
    {"left", 0, "r:resource -> int", left, "Uses of a resource remaining."},
    {"spend", 0, "r:resource, n:int=1 -> bool", spend, "Spends a resource; false if there isn't enough."},
    {"regain", 0, "r:resource, n:int=1", regain, "Restores a resource."},
    {"regain_uses", 0, "a:action, n:int=1", regain_uses, "Restores uses of an action."},
    {"uses_left", 0, "a:action -> int", uses_left, "Uses of an action remaining."},
    {"cool_down", 0, "a:action, seconds:int=0", cool_down_, "The action can't be used again for a while: as long as after using it, unless told otherwise."},
    {"store_spell", 0, "i:item, by:ent, most:int -> bool", store_spell_,
     "A creature casts a spell of at most this level into an item; it is then cast from the `stored_spell` inside."},
    {"stored_levels", 0, "i:item -> int", stored_levels_, "Levels of the spells stored in an item."},
    {"highest_slot", 0, "-> int", highest_slot, "Level of the best spell slots the creature has, spent or not."},
    {"slots", 0, "level:int -> int", slots_of, "Spell slots of a level remaining."},
    {"lose_slot", 0, "level:int -> bool", lose_slot, "Expends a slot without casting."},
    {"gain_slot", 0, "level:int, n:int=1", gain_slot, "Restores or creates a slot; level 0 = Pact Magic."},
    {"pact_slots", 0, "-> int", pact_slots, "Unspent Pact Magic slots; lose_slot(0) spends one."},
    {"pact_slots_max", 0, "-> int", pact_slots_max, "Number of Pact Magic slots."},
    {"pact_slot_level", 0, "-> int", pact_slot_level, "Level of the Pact Magic slots."},
    {"pick_slot", 0, "spent:bool=0, lo:int=1, hi:int=9 -> int", pick_slot,
     "Chooses an available (or expended) slot; the level is the result modulo 16, 0 = none."},
    {"extra_action", 0, "t:ent, kind:int=0", action_surge, "Additional action: 0 any, 1 not Magic, 2 limited (Haste)."},
    {"lose_action", 0, "t:ent", lose_action, "The creature's action this turn is spent."},
    {"take_extra_turns", 0, "t:ent, n:int", take_extra_turns, "The creature takes this many turns in a row after the current one."},
    {"taking_extra_turn", 0, "t:ent -> bool", taking_extra_turn, "The current turn is such an extra turn."},
    {"spare_reactions", 0, "t:ent, n:int", spare_reactions, "Extra Reactions until its next turn, for Opportunity Attacks only."},
    {"lose_reaction", 0, "t:ent", lose_reaction, "The creature can't take Reactions until its next turn."},
    {"refresh_reaction", 0, "t:ent", refresh_reaction, "The creature regains its Reaction."},
    {"refresh_bonus_action", 0, "t:ent", refresh_bonus, "The creature regains its Bonus Action."},
    {"acted", 0, "t:ent, kind:int=0 -> bool", acted, "Used this turn: 0 action, 1 Bonus Action, 2 Reaction, 3 cleave."},
    {"mark_cleave", 0, "t:ent", mark_cleave, "Records the once-per-turn Cleave attack."},
    {"attacks_made", 0, "t:ent -> int", attacks_made, "Attack rolls made this turn."},
    {"extra_attack", 0, "t:ent, n:int=1", extra_attack, "More attacks within the current Attack action."},
    {"regain_legendary", 0, "t:ent, n:int=1", regain_legendary, "Restores legendary action uses."},
    {"inspire", 0, "t:ent -> bool", inspire, "Grants Heroic Inspiration."},
    // spells
    {"concentrate", 0, "seconds:int=0", concentrate,
     "The actor must maintain Concentration on what this action brings about."},
    {"cast", 0, "s:spell, level:int=0, t:ent=0, at:point=0, bare:bool=0", cast,
     "Casts a spell without a slot or Material components; bare = without any, as items do and stat blocks that say so."},
    {"learn", 0, "s:spell", learn, "Adds an always-prepared spell."},
    {"scale_range", CX_USE, "times:int, touch:int=30", scale_range, "Multiplies the spell's range."},
    {"add_range", CX_USE, "feet:int", add_range, "Extends the spell's range."},
    {"cast_from", CX_USE, "t:ent", cast_from, "The spell begins in that creature's space as if the caster were there."},
    {"scale_duration", CX_USE, "times:int, most:int", scale_duration, "Multiplies the spell's duration up to a limit."},
    {"as_bonus_action", CX_USE, "", as_bonus_action, "The spell is cast with a Bonus Action."},
    {"may_quicken", CX_USE, "-> bool", may_quicken,
     "The spell takes an action, and no spell of level 1+ was cast before it on this turn."},
    {"quicken", CX_USE, "", quicken, "The spell is cast with a Bonus Action, and none of level 1+ after it on this turn."},
    {"as_action", CX_USE, "", as_action, "The spell is cast with a Magic action."},
    {"without_components", CX_USE, "only_material:bool=0", without_components,
     "The spell needs no components other than costly ones, or just no material."},
    {"without_concentration", CX_USE, "", without_concentration, "The spell needs no Concentration."},
    {"more_targets", CX_USE, "n:int, within:int=0", more_targets, "The spell may target more creatures, all within some feet of the first."},
    {"raise_slot", CX_USE, "n:int", raise_slot, "The spell counts as a higher level."},
    {"swap_damage", CX_USE, "from:ints, to:damage", swap_damage, "Turns the listed damage types of the spell into another."},
    {"raise_dc", CX_USE, "n:int", raise_dc, "Raises the save DC of this spell or action."},
    {"set_duration", CX_USE, "seconds:int", set_duration, "Changes the spell's duration."},
    {"reroll_dice", CX_DMG, "n:int", reroll_dice, "Rerolls up to this many of the lowest damage dice."},
    {"damage_types", CX_DMG, "-> ints", damage_types, "The types in the damage at hand."},
    {"bounce", 0, "t:ent", bounce, "The spell one is responding to affects somebody else as well, usually its caster."},
    {"protect", 0, "t:ents", protect, "These targets succeed on their saves against the current spell and take no damage from it."},
    {"heighten", CX_USE, "t:ent", heighten, "This target has Disadvantage on its saves against the spell."},
    {"keep_slot", CX_USE, "", keep_slot, "The slot isn't expended."},
    {"release_readied", 0, "", release_readied, "Carries out the readied action."},
};
const builtin_table API_MAGIC = {TABLE, countof(TABLE)};
