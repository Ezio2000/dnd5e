// Damage, healing, dying and coming back.
#include "engine/session.h"

// --- building and rolling --------------------------------------------------------------------------------------------
static u8 main_type(const dmg_ctx *d)
{
    if (d->atk != nullptr && d->atk->dmg_type != NO_INDEX)
        return d->atk->dmg_type;
    return d->n > 0 ? d->t[0].type : 0;
}

void dmg_add(dmg_ctx *d, dice_t dice, u32 type, def_id from)
{
    if (type == DICE_UNTYPED)
        type = dice_type(dice) != DICE_UNTYPED ? dice_type(dice) : main_type(d);
    if (d->n < MAX_DMG)
        d->t[d->n++] = (dmg_roll){.dice = dice, .type = (u8)(type & 63), .from = from};
}

static status damage_modifiers(session *s, dmg_ctx *d, use_ctx *use, ent_id owner, u8 role)
{
    ent *e = E(s, owner);
    if (e == nullptr)
        return DND_OK;
    const atk_ctx *a = d->atk;
    const u64 have = a == nullptr ? 0
                                  : (a->melee ? 1u : 2u) | (a->weapon ? 4u : 0u) |
                                        (a->spell ? 8u : 0u) | (a->unarmed ? 16u : 0u);
    effect *f;
    def_id def;
    const effect_def *k;
    for (eff_iter it = eff_begin(s, e); (k = eff_next(&it, &f, &def)) != nullptr;) {
        for (u32 i = 0; i < k->mods.n; i++) {
            const modifier *m = &k->mods.p[i];
            if (m->stat != ST_DAMAGE || m->role != role || m->op != MOP_ADD ||
                (m->sel != UINT64_MAX && (m->sel & have) != m->sel))
                continue;
            rctx c = ctx_for_effect(s, f);
            c.dmg = d;
            c.atk = d->atk;
            c.use = use;
            if (!vm_test(&c, m->when))
                continue;
            i64 v = m->is_dice ? (i64)((u64)(u32)m->a | (u64)(u32)m->b << 32) : m->a;
            if (m->value.at != 0)
                TRY(vm_run(&c, m->value, &v));
            dmg_add(d, m->is_dice ? v : dice_make(0, 0, sat_i32(v)), DICE_UNTYPED, def);
        }
    }
    return DND_OK;
}

status dmg_roll_all(session *s, dmg_ctx *d, use_ctx *use)
{
    TRY(damage_modifiers(s, d, use, d->dealer, 0));
    TRY(damage_modifiers(s, d, use, d->target, 1));
    fire_args a = {.role = {d->dealer, d->target != d->dealer ? d->target : 0},
                   .ctx = {.s = s, .dmg = d, .atk = d->atk, .use = use}};
    TRY(fire(s, EV_DAMAGE_ROLL, &a));
    // "The GM determines whether you use the static number or the die expression" of a stat block.
    const ent *dealer = E(s, d->dealer);
    const bool listed = (d->atk != nullptr && d->atk->action != 0) || (use != nullptr && use->action != 0);
    const bool fixed = dealer != nullptr && dealer->monster != 0 && listed && option(s, "average_monster_damage") != 0;
    for (u32 i = 0; i < d->n; i++) {
        dmg_roll *t = &d->t[i];
        if (use != nullptr && (use->swap_mask & bit64(t->type)))
            t->type = use->swap_to;
        dice_t dice = t->dice;
        if (d->crit && !(dice_flags(dice) & (DF_NO_CRIT | DF_MINUS)))
            dice = dice_with_count(dice, dice_n(dice) * 2);
        const i32 n = imin(dice_n(dice), 200), sides = dice_sides(dice);
        i32 sum = dice_bonus(dice);
        if (n > 0 && ((dice_flags(dice) & DF_MAX) || d->max_dice)) {
            sum = dice_max(dice);
        } else if (n > 0 && fixed) {
            sum = dice_average(dice);
        } else if (n > 0) {
            t->faces = arena_array(&s->tmp, u8, (u32)n);
            if (t->faces == nullptr)
                return DND_E_NOMEM;
            TRY(roll_many(s, d->dealer, "damage", n, sides, t->faces));
            i32 faces = 0;
            for (i32 k = 0; k < n; k++)
                faces += imax(t->faces[k], t->min_die);
            sum = dice_sum(dice, faces);
        }
        t->dice = dice;
        t->value = dice_flags(dice) & DF_HALF ? floor_div(sum, 2) : sum;
    }
    d->rolled = true;
    TRY(fire(s, EV_DAMAGE_ROLLED, &a));
    return DND_OK;
}

