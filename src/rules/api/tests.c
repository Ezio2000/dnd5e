// Script functions: D20 Tests, attacks, damage and healing.
#include "rules/api/api.h"

// --- saving throws and checks ----------------------------------------------------------------------------------------
static status save_one(rctx *c, i64 id, i64 ability, i64 dc, i64 adv, bool *ok, i32 *margin)
{
    if (kept_out(c, id)) { // the magic doesn't get through
        *ok = true;
        return DND_OK;
    }
    save_req r = {.who = (ent_id)id, .ability = (u32)ability, .dc = dc >= 0 ? (i32)dc : dc_in(c),
                  .source = dealer_of(c), .cause = cause_of(c), .magic = magic_now(c), .spell = spell_now(c),
                  .use = own_use(c), .against = c->against, .adv = (i32)adv,
                  .harmful = c->hook && c->harmful};
    const effect *f = eff_get(&c->s->w, c->eff);
    if (f != nullptr && c->hook && f->owner == r.who) // a save against the effect it already suffers from
        r.against |= conditions_of(c->s->db, f->def);
    TRY(saving_throw(c->s, &r, ok, margin));
    if (*ok && potent_cantrip(c)) {
        *ok = false; // the script goes on, but only half of the damage gets through
        r.use->glancing = r.who;
    }
    return DND_OK;
}
FN(against)
{
    *ret = (c->test->against >> db_index(c->s->db, (def_id)a[0])) & 1;
    return DND_OK;
}
FN(save)
{
    bool ok = false;
    TRY(save_one(c, a[0], a[1], a[2], a[3], &ok, nullptr));
    *ret = ok;
    return DND_OK;
}
FN(save_margin)
{
    bool ok = false;
    i32 margin = -100;
    TRY(save_one(c, a[0], a[1], a[2], 0, &ok, &margin));
    *ret = margin;
    return DND_OK;
}
FN(check)
{
    bool ok = false;
    TRY(ability_check(c->s, (ent_id)a[0], NO_INDEX, (u32)a[1], (def_id)a[5], (i32)a[2], (ent_id)a[4], cause_of(c),
                      (i32)a[3], &ok, nullptr));
    *ret = ok;
    return DND_OK;
}
FN(check_total)
{
    bool ok = false;
    i32 total = 0;
    TRY(ability_check(c->s, (ent_id)a[0], NO_INDEX, (u32)a[1], 0, 0, 0, cause_of(c), (i32)a[2], &ok, &total));
    *ret = total;
    return DND_OK;
}
FN(ability_check_)
{
    bool ok = false;
    TRY(ability_check(c->s, (ent_id)a[0], (u32)a[1], NO_INDEX, 0, (i32)a[2], 0, cause_of(c), (i32)a[3], &ok,
                      nullptr));
    *ret = ok;
    return DND_OK;
}
FN(tool_check)
{
    bool ok = false;
    TRY(ability_check(c->s, (ent_id)a[0], NO_INDEX, (u32)a[3], (def_id)a[1], (i32)a[2], 0, cause_of(c), 0, &ok,
                      nullptr));
    *ret = ok;
    return DND_OK;
}
FN(best_skill) // the better of two skills, as "Athletics or Acrobatics"
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    const u32 x = (u32)a[1], y = (u32)a[2];
    const u32 ax = DB_GET(c->s->db, skill, c->s->db->enum_def[K_SKILL][x])->ability;
    const u32 ay = DB_GET(c->s->db, skill, c->s->db->enum_def[K_SKILL][y])->ability;
    *ret = check_bonus(c->s, e, ax, x, 0, nullptr) >= check_bonus(c->s, e, ay, y, 0, nullptr) ? x : y;
    return DND_OK;
}
FN(passive)
{
    ent *e = who(c, a[0]);
    *ret = e != nullptr ? passive_score(c->s, e, (u32)a[1]) : 0;
    return DND_OK;
}
FN(best_save)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        *ret = save_bonus(c->s, e, (u32)a[1], nullptr) >= save_bonus(c->s, e, (u32)a[2], nullptr) ? a[1] : a[2];
    return DND_OK;
}

// --- attacks ---------------------------------------------------------------------------------------------------------
FN(spell_attack)
{
    use_ctx *u = c->use;
    session *s = c->s;
    if (u->attack != nullptr) { // close the previous attack of this spell
        atk_ctx *old = u->attack;
        u->attack = nullptr;
        TRY(attack_finish(s, old));
    }
    atk_ctx *k = arena_new(&s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    const attack_req r = {.attacker = u->actor, .target = (ent_id)a[0], .use = u, .spell_melee = a[1] != 0,
                          .adv = (i32)a[2]};
    TRY(attack_prepare(s, &r, k));
    u->attack = k;
    TRY(attack_roll(s, k));
    *ret = k->hit;
    if (!k->hit && !k->cancelled && potent_cantrip(c)) {
        u->glancing = k->target;
        *ret = true;
    }
    return DND_OK;
}
FN(was_crit) { *ret = c->use->attack != nullptr && c->use->attack->crit; return DND_OK; }
FN(rolled_doubles) { *ret = c->use->doubles; return DND_OK; }
static def_id default_attack(session *s, ent *e, bool melee)
{
    const monster_def *m = stat_block(s, e);
    for (u32 i = 0; m != nullptr && i < m->actions.n; i++) {
        const action_def *k = db_action(s->db, m->actions.p[i]);
        if (k->form != ATKF_NONE && k->cost == COST_ATTACK && (!melee || (k->form & ATKF_MELEE)) &&
            !lacks_weapon(s, e, m->actions.p[i]))
            return m->actions.p[i];
    }
    return 0;
}
// One weapon attack outside the Attack action: strike(attacker, target).
static attack_req strike_with(session *s, ent *e, i64 target, i64 with)
{
    attack_req r = {.attacker = e->h.id, .target = (ent_id)target, .as_reaction = true};
    if (stat_block(s, e) != nullptr) {
        r.action = default_attack(s, e, false);
    } else {
        r.item = with != 0 ? (item_id)with : equipped(s, e, SLOT_MAIN);
        if (r.item == 0)
            r.item = equipped(s, e, SLOT_BOTH);
    }
    return r;
}
FN(can_strike)
{
    ent *e = who(c, a[0]);
    if (e == nullptr || who(c, a[1]) == nullptr)
        return DND_OK;
    const attack_req r = strike_with(c->s, e, a[1], a[2]);
    atk_ctx *k = arena_new(&c->s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    *ret = attack_prepare(c->s, &r, k) == DND_OK;
    return DND_OK;
}
FN(strike)
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (e == nullptr || who(c, a[1]) == nullptr)
        return DND_OK;
    attack_req r = strike_with(s, e, a[1], a[2]);
    r.adv = (i32)a[3];
    r.no_ability_mod = a[4] != 0;
    r.flying = a[5] != 0;
    r.hurled = a[6] != 0;
    atk_ctx *k = arena_new(&s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    TRY(attack_prepare(s, &r, k));
    TRY(attack_resolve(s, k));
    *ret = k->hit;
    return DND_OK;
}
FN(unarmed_strike)
{
    session *s = c->s;
    const attack_req r = {.attacker = (ent_id)a[0], .target = (ent_id)a[1], .as_reaction = true};
    atk_ctx *k = arena_new(&s->tmp, atk_ctx);
    if (k == nullptr)
        return DND_E_NOMEM;
    if (who(c, a[0]) == nullptr || who(c, a[1]) == nullptr)
        return DND_OK;
    TRY(attack_prepare(s, &r, k));
    TRY(attack_resolve(s, k));
    *ret = k->hit;
    return DND_OK;
}
// Drinks a potion as part of something else; mixed with another it may work differently.
FN(drink)
{
    session *s = c->s;
    const ent_id me = actor_of(c);
    const item *i = item_get(&s->w, (item_id)a[0]);
    if (i == nullptr || i->owner != me || E(s, me) == nullptr)
        return DND_OK;
    const def_id def = i->def;
    const item_def *d = db_item(s->db, def);
    for (u32 k = 0; k < d->actions.n; k++) {
        const action_def *act = db_action(s->db, d->actions.p[k]);
        if (act->cost != COST_BONUS)
            continue; // oils and the like are applied, not drunk
        use_ctx u = {.actor = me, .action = d->actions.p[k], .act = act, .item = (item_id)a[0], .from_item = true,
                     .ability = act->cast_ability, .cost = COST_FREE, .readied = true, .potency = (u8)a[1],
                     .targets = {me}, .n = 1};
        const status st = perform(s, &u, nullptr);
        *ret = st == DND_OK;
        return is_refusal(st) ? DND_OK : st;
    }
    return DND_OK;
}
// A flask breaks over some creatures: what it does to somebody who drinks it, it does to each of them. The actor gives
// it to them, unless it is of no use to anybody but its drinker.
FN(splash)
{
    session *s = c->s;
    const ent_id me = actor_of(c);
    const item *i = item_get(&s->w, (item_id)a[0]);
    if (i == nullptr || i->owner != me)
        return DND_OK;
    const item_def *d = db_item(s->db, i->def);
    const i64 *list;
    ent_id wet[MAX_TARGETS];
    const u32 n = umin(list_get(s, a[1], &list), countof(wet));
    for (u32 k = 0; k < n; k++)
        wet[k] = (ent_id)list[k];
    for (u32 k = 0; k < d->actions.n && d->consumable && *ret == 0; k++) {
        const action_def *act = db_action(s->db, d->actions.p[k]);
        if (act->cost != COST_BONUS)
            continue;
        *ret = true;
        for (u32 j = 0; j < n; j++) {
            use_ctx u = {.actor = act->tgt.kind == TGT_CREATURE ? me : wet[j], .action = d->actions.p[k], .act = act,
                         .item = (item_id)a[0], .from_item = true, .spilled = true, .ability = act->cast_ability,
                         .cost = COST_FREE, .readied = true, .targets = {wet[j]}, .n = 1};
            const status st = E(s, wet[j]) != nullptr ? perform(s, &u, nullptr) : DND_OK;
            if (!is_refusal(st))
                TRY(st);
        }
    }
    return *ret != 0 ? take_item(s, (item_id)a[0], 1) : DND_OK;
}
// A stat block attack or ability used as part of something else (legendary actions).
FN(perform_action)
{
    // An action that aims at nobody itself hands the aim it was given on to what it is made of.
    const use_ctx *own = own_use(c);
    const dnd_command *aim = a[1] == 0 && own != nullptr && own->act->tgt.kind == TGT_NONE ? own->cmd : nullptr;
    bool done = false;
    TRY(perform_free(c->s, actor_of(c), (def_id)a[0], (ent_id)a[1], aim, &done));
    *ret = done;
    return DND_OK;
}

// --- damage and healing ----------------------------------------------------------------------------------------------
static bool shows_doubles(const dmg_ctx *d)
{
    u32 seen[256] = {};
    for (u32 i = 0; i < d->n; i++)
        for (i32 k = 0; d->t[i].faces != nullptr && k < imin(dice_n(d->t[i].dice), 200); k++)
            if (seen[d->t[i].faces[k]]++ > 0)
                return true;
    return false;
}
static status start_damage(rctx *c, i64 list, dmg_ctx *d, atk_ctx *atk)
{
    const i64 *items;
    const u32 n = list_get(c->s, list, &items);
    *d = (dmg_ctx){.dealer = dealer_of(c), .cause = cause_of(c), .magic = magic_now(c), .spell = spell_now(c),
                   .atk = atk, .crit = atk != nullptr && atk->crit};
    for (u32 i = 0; i < n; i++)
        dmg_add(d, items[i], DICE_UNTYPED, d->cause);
    return DND_OK;
}
FN(damage)
{
    use_ctx *u = own_use(c);
    const ent_id target = aim(c, a[0]);
    if (kept_out(c, target))
        return DND_OK;
    // Damage to the creature just hit belongs to that attack: it crits and carries riders with it.
    atk_ctx *atk = u != nullptr && u->attack != nullptr && u->attack->target == target &&
                           (u->attack->hit || a[2] != 0) && !u->attack->dmg.rolled
                       ? u->attack
                       : nullptr;
    dmg_ctx d;
    TRY(start_damage(c, a[1], &d, atk));
    d.target = target;
    if (atk != nullptr && atk->hit) {
        if (atk->dmg_type == NO_INDEX && d.n > 0)
            atk->dmg_type = d.t[0].type;
        const u32 extra = atk->dmg.n; // riders collected while the attack was rolled
        for (u32 i = 0; i < extra && d.n < MAX_DMG; i++) {
            d.t[d.n] = atk->dmg.t[i];
            if (d.t[d.n].type == NO_INDEX)
                d.t[d.n].type = atk->dmg_type;
            d.n++;
        }
        atk->dmg.rolled = true;
    }
    TRY(dmg_roll_all(c->s, &d, u));
    if (u != nullptr)
        u->doubles = shows_doubles(&d);
    TRY(dmg_apply(c->s, &d, target, 1, glances_off(c, target) ? 2 : 1, u));
    *ret = d.dealt;
    return DND_OK;
}
FN(damage_all)
{
    ent_id ids[256];
    const u32 n = ids_of(c, a[0], ids, countof(ids));
    dmg_ctx d;
    TRY(start_damage(c, a[1], &d, nullptr));
    TRY(dmg_roll_all(c->s, &d, own_use(c)));
    for (u32 i = 0; i < n; i++) {
        if (kept_out(c, ids[i]))
            continue;
        TRY(dmg_apply(c->s, &d, ids[i], 1, 1, own_use(c)));
        *ret += d.dealt;
    }
    return DND_OK;
}
// Rolls damage once, then every target saves. half_on_success distinguishes the two common shapes.
static status save_damage(rctx *c, const i64 *a, bool half_on_success, i64 *ret)
{
    session *s = c->s;
    ent_id ids[256], failed[256] = {};
    const u32 n = ids_of(c, a[0], ids, countof(ids));
    const i64 *worse; // creatures with Disadvantage on the save
    const u32 n_worse = list_get(s, a[4], &worse);
    u32 k = 0;
    if (n == 0)
        return give_ids(c, failed, 0, ret);
    dmg_ctx d;
    TRY(start_damage(c, a[2], &d, nullptr));
    TRY(dmg_roll_all(s, &d, own_use(c)));
    use_ctx *u = own_use(c);
    for (u32 i = 0; i < n; i++) {
        ent *e = E(s, ids[i]);
        if (e == nullptr || e->dead || kept_out(c, ids[i]))
            continue;
        bool ok = false;
        i64 adv = 0;
        for (u32 w = 0; w < n_worse; w++)
            adv -= worse[w] == ids[i];
        TRY(save_one(c, ids[i], a[1], a[3], adv, &ok, nullptr));
        e = E(s, ids[i]);
        if (e == nullptr)
            continue;
        if (!ok)
            failed[k++] = ids[i];
        bool spared = false; // Careful Spell: no damage where others take half
        for (u32 t = 0; u != nullptr && t < u->n; t++)
            spared |= u->targets[t] == ids[i] && (u->protected_mask & bit64(t));
        const bool evades = a[1] == 1 && half_on_success && has_flag(s, e, FL_EVASION) &&
                            !has_flag(s, e, FL_CANT_ACT);
        i32 num = 1, den = 1;
        if (ok) {
            if (!half_on_success || evades || spared)
                continue;
            den = 2;
        } else if (evades) {
            den = 2;
        }
        if (!ok && glances_off(c, ids[i])) {
            den *= 2;
            k--; // avoided it after all
        }
        TRY(dmg_apply(s, &d, ids[i], num, den, u));
    }
    return give_ids(c, failed, k, ret);
}
FN(save_half) { return save_damage(c, a, true, ret); }
FN(save_negates) { return save_damage(c, a, false, ret); }
FN(heal_)
{
    session *s = c->s;
    ent *e = who(c, dealer_of(c)), *t = who(c, a[0]);
    dice_t d = a[1];
    if (t == nullptr || kept_out(c, a[0]))
        return DND_OK;
    if ((e != nullptr && has_flag(s, e, FL_MAX_HEAL)) || has_flag(s, t, FL_HEALED_MAX))
        d = dice_with_flags(d, DF_MAX);
    i32 n = 0, got = 0;
    TRY(roll_dice(s, dealer_of(c), "healing", d, &n));
    const use_ctx *u = own_use(c);
    n = (i32)potent(u, n);
    if (u != nullptr && u->potency == POTENCY_LASTING) { // more Hit Points for good
        const apply_args k = {.def = db_find(s->db, K_EFFECT, "lasting_vigor"), .source = (ent_id)a[0],
                              .vars = {n}, .n_vars = 1, .no_cast = true};
        TRY(k.def != 0 ? eff_apply(s, (ent_id)a[0], &k, nullptr) : DND_OK);
    }
    TRY(heal_with(s, (heal_ctx){.target = (ent_id)a[0], .healer = dealer_of(c), .amount = n, .cause = cause_of(c),
                                .magic = magic_now(c), .spell = spell_now(c),
                                .slot = u != nullptr ? u->slot_spent : 0}, &got));
    *ret = got;
    return DND_OK;
}
FN(set_hp_)
{
    ent *e = who(c, a[0]);
    if (e == nullptr || e->dead)
        return DND_OK;
    if (a[1] > e->hp)
        return heal(c->s, (ent_id)a[0], dealer_of(c), (i32)a[1] - e->hp, cause_of(c), magic_now(c), nullptr);
    set_hp(c->s, e, (i32)i64_max(a[1], 0));
    return DND_OK;
}
FN(temp_hp)
{
    i32 n = 0;
    TRY(roll_dice(c->s, dealer_of(c), "temporary_hit_points", a[1], &n));
    return give_temp_hp(c->s, (ent_id)a[0], (i32)potent(own_use(c), n), cause_of(c));
}
FN(clear_temp_hp)
{
    ent *e = who(c, a[0]);
    if (e != nullptr)
        set_temp_hp(c->s, e, 0);
    return DND_OK;
}
FN(drain_max_hp) { return lower_max_hp(c->s, (ent_id)a[0], (i32)a[1]); }
FN(restore_max_hp)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->hp_reduced = a[1] > 0 ? imax(e->hp_reduced - (i32)a[1], 0) : 0;
        mark_dirty(c->s, e);
    }
    return DND_OK;
}
static bool saved_by_ward(rctx *c, i64 id, status *st) // Death Ward stops effects that simply kill
{
    ent *e = who(c, id);
    const str_id tag = str_find(&c->s->db->strings, SV("death_ward"));
    *st = DND_OK;
    effect *f;
    def_id def;
    for (eff_iter it = e != nullptr ? eff_begin(c->s, e) : (eff_iter){.s = c->s};
         tag != 0 && eff_next(&it, &f, &def) != nullptr;)
        if (db_has_tag(c->s->db, def, tag)) {
            *st = eff_remove(c->s, f->h.id);
            return true;
        }
    return false;
}
FN(lose_hp_) { return lose_hp(c->s, (ent_id)a[0], (i32)a[1], cause_of(c)); }
FN(kill)
{
    status st = DND_OK;
    if (kept_out(c, a[0]) || saved_by_ward(c, a[0], &st))
        return st;
    return kill_entity(c->s, (ent_id)a[0], dealer_of(c), cause_of(c));
}
FN(destroy) { return destroy_body(c->s, (ent_id)a[0], dealer_of(c), cause_of(c)); }
FN(revive)
{
    session *s = c->s;
    ent *e = who(c, a[0]);
    if (e == nullptr || !e->dead || (e->no_body && a[2] != 0) || has_tagged_effect(s, e, "beyond_revival"))
        return DND_OK;
    if (e->no_body) { // a new body appears next to the caster
        const ent *by = who(c, dealer_of(c));
        e->no_body = false;
        TRY(relocate(s, (ent_id)a[0], by != nullptr ? nearest_free(s, e, by->pos) : (point){.map = MAP_ELSEWHERE},
                     true));
    }
    TRY(revive_entity(s, (ent_id)a[0], (i32)a[1]));
    e = who(c, a[0]);
    *ret = e != nullptr && !e->dead;
    return DND_OK;
}
FN(preserve) // stops (or resumes) the clock that limits raising the dead
{
    ent *e = who(c, a[0]);
    const i64 now = c->s->w.hdr->time;
    if (e == nullptr || !e->dead)
        return DND_OK;
    if (a[1] != 0 && e->preserved_at == 0) {
        e->preserved_at = now;
    } else if (a[1] == 0 && e->preserved_at != 0) {
        e->died_at += now - e->preserved_at;
        e->preserved_at = 0;
    }
    return DND_OK;
}
FN(nourish)
{
    ent *e = who(c, a[0]);
    if (e != nullptr) {
        e->food_today = (i16)imax(e->food_today, food_needed(c->s, e));
        if (a[1] != 0)
            e->water_today = (i16)imax(e->water_today, food_needed(c->s, e));
        e->hungry_days = 0;
    }
    return DND_OK;
}
FN(short_rest_for) { return rest_benefits(c->s, (ent_id)a[0]); }
FN(drop_held_) { return who(c, a[0]) != nullptr ? drop_held(c->s, (ent_id)a[0]) : DND_OK; }
FN(stabilize_) { return stabilize(c->s, (ent_id)a[0]); }
FN(exhaust) { return add_exhaustion(c->s, (ent_id)a[0], (i32)a[1], cause_of(c)); }