// --- dropping to zero ------------------------------------------------------------------------------------------------
void set_hp(session *s, ent *e, i32 hp)
{
    if (e->hp == hp)
        return;
    e->hp = hp;
    mark_dirty(s, e);
    EMIT(s, HP_CHANGED, hp_changed, 0, .target = e->h.id, .hp = hp);
}

void set_temp_hp(session *s, ent *e, i32 n)
{
    if (e->temp_hp == n)
        return;
    e->temp_hp = n;
    EMIT(s, TEMP_HP, temp_hp, 0, .target = e->h.id, .amount = n);
}

static status drop_to_zero(session *s, dmg_ctx *d, ent_id target, i32 remainder)
{
    ent *e = E(s, target);
    d->overkill = remainder;
    d->prevented = false;
    fire_args z = {.role = {target, d->dealer != target ? d->dealer : 0},
                   .ctx = {.s = s, .dmg = d, .atk = d->atk}};
    TRY(fire(s, EV_ZERO_HP, &z));
    e = E(s, target);
    if (e == nullptr || e->dead || d->prevented)
        return DND_OK;
    if (d->atk != nullptr && d->atk->melee && e->kind == ENT_CREATURE && !d->knock_out &&
        (option(s, "ask_knock_out") != 0 || answered_beforehand(s, "knock_out")))
        TRY(ask_confirm(s, d->dealer, "knock_out", 0, target, &d->knock_out));
    if (d->knock_out && e->kind == ENT_CREATURE) {
        e->hp = 0;
        set_hp(s, e, 1);
        const apply_args a = {.def = s->db->wk.knocked_out, .source = d->dealer, .no_cast = true};
        return eff_apply(s, target, &a, nullptr);
    }
    e->hp = 0;
    mark_dirty(s, e);
    // monsters, or massive damage
    const bool dies = !e->pc || (remainder >= max_hp(s, e) && option(s, "massive_damage") != 0);
    if (dies)
        return kill_entity(s, target, d->dealer, d->cause);
    e->death_ok = e->death_fail = 0;
    e->stable = false;
    EMIT(s, DOWNED, downed, d->cause, .who = target);
    const apply_args a = {.def = s->db->wk.dying, .source = target, .no_cast = true};
    return eff_apply(s, target, &a, nullptr);
}

static status hurt_while_down(session *s, dmg_ctx *d, ent *e, i32 amount)
{
    if (amount >= max_hp(s, e))
        return kill_entity(s, e->h.id, d->dealer, d->cause);
    e->stable = false;
    e->stable_until = 0;
    e->death_fail = (u8)(e->death_fail + (d->crit ? 2 : 1));
    EMIT(s, DEATH_SAVES, death_saves, d->cause, .who = e->h.id, .successes = e->death_ok,
         .failures = e->death_fail);
    return e->death_fail >= 3 ? kill_entity(s, e->h.id, d->dealer, d->cause) : DND_OK;
}

// --- applying --------------------------------------------------------------------------------------------------------
static i32 flat_reduction(session *s, ent *e, u32 type)
{
    return stat_value(s, e, ST_REDUCE, type, 0, nullptr, nullptr);
}