// --- changing the roll or damage in flight ---------------------------------------------------------------------------
FN(advantage) { c->test->adv++; return DND_OK; }
FN(disadvantage) { c->test->dis++; return DND_OK; }
FN(cancel_disadvantage) { c->test->no_dis = true; return DND_OK; }
FN(cancel_advantage) { c->test->no_adv = true; return DND_OK; }
FN(bonus)
{
    i32 n = 0;
    TRY(roll_dice(c->s, c->self, "bonus", a[0], &n));
    test_term(c->test, cause_of(c), nullptr, n, dice_signed(a[0]), dice_sides(a[0]));
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    *ret = n;
    return DND_OK;
}
FN(reroll)
{
    TRY(reroll_d20(c->s, c->test, a[0] != 0));
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    return DND_OK;
}
FN(set_d20)
{
    c->test->d20 = (i32)a[0];
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    return DND_OK;
}
FN(set_target_number)
{
    c->test->dc = (i32)a[0];
    if (c->test->rolled)
        settle_outcome(c->test, c->atk);
    return DND_OK;
}
FN(succeed)
{
    c->test->forced = c->test->success = true;
    if (c->atk != nullptr)
        c->atk->hit = true;
    if (!c->test->rolled)
        c->test->auto_succeed = true;
    return DND_OK;
}
FN(fail)
{
    c->test->forced = true;
    c->test->success = false;
    if (!c->test->rolled)
        c->test->auto_fail = true;
    return DND_OK;
}
FN(crit) { c->atk->crit = c->atk->hit = true; return DND_OK; }
FN(cancel_crit) { c->atk->crit = false; return DND_OK; }
FN(destroy_ammunition) { c->atk->ammo_lost = true; return DND_OK; }
FN(plain_ammunition) { c->atk->ammo_plain = true; return DND_OK; }
FN(ignore_cover)
{
    if (c->atk != nullptr && c->atk->cover <= (u32)a[0])
        c->atk->cover = 0;
    return DND_OK;
}
FN(ignore_long_range)
{
    atk_ctx *k = c->atk;
    const ent *e = k != nullptr ? who(c, k->attacker) : nullptr;
    if (e != nullptr && !k->melee && k->distance > k->range && k->range_long > k->range &&
        !has_flag(c->s, who(c, k->attacker), FL_LONG_RANGED) && k->test.dis > 0)
        k->test.dis--;
    return DND_OK;
}
FN(redo_attack) // rolls a missed attack again (Seeking Spell)
{
    TRY(reroll_d20(c->s, c->test, false));
    c->test->total = c->test->d20 + c->test->bonus;
    c->atk->hit = c->test->d20 == 20 || (c->test->d20 != 1 && c->test->total >= c->atk->ac);
    c->atk->crit = c->atk->hit && c->test->d20 >= c->atk->crit_min;
    c->test->success = c->atk->hit;
    report_test(c->s, c->test, true);
    *ret = c->atk->hit;
    return DND_OK;
}
FN(add_damage)
{
    dmg_ctx *d = c->dmg != nullptr ? c->dmg : c->atk != nullptr ? &c->atk->dmg : nullptr;
    if (d == nullptr)
        return DND_OK;
    u32 type = dice_type(a[0]);
    if (type == DICE_UNTYPED)
        type = c->atk != nullptr && c->atk->dmg_type != NO_INDEX ? c->atk->dmg_type
               : d->n > 0                                       ? d->t[0].type
                                                                : NO_INDEX;
    dmg_add(d, a[0], type, cause_of(c));
    if (type == NO_INDEX)
        d->t[d->n - 1].type = NO_INDEX; // resolved when the spell names its damage
    return DND_OK;
}
FN(set_damage_type)
{
    if (c->atk == nullptr)
        return DND_OK;
    for (u32 i = 0; i < c->atk->dmg.n; i++)
        if (c->atk->dmg.t[i].type == c->atk->dmg_type)
            c->atk->dmg.t[i].type = (u8)a[0];
    c->atk->dmg_type = (u8)a[0];
    return DND_OK;
}
FN(use_mastery) // works with another mastery property for this attack
{
    c->atk->mastery = (u8)a[0];
    return DND_OK;
}
FN(min_die)
{
    for (u32 i = 0; i < c->dmg->n; i++)
        if (!a[1] || (dice_flags(c->dmg->t[i].dice) & DF_WEAPON))
            c->dmg->t[i].min_die = (i32)a[0];
    return DND_OK;
}
FN(maximize) { c->dmg->max_dice = true; return DND_OK; }
FN(reroll_damage) // rolls the weapon's damage dice again and keeps the better total
{
    for (u32 i = 0; i < c->dmg->n; i++) {
        dmg_roll *t = &c->dmg->t[i];
        if (a[0] != 0 && !(dice_flags(t->dice) & DF_WEAPON))
            continue;
        i32 v = 0;
        TRY(roll_dice(c->s, c->dmg->dealer, "damage", t->dice, &v));
        t->value = a[1] != 0 ? v : imax(t->value, v);
    }
    return DND_OK;
}
FN(reduce)
{
    dmg_ctx *d = c->dmg;
    if (d->applying) {
        d->reduction += (i32)a[0];
        return DND_OK;
    }
    i64 cut = a[0]; // straight off the roll, for every target
    for (u32 i = 0; i < d->n && cut > 0; i++) {
        const i64 part = i64_min(cut, imax(d->t[i].value, 0));
        d->t[i].value -= (i32)part;
        cut -= part;
    }
    return DND_OK;
}
FN(scale_damage)
{
    c->dmg->num *= (i32)a[0];
    c->dmg->den *= (i32)i64_max(a[1], 1);
    return DND_OK;
}
FN(negate) { c->dmg->negated = true; return DND_OK; }
FN(dealt_type) // amount of one damage type in the damage at hand
{
    *ret = c->dmg->applying ? c->dmg->faced[a[0] & 63] : c->dmg->by_type[a[0] & 63];
    for (u32 i = 0; !c->dmg->applying && *ret == 0 && i < c->dmg->n; i++)
        if (c->dmg->t[i].type == a[0])
            *ret = c->dmg->t[i].value;
    return DND_OK;
}
FN(taken_type) // ... and what got through Resistance and the like
{
    *ret = c->dmg->dealt > 0 ? c->dmg->by_type[a[0] & 63] : 0;
    return DND_OK;
}
FN(redirect_attack)
{
    if (who(c, a[0]) != nullptr)
        c->atk->redirected = (ent_id)a[0];
    return DND_OK;
}
FN(has_type)
{
    for (u32 i = 0; i < c->dmg->n; i++)
        *ret |= c->dmg->t[i].type == a[0];
    return DND_OK;
}
FN(survive)
{
    ent *e = who(c, c->dmg->target);
    if (e == nullptr)
        return DND_OK;
    e->hp = 0; // as the damage has been announced
    set_hp(c->s, e, (i32)i64_max(a[0], 1));
    c->dmg->prevented = true;
    note(c->s, e->h.id, "stays_standing", cause_of(c), e->hp);
    return DND_OK;
}
FN(cancel)
{
    if (c->cancel != nullptr)
        *c->cancel = true;
    use_ctx *u = c->use != nullptr && c->use->trigger != nullptr ? c->use->trigger->use : c->use;
    if (u != nullptr)
        u->wasted = a[0] != 0;
    return DND_OK;
}
FN(set_healing) { c->heal->amount = (i32)a[0]; return DND_OK; }