static status suffer(session *s, dmg_ctx *d, ent_id target, i32 num_, i32 den_, use_ctx *use)
{
    ent *e = E(s, target);
    d->dealt = 0;
    d->target = target;
    if (e == nullptr || e->dead || shielded_from(s, d->dealer != 0 ? d->dealer : target, false, -1, e))
        return DND_OK;
    d->applying = true;
    // Step 1: the rolled amounts, halved for a successful save, plus every other adjustment.
    i32 rolled[64] = {};
    u64 types = 0;
    for (u32 i = 0; i < d->n; i++) {
        rolled[d->t[i].type] += d->t[i].value;
        types |= bit64(d->t[i].type);
    }
    // What is subtracted from the roll and exceeds one type of damage comes off the others.
    i32 debt = 0;
    FOR_BITS(t, types)
        debt += imax(-rolled[t], 0);
    FOR_BITS(t, types) {
        const i32 cut = iclamp(debt, 0, imax(rolled[t], 0));
        rolled[t] -= cut;
        debt -= cut;
    }
    const rctx how = {.s = s, .dmg = d, .atk = d->atk, .use = use};
    const u64 immune = damage_mask(s, e, ST_IMMUNE, &how);
    d->amount = 0;
    ent *smasher = e->kind == ENT_OBJECT ? E(s, d->dealer) : nullptr;
    if (smasher != nullptr && has_flag(s, smasher, FL_SIEGE))
        num_ *= 2; // siege monsters
    memset(d->faced, 0, sizeof d->faced);
    FOR_BITS(t, types) {
        d->by_type[t] = d->faced[t] = floor_div(imax(rolled[t], 0) * num_, den_);
        if (immune & bit64((u32)t))
            d->by_type[t] = 0;
        d->by_type[t] = imax(d->by_type[t] - (d->by_type[t] > 0 ? flat_reduction(s, e, (u32)t) : 0), 0);
        d->amount += d->by_type[t];
    }
    d->negated = false;
    d->reduction = 0;
    d->num = d->den = 1;
    fire_args a = {.role = {target, d->dealer != target ? d->dealer : 0},
                   .ctx = {.s = s, .dmg = d, .atk = d->atk, .use = use},
                   .unanswered = d->amount <= 0};
    TRY(fire(s, EV_TAKE_DAMAGE, &a));
    e = E(s, target);
    if (e == nullptr || e->dead)
        return DND_OK;
    i32 reduce = d->reduction;
    u64 resist = damage_mask(s, e, ST_RESIST, &how);
    if (is_underwater(s, e) &&
        (d->cause == 0 || !db_has_tag(s->db, d->cause, str_find(&s->db->strings, SV("burns_underwater")))))
        resist |= bit64(db_index(s->db, s->db->wk.fire));
    const u64 weak = damage_mask(s, e, ST_VULNERABLE, &how);
    ent *dealer = E(s, d->dealer);
    if (resist != 0 && dealer != nullptr)
        resist &= ~damage_mask(s, dealer, ST_IGNORE_RESIST, &how);
    i32 total = 0;
    FOR_BITS(t, types) {
        i32 v = d->negated ? 0 : d->by_type[t];
        const i32 cut = imin(reduce, v);
        reduce -= cut;
        v = floor_div((v - cut) * d->num, d->den);
        // Steps 2 and 3: Resistance, then Vulnerability.
        if (resist & bit64((u32)t))
            v /= 2;
        if (weak & bit64((u32)t))
            v *= 2;
        d->by_type[t] = v;
        total += v;
    }
    const monster_def *m = stat_block(s, e);
    if (m != nullptr && m->threshold > 0 && total < m->threshold)
        total = 0;
    d->amount = total;
    d->dealt = total;
    const i32 absorbed = imin(e->temp_hp, total);
    e->temp_hp -= absorbed;
    const i32 loss = total - absorbed;
    const bool was_down = e->hp <= 0;
    const i32 hp_after = imax(e->hp - loss, 0);
    bool first = true;
    FOR_BITS(t, types) {
        const u64 bit = bit64((u32)t);
        EMIT(s, DAMAGE, damage, d->cause, .target = target, .dealer = d->dealer,
             .damage_type = s->db->enum_def[K_DAMAGE][t],
             .amount = total == 0 ? 0 : d->by_type[t], .rolled = rolled[t],
             .temp_absorbed = first ? absorbed : 0, .hp = hp_after,
             .resisted = (resist & bit) != 0, .vulnerable = (weak & bit) != 0,
             .immune = (immune & bit) != 0, .critical = d->crit);
        first = false;
    }
    if (total <= 0) { // subjected to damage that came to nothing
        a.unanswered = false;
        return fire(s, EV_UNHURT, &a);
    }
    mark_dirty(s, e);
    if (was_down && e->kind == ENT_CREATURE) {
        TRY(hurt_while_down(s, d, e, loss));
    } else if (loss >= e->hp) {
        TRY(drop_to_zero(s, d, target, loss - e->hp));
    } else {
        e->hp -= loss;
    }
    TRY(fire(s, EV_DAMAGED, &a));
    e = E(s, target);
    if (e == nullptr || e->dead)
        return DND_OK;
    TRY(eff_saves(s, target, SAVE_DAMAGED));
    e = E(s, target);
    if (e != nullptr && e->concentration != 0) {
        const i32 dc = iclamp(d->dealt / 2, 10, 30);
        test_ctx t = {.kind = TEST_SAVE, .roller = target, .ability = 2, .skill = NO_INDEX, .dc = dc,
                      .concentration = true, .cause = d->cause};
        (void)save_bonus(s, e, 2, &t);
        TRY(run_test(s, &t, nullptr, nullptr));
        if (!t.success)
            TRY(end_concentration(s, target));
    }
    return DND_OK;
}

// The ground on which somebody is burned, frozen or shocked gets its share as well, whatever becomes of the creature.
status dmg_apply(session *s, dmg_ctx *d, ent_id target, i32 num_, i32 den_, use_ctx *use)
{
    ent *e = E(s, target);
    const point at = e != nullptr ? e->pos : (point){};
    const i32 n = e != nullptr ? space_of(s, e) : 1;
    memset(d->faced, 0, sizeof d->faced);
    TRY(suffer(s, d, target, num_, den_, use));
    for (u32 t = 0; t < s->db->by_kind[K_DAMAGE].len && s->db->reactive && at.map != 0; t++)
        if (d->faced[t] > 0)
            TRY(expose_place(s, at, n, db_def(s->db, s->db->enum_def[K_DAMAGE][t])->id, d->dealer));
    return DND_OK;
}

// Hit Points lost outright, as from an infernal wound: nothing resists or absorbs them.
status lose_hp(session *s, ent_id who, i32 amount, def_id cause)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || e->hp <= 0 || amount <= 0)
        return DND_OK;
    amount = imin(amount, e->hp);
    EMIT(s, DAMAGE, damage, cause, .target = who, .amount = amount, .rolled = amount, .hp = e->hp - amount);
    mark_dirty(s, e);
    if (amount < e->hp) {
        e->hp -= amount;
        return DND_OK;
    }
    dmg_ctx d = {.target = who, .cause = cause};
    return drop_to_zero(s, &d, who, 0);
}

status deal_simple(session *s, ent_id target, ent_id dealer, dice_t dice, u32 type, def_id cause,
                   bool magic, i32 *dealt)
{
    dmg_ctx d = {.dealer = dealer, .target = target, .cause = cause, .magic = magic};
    dmg_add(&d, dice, type, cause);
    TRY(dmg_roll_all(s, &d, nullptr));
    TRY(dmg_apply(s, &d, target, 1, 1, nullptr));
    if (dealt != nullptr)
        *dealt = d.dealt;
    return DND_OK;
}