// --- table -----------------------------------------------------------------------------------------------------------
static const builtin TABLE[] = {
    // tests
    {"save", 0, "t:ent, a:ability, dc:int=-1, adv:int=0 -> bool", save,
     "Saving throw; true on success. DC defaults to the spell's or ability's; adv 1 = Advantage, -1 = Disadvantage."},
    {"save_margin", 0, "t:ent, a:ability, dc:int=-1 -> int", save_margin, "Saving throw; total minus DC."},
    {"against", CX_TEST, "condition:effect -> bool", against, "The save avoids or ends this condition."},
    {"check", 0, "t:ent, s:skill, dc:int, adv:int=0, against:ent=0, task:tag=0 -> bool", check,
     "Skill check; the task (climb, swim, ...) matters to some features."},
    {"check_total", 0, "t:ent, s:skill, adv:int=0 -> int", check_total, "Skill check without a DC."},
    {"ability_check", 0, "t:ent, a:ability, dc:int, adv:int=0 -> bool", ability_check_, "Plain ability check."},
    {"tool_check", 0, "t:ent, tool:itemdef, dc:int, s:skill=255 -> bool", tool_check,
     "Ability check with a tool; a skill that goes with it as well gives Advantage."},
    {"best_skill", 0, "t:ent, a:skill, b:skill -> skill", best_skill, "The better of two skills."},
    {"best_save", 0, "t:ent, a:ability, b:ability -> ability", best_save, "The better of two saves."},
    {"passive", 0, "t:ent, s:skill -> int", passive,
     "The passive score with a skill: 10 and whatever helps or hinders."},
    // attacks
    {"spell_attack", CX_USE, "t:ent, melee:bool=0, adv:int=0 -> bool", spell_attack,
     "Spell attack roll; damage() on the target then belongs to it."},
    {"was_crit", CX_USE, "-> bool", was_crit, "The latest spell attack was a Critical Hit."},
    {"rolled_doubles", CX_USE, "-> bool", rolled_doubles, "The latest damage roll showed a number more than once."},
    {"strike", 0, "who:ent, t:ent, with:item=0, adv:int=0, no_mod:bool=0, flying:bool=0, hurled:bool=0 -> bool",
     strike,
     "A full weapon attack outside the Attack action; a flying weapon strikes on its own at any distance, a "
     "hurled one is thrown even if it isn't made for that."},
    {"can_strike", 0, "who:ent, t:ent, with:item=0 -> bool", can_strike,
     "Whether strike() could be made: in range, not behind Total Cover..."},
    {"unarmed_strike", 0, "who:ent, t:ent -> bool", unarmed_strike, "A full Unarmed Strike."},
    {"drink", 0, "potion:item, potency:int=0 -> bool", drink,
     "The actor drinks a potion they carry; potency in halves (1 = half, 4 = twice the effect), 255 = for good."},
    {"splash", 0, "potion:item, on:ents -> bool", splash,
     "Breaks a potion of the actor over some creatures, who get what drinking it would do; false if it is no drink."},
    {"perform", 0, "a:action, t:ent=0 -> bool", perform_action,
     "Uses another action of the actor at no cost; false if it wasn't possible."},
    // damage and healing
    {"damage", 0, "t:ent, d:dmgs, always:bool=0 -> int", damage, "Deals damage; returns the amount taken."},
    {"damage_all", 0, "t:ents, d:dmgs -> int", damage_all, "Rolls once, damages everyone."},
    {"save_half", 0, "t:ents, a:ability, d:dmgs, dc:int=-1, worse:ents=0 -> ents", save_half,
     "Everyone saves: full damage or half. Returns those who failed; `worse` have Disadvantage."},
    {"save_negates", 0, "t:ents, a:ability, d:dmgs, dc:int=-1, worse:ents=0 -> ents", save_negates,
     "Everyone saves: full damage or none. Returns those who failed; `worse` have Disadvantage."},
    {"heal", 0, "t:ent, d:dice -> int", heal_, "Restores Hit Points."},
    {"set_hp", 0, "t:ent, n:int", set_hp_, "Sets current Hit Points."},
    {"temp_hp", 0, "t:ent, d:dice", temp_hp, "Grants Temporary Hit Points."},
    {"clear_temp_hp", 0, "t:ent", clear_temp_hp, "Removes Temporary Hit Points."},
    {"drain_max_hp", 0, "t:ent, n:int", drain_max_hp, "Lowers the Hit Point maximum until a Long Rest."},
    {"restore_max_hp", 0, "t:ent, n:int=0", restore_max_hp, "Undoes drain_max_hp (0 = entirely)."},
    {"lose_hp", 0, "t:ent, n:int", lose_hp_, "Hit Points lost without being damaged."},
    {"kill", 0, "t:ent", kill, "Kills outright."},
    {"destroy", 0, "t:ent", destroy, "Destroys an object, or kills a creature without leaving a body."},
    {"revive", 0, "t:ent, hp:int=1, needs_body:bool=1 -> bool", revive,
     "Returns a dead creature to life; false if it can't be."},
    {"preserve", 0, "t:ent, on:bool", preserve, "Halts or resumes the decay that limits raising the dead."},
    {"nourish", 0, "t:ent, drink:bool=0", nourish, "Provides a day's food (and water)."},
    {"short_rest_for", 0, "t:ent", short_rest_for, "The benefits of a Short Rest at once."},
    {"drop_held", 0, "t:ent", drop_held_, "The creature drops what it holds."},
    {"stabilize", 0, "t:ent", stabilize_, "Stabilizes a dying creature."},
    {"exhaust", 0, "t:ent, levels:int=1", exhaust, "Adds (or with a negative number removes) Exhaustion."},
    // in-flight changes
    {"advantage", CX_TEST, "", advantage, "Advantage on this roll."},
    {"disadvantage", CX_TEST, "", disadvantage, "Disadvantage on this roll."},
    {"cancel_disadvantage", CX_TEST, "", cancel_disadvantage, "Removes all Disadvantage."},
    {"cancel_advantage", CX_TEST, "", cancel_advantage, "Removes all Advantage."},
    {"bonus", CX_TEST, "d:dice -> int", bonus, "Adds a number or dice to this roll."},
    {"reroll", CX_TEST, "adv:bool=0", reroll, "Rolls the d20 again (with Advantage) and uses the new roll."},
    {"set_d20", CX_TEST, "n:int", set_d20, "Replaces the number on the d20."},
    {"set_target_number", CX_TEST, "n:int", set_target_number, "Replaces the number that has to be reached."},
    {"succeed", CX_TEST, "", succeed, "The test succeeds."},
    {"fail", CX_TEST, "", fail, "The test fails."},
    {"crit", CX_ATK, "", crit, "This hit is a Critical Hit."},
    {"cancel_crit", CX_ATK, "", cancel_crit, "This hit is an ordinary hit."},
    {"destroy_ammunition", CX_ATK, "", destroy_ammunition, "The piece of ammunition shot can't be recovered."},
    {"plain_ammunition", CX_ATK, "", plain_ammunition, "The piece of ammunition shot is no longer magical."},
    {"ignore_cover", CX_ATK, "most:int=2", ignore_cover,
     "In attack_declared: Half Cover (1) or up to Three-Quarters Cover (2) doesn't protect the target."},
    {"ignore_long_range", CX_ATK, "", ignore_long_range, "In attack_declared: no Disadvantage due to long range."},
    {"redirect_attack", CX_ATK, "t:ent", redirect_attack, "The attack just declared is made against another creature."},
    {"redo_attack", CX_ATK | CX_TEST, "-> bool", redo_attack, "Rerolls a missed attack; true if it now hits."},
    {"add_damage", CX_ATK, "d:dmg", add_damage, "Extra damage of this attack; untyped = the weapon's type."},
    {"set_damage_type", CX_ATK, "t:damage", set_damage_type, "Changes the weapon's damage type."},
    {"use_mastery", CX_ATK, "m:mastery", use_mastery, "Replaces the weapon's mastery property for this attack."},
    {"min_die", CX_DMG, "n:int, weapon:bool=1", min_die, "Treats lower damage dice as this number."},
    {"maximize", CX_DMG, "", maximize, "All damage dice show their maximum."},
    {"reroll_damage", CX_DMG, "weapon:bool=0, must_use:bool=0", reroll_damage,
     "Rolls damage again, keeping the better roll."},
    {"reduce", CX_DMG, "n:int", reduce, "Reduces this damage by a number."},
    {"scale_damage", CX_DMG, "num:int, den:int=1", scale_damage, "Multiplies this damage by a fraction."},
    {"negate", CX_DMG, "", negate, "This damage is not taken."},
    {"dealt_type", CX_DMG, "t:damage -> int", dealt_type, "Amount of one damage type."},
    {"taken_type", CX_DMG, "t:damage -> int", taken_type,
     "Amount of one damage type after Resistance and other reductions."},
    {"has_type", CX_DMG, "t:damage -> bool", has_type, "Includes a damage type."},
    {"survive", CX_DMG, "hp:int=1", survive, "Instead of dropping to 0, the creature has this many Hit Points."},
    {"cancel", 0, "wasted:bool=0", cancel,
     "Prevents the event: the spell is countered, the effect isn't applied, the fall is safe. A countered "
     "spell doesn't expend its slot unless what it cost is wasted."},
    {"set_healing", CX_HEAL, "n:int", set_healing, "Changes the Hit Points about to be restored."},
};
const builtin_table API_TESTS = {TABLE, countof(TABLE)};