// --- healing ---------------------------------------------------------------------------------------------------------
static status wake_up(session *s, ent_id who)
{
    ent *e = E(s, who);
    e->death_ok = e->death_fail = 0;
    e->stable = false;
    e->stable_until = 0;
    TRY(eff_remove_def(s, who, s->db->wk.dying, nullptr));
    return eff_remove_def(s, who, s->db->wk.knocked_out, nullptr);
}

status heal(session *s, ent_id target, ent_id healer, i32 amount, def_id cause, bool magic, i32 *healed)
{
    return heal_with(s, (heal_ctx){.healer = healer, .target = target, .amount = amount, .magic = magic,
                                   .cause = cause}, healed);
}

status heal_with(session *s, heal_ctx h, i32 *healed)
{
    const ent_id target = h.target, healer = h.healer;
    const def_id cause = h.cause;
    if (healed != nullptr)
        *healed = 0;
    ent *e = E(s, target);
    if (e == nullptr || e->dead || h.amount <= 0)
        return DND_OK;
    if (has_flag(s, e, FL_NO_HEAL)) {
        note(s, target, "cannot_regain_hit_points", cause, 0);
        return DND_OK;
    }
    fire_args a = {.role = {target}, .ctx = {.s = s, .heal = &h}};
    // Healing yourself makes you both healer and target.
    a.role[1] = healer;
    TRY(fire(s, EV_HEAL, &a));
    e = E(s, target);
    const i32 gain = imin(imax(h.amount, 0), max_hp(s, e) - e->hp);
    if (gain > 0) {
        const bool down = e->hp <= 0;
        e->hp += gain;
        mark_dirty(s, e);
        EMIT(s, HEALING, healing, cause, .target = target, .healer = healer, .amount = gain, .hp = e->hp);
        if (down || eff_find(s, e, s->db->wk.knocked_out, 0) != 0)
            TRY(wake_up(s, target));
        h.amount = gain;
        TRY(fire(s, EV_HEALED, &a));
    }
    if (healed != nullptr)
        *healed = gain;
    return DND_OK;
}

status give_temp_hp(session *s, ent_id who, i32 amount, def_id cause)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || amount <= e->temp_hp || has_tagged_effect(s, e, "no_temporary_hit_points"))
        return DND_OK; // they don't stack; the larger pool is kept
    e->temp_hp = amount;
    EMIT(s, TEMP_HP, temp_hp, cause, .target = who, .amount = amount);
    return DND_OK;
}

status clamp_hp(session *s, ent *e)
{
    const i32 m = max_hp(s, e);
    if (m <= 0 && !e->dead && e->kind == ENT_CREATURE)
        return kill_entity(s, e->h.id, 0, 0);
    if (e->hp > m)
        set_hp(s, e, m);
    return DND_OK;
}

status lower_max_hp(session *s, ent_id who, i32 amount)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || amount <= 0 || has_flag(s, e, FL_MAX_HP_SAFE))
        return DND_OK;
    e->hp_reduced += amount;
    note(s, who, "hit_point_maximum_reduced", 0, amount);
    return clamp_hp(s, e);
}

// --- death -----------------------------------------------------------------------------------------------------------
status kill_entity(session *s, ent_id who, ent_id killer, def_id cause)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead)
        return DND_OK;
    e->dead = true;
    e->hp = 0;
    e->temp_hp = 0;
    e->stable = false;
    e->died_at = s->w.hdr->time;
    e->preserved_at = 0;
    mark_dirty(s, e);
    EMIT(s, DIED, died, cause, .who = who, .killer = killer);
    TRY(end_concentration(s, who));
    dmg_ctx d = {.dealer = killer, .target = who, .cause = cause};
    fire_args a = {.role = {who, killer != who ? killer : 0}, .ctx = {.s = s, .dmg = &d}};
    TRY(fire(s, EV_DEATH, &a));
    e = E(s, who);
    if (e == nullptr || !e->dead)
        return DND_OK;
    // Nobody can be held by, or keep hold of, a corpse.
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->def == s->db->wk.grappled && (f->source == who || f->owner == who))
            TRY(eff_remove(s, f->h.id));
    if (e->rider != 0) {
        bool stays;
        TRY(keep_saddle(s, e->rider, true, &stays));
        e = E(s, who);
    }
    if (e->mount != 0)
        TRY(leave_mount(s, who, false));
    TRY(end_bonds(s, who));
    TRY(leave_combat(s, who));
    e = E(s, who);
    if (e != nullptr && e->form != 0) // shape-shifters revert when they die
        TRY(eff_remove(s, e->form_eff));
    e = E(s, who);
    if (e != nullptr && e->section_of != 0)
        return section_falls(s, who);
    if (e != nullptr && e->summoner != 0 && e->summon_cast != 0)
        return remove_entity(s, who);
    return DND_OK;
}

// Turned to dust: only magic items remain, and ordinary means won't bring the creature back.
status destroy_body(session *s, ent_id who, ent_id by, def_id cause)
{
    ent *e = E(s, who);
    if (e == nullptr || e->kind == ENT_OBJECT)
        return e != nullptr && e->section_of != 0 ? section_falls(s, who) : remove_entity(s, who);
    TRY(kill_entity(s, who, by, cause));
    e = E(s, who);
    if (e == nullptr || !e->dead)
        return DND_OK;
    const point here = e->pos;
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        const item_id next = i->next;
        if (db_item(s->db, i->def)->rarity != RARITY_NONE)
            TRY(drop_item(s, id, here, i->qty));
        else
            TRY(take_item(s, id, i->qty));
        id = next;
    }
    E(s, who)->no_body = true;
    note(s, who, "body_destroyed", cause, 0);
    return relocate(s, who, (point){.map = MAP_ELSEWHERE}, true);
}

status revive_entity(session *s, ent_id who, i32 hp)
{
    ent *e = E(s, who);
    if (e == nullptr || !e->dead)
        return DND_OK;
    e->dead = false;
    e->hp = 1;
    e->hp = iclamp(hp, 1, max_hp(s, e));
    e->death_ok = e->death_fail = 0;
    e->stable = false;
    mark_dirty(s, e);
    TRY(eff_remove_def(s, who, s->db->wk.dying, nullptr));
    EMIT(s, REVIVED, revived, 0, .who = who, .hp = E(s, who)->hp);
    return add_exhaustion(s, who, -1, 0);
}

status stabilize(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || e->hp > 0 || e->stable)
        return DND_OK;
    e->stable = true;
    e->death_ok = e->death_fail = 0;
    i32 hours = 0;
    TRY(roll_die(s, who, "stable_recovery_hours", 4, &hours));
    e->stable_until = s->w.hdr->time + (i64)hours * 3'600;
    EMIT(s, STABILIZED, stabilized, 0, .who = who);
    return DND_OK;
}

status death_save(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->dead || e->stable || e->hp > 0 || !e->pc)
        return DND_OK;
    test_ctx t = {.kind = TEST_DEATH, .roller = who, .ability = NO_INDEX, .skill = NO_INDEX, .dc = 10};
    TRY(run_test(s, &t, nullptr, nullptr));
    e = E(s, who);
    if (t.d20 == 20)
        return heal(s, who, who, 1, 0, false, nullptr);
    if (t.success)
        e->death_ok++;
    else
        e->death_fail = (u8)(e->death_fail + (t.d20 == 1 ? 2 : 1));
    EMIT(s, DEATH_SAVES, death_saves, 0, .who = who, .successes = imin(e->death_ok, 3),
         .failures = imin(e->death_fail, 3));
    if (e->death_fail >= 3)
        return kill_entity(s, who, 0, 0);
    return e->death_ok >= 3 ? stabilize(s, who) : DND_OK;
}
