// Attacks: weapons, unarmed strikes, stat block attacks and spell attacks.
#include "engine/session.h"

// --- which ability and dice ------------------------------------------------------------------------------------------
static void choose_ability(session *s, ent *e, atk_ctx *a, u64 allowed)
{
    u64 more = 0, instead = 0; // abilities that may, or must, be used in place of the usual ones
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *m = &d->mods.p[i];
            if (m->stat != ST_ATTACK_ABILITY)
                continue;
            rctx c = ctx_for_effect(s, f);
            c.atk = a;
            c.test = &a->test;
            if (!vm_test(&c, m->when))
                continue;
            u64 which = m->sel;
            i64 v = 0;
            if (m->value.at != 0)
                which = vm_run(&c, m->value, &v) == DND_OK && v >= 0 && v < (i64)MAX_ABILITIES ? bit64((u32)v) : 0;
            if (m->op == MOP_SET)
                instead |= which;
            else
                more |= which;
        }
    allowed = instead != 0 ? instead : allowed | more;
    i32 best = INT32_MIN;
    a->ability = 0;
    FOR_BITS(k, allowed & 0xFF) {
        const i32 m = ability_mod(s, e, (u32)k);
        if (m > best) {
            best = m;
            a->ability = (u8)k;
        }
    }
    a->ability_mod = best;
}

static status better_dice(session *s, ent *e, atk_ctx *a, dice_t *dice)
{
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *m = &d->mods.p[i];
            if (m->stat != ST_WEAPON_DICE)
                continue;
            rctx c = ctx_for_effect(s, f);
            c.atk = a;
            c.test = &a->test;
            if (!vm_test(&c, m->when))
                continue;
            i64 v = m->is_dice ? (i64)((u64)(u32)m->a | (u64)(u32)m->b << 32) : m->a;
            if (m->value.at != 0)
                TRY(vm_run(&c, m->value, &v));
            if (dice_average(v) > dice_average(*dice))
                *dice = v;
        }
    return DND_OK;
}

i32 attacks_per_action(session *s, ent *e)
{
    if (has_flag(s, e, FL_ONE_ATTACK))
        return 1;
    return imax(stat_value(s, e, ST_ATTACKS, 0, 1, nullptr, nullptr), 1);
}

static bool melee_action(const action_def *a) { return (a->form & ATKF_MELEE) != 0; }

i32 reach_of(session *s, ent *e)
{
    i32 best = 0;
    const monster_def *m = stat_block(s, e);
    if (m != nullptr) {
        for (u32 i = 0; i < m->actions.n; i++) {
            const action_def *a = db_action(s->db, m->actions.p[i]);
            if (melee_action(a) && a->cost != COST_LEGENDARY)
                best = imax(best, a->reach);
        }
        if (best == 0)
            best = 5; // everybody can throw a punch
    } else {
        best = 5;
        const item *w = item_get(&s->w, equipped(s, e, SLOT_MAIN));
        def_id def = 0;
        const item_def *d = w != nullptr ? weapon_of(s, w, &def) : nullptr;
        if (d != nullptr && (d->wprops & WP_MELEE) && (d->wprops & WP_REACH))
            best = 10;
    }
    return stat_value(s, e, ST_REACH, 0, best, nullptr, nullptr);
}

// --- preparation: legality and circumstances -------------------------------------------------------------------------
static bool must_not_harm(session *s, ent *e, ent_id target)
{
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        if (flag_in(d->flags, FL_CANT_HARM) && f->source == target)
            return true;
    return false;
}

// The wanted piece, else an ordinary one, else whatever magic ammunition fits.
static const item *pick_ammo(session *s, const ent *e, def_id kind, item_id wanted)
{
    const item *magic = nullptr, *plain = nullptr;
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        const bool fits = i->def == kind || i->base == kind;
        if (fits && id == wanted)
            return i;
        if (fits && plain == nullptr && i->def == kind)
            plain = i;
        if (fits && magic == nullptr)
            magic = i;
        id = i->next;
    }
    return plain != nullptr ? plain : magic;
}

static status setup_weapon(session *s, const attack_req *r, ent *e, ent *t, atk_ctx *a)
{
    const dnd_content *db = s->db;
    const item *w = item_get(&s->w, r->item);
    const item_def *d = w != nullptr ? weapon_of(s, w, &a->item_def) : nullptr;
    dice_t dice;
    u64 abilities;
    i32 bonus = 0;
    if (d != nullptr) {
        a->item = r->item;
        a->weapon = true;
        const item_def *own = db_item(db, w->def); // a magic weapon may add properties to its base
        const u32 props = d->wprops | own->wprops;
        a->wprops = props;
        a->mastery = d->mastery != 0 ? (u8)(d->mastery - 1) : NO_INDEX;
        const i32 reach = 5 + ((props & WP_REACH) ? 5 : 0);
        a->reach = stat_value(s, e, ST_REACH, 0, reach, nullptr, nullptr);
        a->range = own->range > 0 ? own->range : d->range;
        a->range_long = own->range > 0 ? own->range_long : d->range_long;
        const bool can_throw = (props & WP_THROWN) != 0 || r->hurled;
        // No weapon at all, a bow swung like a club, or a sword thrown.
        const bool makeshift = !(props & (WP_MELEE | WP_RANGED)) || r->improvised || (r->thrown && !can_throw);
        if (r->hurled && a->range == 0) {
            a->range = 20;
            a->range_long = 60;
        }
        a->thrown = can_throw && !r->flying && (r->thrown || r->hurled || distance_ft(s, e, t) > a->reach);
        a->melee = (props & WP_MELEE) && !a->thrown;
        dice = d->damage;
        if (makeshift) {
            a->wprops = WP_IMPROVISED | WP_MELEE;
            a->mastery = NO_INDEX;
            dice = dice_with_type(dice_make(1, 4, 0), (props & WP_MELEE) ? dice_type(d->damage)
                                                                        : db_index(db, db->wk.bludgeoning));
            a->reach = stat_value(s, e, ST_REACH, 0, 5, nullptr, nullptr);
            a->melee = !r->thrown && distance_ft(s, e, t) <= a->reach;
            a->thrown = !a->melee;
            a->range = 20;
            a->range_long = 60;
        }
        const bool mounted = e->mount != 0;
        a->two_hands = (d->wprops & WP_TWO_HANDED) || ((d->wprops & WP_TWO_HANDED_UNMOUNTED) && !mounted);
        if ((props & WP_VERSATILE) && !makeshift && a->melee && !a->two_hands &&
            (r->two_hands || w->slot == SLOT_BOTH) && (equipped(s, e, SLOT_OFF) == 0 || shield_hovers(s, e))) {
            a->two_hands = true;
            dice = dice_with_type(d->versatile, dice_type(d->damage));
        }
        abilities = bit64(a->melee || a->thrown ? 0 : 1);
        if ((props & WP_FINESSE) && !makeshift)
            abilities |= bit64(0) | bit64(1);
        bonus = item_bonus(s, w);
        if ((d->wprops & WP_LOADING) && !makeshift && e->turn.loaded_shot && !has_flag(s, e, FL_IGNORE_LOADING) &&
            e->in_combat && !r->opportunity)
            return refuse(s, DND_E_AMMO, "weapon_needs_loading", a->item_def, r->attacker, 0);
        if (e->monster == 0 && (d->wprops & WP_HEAVY) && ability_score(s, e, a->melee ? 0 : 1) < 13)
            a->test.dis++;
        if ((d->wprops & WP_AMMUNITION) && !makeshift && !a->melee && e->monster == 0 &&
            !db_has_tag(db, w->def, str_find(&db->strings, SV("makes_ammunition")))) {
            if (!(d->wprops & WP_TWO_HANDED) && free_hands(s, e) < 1 && option(s, "strict_hands") != 0)
                return refuse(s, DND_E_HANDS, "needs_free_hand_to_load", a->item_def, r->attacker, 0);
            const item *ammo = pick_ammo(s, e, d->ammo, r->ammo);
            const bool counts = option(s, "count_ammunition") != 0;
            if (!counts && r->ammo == 0)
                ammo = nullptr; // there is always an ordinary arrow; anything special has to be named
            else if (ammo == nullptr)
                return refuse(s, DND_E_AMMO, "no_ammunition", d->ammo, r->attacker, 0);
            if (ammo != nullptr) {
                a->ammo = ammo->h.id;
                a->ammo_def = ammo->def;
                bonus += item_bonus(s, ammo);
            }
        }
    } else { // Unarmed Strike
        a->unarmed = a->melee = true;
        a->wprops = WP_UNARMED | WP_MELEE;
        a->reach = stat_value(s, e, ST_REACH, 0, 5, nullptr, nullptr);
        a->mastery = NO_INDEX;
        dice = dice_with_type(dice_make(0, 0, 1), db_index(db, db->wk.bludgeoning));
        abilities = bit64(0);
    }
    a->dmg_type = (u8)dice_type(dice);
    a->extra_light = r->extra_light;
    choose_ability(s, e, a, abilities);
    TRY(better_dice(s, e, a, &dice));
    if (dice_type(dice) == DICE_UNTYPED)
        dice = dice_with_type(dice, a->dmg_type);
    a->dmg_type = (u8)dice_type(dice);
    test_term(&a->test, db->enum_def[K_ABILITY][a->ability], nullptr, a->ability_mod, 0, 0);
    if (weapon_proficient(s, e, a->item_def, a->wprops)) {
        test_term(&a->test, 0, "proficiency", prof_bonus(s, e), 0, 0);
        a->test.proficient = true;
    }
    if (bonus != 0)
        test_term(&a->test, w != nullptr ? w->def : 0, "magic", bonus, 0, 0);
    dmg_add(&a->dmg, dice_with_flags(dice, DF_WEAPON), a->dmg_type, a->item_def);
    // The Light property's extra attack only adds a negative modifier, unless a feature says more.
    // Fixed damage that isn't rolled gains no modifier at all (Blowgun).
    const bool add_mod = !r->no_ability_mod &&
                         (!r->extra_light || a->ability_mod < 0 || has_flag(s, e, FL_TWF));
    if ((dice_n(dice) > 0 || a->unarmed) && (add_mod || (r->no_ability_mod && a->ability_mod < 0)))
        dmg_add(&a->dmg, dice_make(0, 0, a->ability_mod), a->dmg_type,
                db->enum_def[K_ABILITY][a->ability]);
    if (bonus != 0)
        dmg_add(&a->dmg, dice_make(0, 0, bonus), a->dmg_type, w != nullptr ? w->def : 0);
    a->dmg.magic = w != nullptr && (bonus > 0 || db_item(db, w->def)->rarity != RARITY_NONE ||
                                    (a->ammo_def != 0 && db_item(db, a->ammo_def)->rarity != RARITY_NONE));
    return DND_OK;
}

static status setup_stat_block(session *s, const attack_req *r, ent *e, ent *t, atk_ctx *a)
{
    const action_def *d = db_action(s->db, r->action);
    const i32 dist = distance_ft(s, e, t);
    a->action = r->action;
    a->reach = stat_value(s, e, ST_REACH, 0, d->reach, nullptr, nullptr);
    a->range = d->range.k;
    a->range_long = d->range_long;
    a->melee = d->form == ATKF_MELEE || (d->form == ATKF_BOTH && dist <= a->reach && !r->thrown);
    a->thrown = d->form == ATKF_BOTH && !a->melee;
    a->wprops = d->wprops | (a->melee ? WP_MELEE : WP_RANGED);
    a->weapon = !(d->flags & AF_MAGIC) || a->melee; // stat block attacks count as weapon attacks
    a->mastery = NO_INDEX;
    rctx c = ctx_for_entity(s, r->attacker);
    use_ctx u = {.actor = r->attacker, .action = r->action, .act = d, .slot = (u8)e->summon_level,
                 .dc = e->dc_fixed, .atk = e->atk_fixed, .mod = e->mod_fixed, .ability = NO_INDEX};
    c.use = r->use != nullptr ? r->use : &u;
    i32 bonus = 0;
    if (num_present(d->atk))
        TRY(num_eval(&c, d->atk, &bonus));
    // Which ability the stat block used can be read off the bonus.
    const i32 pb = prof_bonus(s, e);
    a->ability = ability_mod(s, e, 1) + pb == bonus && ability_mod(s, e, 0) + pb != bonus ? 1 : 0;
    a->ability_mod = ability_mod(s, e, a->ability);
    if (!num_present(d->atk)) // summoned creatures strike with their caster's skill
        bonus = e->atk_fixed != 0 ? e->atk_fixed : pb + a->ability_mod;
    test_term(&a->test, r->action, nullptr, bonus, 0, 0);
    a->test.proficient = true;
    for (u32 i = 0; i < d->damage.n; i++) {
        i64 dice = d->damage.p[i].dice;
        if (d->damage.p[i].code.at != 0)
            TRY(vm_run(&c, d->damage.p[i].code, &dice));
        if (i == 0)
            dice = dice_with_flags(dice, DF_WEAPON);
        dmg_add(&a->dmg, dice, DICE_UNTYPED, r->action);
    }
    a->dmg_type = a->dmg.n > 0 ? a->dmg.t[0].type : NO_INDEX;
    a->dmg.magic = (d->flags & AF_MAGIC) != 0;
    c.atk = a;
    c.test = &a->test;
    if (d->edge.at != 0 && vm_test(&c, d->edge))
        a->test.adv++;
    return DND_OK;
}

static status conditional_damage(session *s, atk_ctx *a, use_ctx *u)
{
    const action_def *d = db_action(s->db, a->action);
    rctx c = ctx_for_entity(s, a->attacker);
    c.use = u;
    c.atk = a;
    c.test = &a->test;
    for (u32 i = 0; i < d->extra.n; i++) {
        const extra_damage *x = &d->extra.p[i];
        i64 dice = x->what.dice;
        if (!vm_test(&c, x->when))
            continue;
        if (x->what.code.at != 0)
            TRY(vm_run(&c, x->what.code, &dice));
        dmg_add(&a->dmg, dice, DICE_UNTYPED, a->action);
    }
    return DND_OK;
}

static status setup_spell(session *s, const attack_req *r, ent *e, atk_ctx *a)
{
    const use_ctx *u = r->use;
    a->spell = true;
    a->melee = r->spell_melee;
    a->reach = stat_value(s, e, ST_REACH, 0, 5, nullptr, nullptr);
    a->range = a->range_long = u->range > 0 ? u->range : 5;
    a->ability = u->ability;
    a->ability_mod = u->mod;
    a->mastery = NO_INDEX;
    a->dmg_type = NO_INDEX;
    a->dmg.spell = a->dmg.magic = true;
    test_term(&a->test, u->spell != 0 ? u->spell : u->action, "spell_attack", u->atk, 0, 0);
    a->test.proficient = true;
    return DND_OK;
}

static void circumstances(session *s, const attack_req *r, ent *e, ent *t, atk_ctx *a)
{
    test_ctx *q = &a->test;
    if (r->adv > 0)
        q->adv += r->adv;
    else
        q->dis -= r->adv;
    if (!can_see(s, e, t))
        q->dis++;
    if (!can_see(s, t, e))
        q->adv++;
    const map_rec *map = map_info(&s->w, e->pos.map);
    const bool under = is_underwater(s, e);
    if (!a->melee) {
        if (a->distance > a->range && a->range_long > a->range && !has_flag(s, e, FL_LONG_RANGED))
            q->dis++;
        if (!has_flag(s, e, FL_CLOSE_RANGED)) {
            FOR_ROWS(&s->w, TB_ENT, ent, o)
                if (!o->dead && is_enemy(s, e, o) && distance_ft(s, e, o) <= 5 &&
                    !has_flag(s, o, FL_CANT_ACT) && can_see(s, o, e)) {
                    q->dis++;
                    break;
                }
        }
        if (map->strong_wind && a->weapon)
            q->dis++;
        const str_id boulder = str_find(&s->db->strings, SV("boulder"));
        if (a->weapon && !(a->action != 0 && boulder != 0 && db_has_tag(s->db, a->action, boulder)))
            FOR_ROWS(&s->w, TB_ZONE, zone, z)
                if (db_zone(s->db, z->def)->stops_missiles && line_crosses(s, z, e->pos, t->pos))
                    q->auto_fail = true;
        if (under && a->weapon) {
            q->dis++;
            if (a->distance > a->range)
                q->auto_fail = true;
        }
    } else if (under && a->weapon && speed_of(s, e, MM_SWIM) == 0 &&
               a->dmg_type != db_index(s->db, s->db->wk.piercing)) {
        q->dis++;
    }
}

status attack_prepare(session *s, const attack_req *r, atk_ctx *a)
{
    *a = (atk_ctx){.attacker = r->attacker, .target = r->target, .use = r->use, .crit_min = 20,
                   .opportunity = r->opportunity, .mastery = NO_INDEX, .dmg_type = NO_INDEX,
                   .by_action = !r->as_reaction && !r->opportunity && !r->extra_light &&
                                (r->use == nullptr || r->use->cost == COST_ATTACK)};
    a->test = (test_ctx){.kind = TEST_ATTACK, .roller = r->attacker, .opponent = r->target,
                         .ability = NO_INDEX, .skill = NO_INDEX};
    a->dmg = (dmg_ctx){.dealer = r->attacker, .target = r->target, .atk = a};
    ent *e = E(s, r->attacker), *t = E(s, r->target);
    if (e == nullptr || t == nullptr || t->dead)
        return refuse(s, DND_E_TARGET, "invalid_target", 0, r->target, 0);
    if (on_other_plane(s, e, t))
        return refuse(s, DND_E_TARGET, "on_another_plane", 0, r->target, 0);
    if (must_not_harm(s, e, r->target))
        return refuse(s, DND_E_TARGET, "charmed_by_target", 0, r->target, 0);
    if (r->use == nullptr && has_flag(s, e, FL_CANT_ATTACK))
        return refuse(s, DND_E_REQUIREMENT, "cannot_attack", 0, r->attacker, 0);
    if (shielded_from(s, r->attacker, r->use != nullptr && r->use->spell != 0, -1, t))
        return refuse(s, DND_E_BLOCKED, "sealed_off", 0, r->target, 0);
    // A familiar that delivers the spell is where it comes from. What strikes in melee far from the
    // caster is a conjured blade or hand next to the target, which the spell's own range has allowed.
    const bool conjured = r->flying || (r->use != nullptr && r->spell_melee &&
                                        (r->use->range > 5 || r->use->range == RANGE_UNLIMITED));
    ent *from = begins_at(s, r->use, e);
    a->distance = conjured ? 5 : distance_ft(s, from, t);
    if (r->use != nullptr && r->item == 0 && r->action == 0)
        TRY(setup_spell(s, r, e, a));
    else if (r->action != 0)
        TRY(setup_stat_block(s, r, e, t, a));
    else
        TRY(setup_weapon(s, r, e, t, a));
    a->test.ability = a->ability;
    a->test.cause = a->dmg.cause = r->use != nullptr && r->use->spell != 0 ? r->use->spell
                                   : r->action != 0                        ? r->action
                                                                           : a->item_def;
    const i32 limit = a->melee ? a->reach : a->range_long;
    if (a->distance > limit)
        return refuse(s, DND_E_RANGE, "out_of_range", a->test.cause, r->target, a->distance);
    const u8 cover = conjured ? 0 : cover_between(s, from->pos, from->h.id, t);
    a->cover = has_flag(s, e, FL_IGNORE_COVER) ? 0 : cover;
    if (cover == 3)
        return refuse(s, DND_E_BLOCKED, "total_cover", a->test.cause, r->target, 0);
    circumstances(s, r, e, t, a);
    // A mastery property only works for those who have trained with the weapon.
    if (a->mastery != NO_INDEX && !has_choice(s, r->attacker, CH_MASTERY, a->item_def))
        a->mastery = NO_INDEX;
    i32 crit = 20;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++)
            if (d->mods.p[i].stat == ST_CRIT) {
                rctx c = ctx_for_effect(s, f);
                c.atk = a;
                c.test = &a->test;
                if (vm_test(&c, d->mods.p[i].when))
                    crit = imin(crit, d->mods.p[i].a);
            }
    a->crit_min = crit;
    return DND_OK;
}

// --- to hit ----------------------------------------------------------------------------------------------------------
static i32 target_number(session *s, atk_ctx *a)
{
    static const i32 bonus[] = {0, 2, 5, 0};
    ent *t = E(s, a->target);
    return armor_class(s, t, nullptr, nullptr) + bonus[a->cover];
}

static void report_attack(session *s, const atk_ctx *a)
{
    dnd_event ev = {.type = DND_EV_ATTACK, .cause = a->test.cause, .terms = a->test.terms,
                    .term_count = a->test.n_terms};
    ev.u.attack = (dnd_ev_attack){.attacker = a->attacker, .target = a->target, .weapon = a->item,
                                  .total = a->test.total, .ac = a->ac, .cover = a->cover, .hit = a->hit,
                                  .critical = a->crit};
    emit_event(s, &ev);
}

status attack_roll(session *s, atk_ctx *a)
{
    fire_args all = {.role = {a->attacker, a->target}, .ctx = {.s = s, .atk = a, .test = &a->test,
                                                               .use = a->use, .cancel = &a->cancelled}};
    TRY(fire(s, EV_ATTACK_DECLARED, &all));
    if (a->redirected != 0) {
        if (a->use != nullptr) {
            a->use->diverted_from = a->target;
            a->use->diverted_to = a->redirected;
        }
        a->target = a->test.opponent = a->dmg.target = all.role[1] = a->redirected;
    }
    ent *e = E(s, a->attacker), *t = E(s, a->target);
    if (a->cancelled || e == nullptr || t == nullptr || t->dead || e->dead) {
        a->hit = false;
        a->cancelled = true;
        return DND_OK;
    }
    e->turn.attacks_made++;
    a->ac = a->test.dc = target_number(s, a);
    TRY(run_test(s, &a->test, a, a->use));
    // Attacking gives a hidden creature away, hit or miss.
    TRY(eff_remove_def(s, a->attacker, s->db->wk.hidden, nullptr));
    a->hit = a->test.success;
    a->crit = a->hit && a->test.d20 >= a->crit_min;
    t = E(s, a->target);
    if (a->hit && t != nullptr) {
        // The defender's side answers first (Shield, Parry); the hit is then judged again.
        fire_args def = {.role = {0, a->target}, .ctx = all.ctx, .skip = a->attacker};
        def.ctx.cancel = nullptr;
        TRY(fire(s, EV_ATTACK_HIT, &def));
        t = E(s, a->target);
        if (t == nullptr)
            return DND_OK;
        a->ac = target_number(s, a);
        if (a->test.forced)
            a->hit = a->test.success; // struck something else, for instance
        else if (a->test.d20 != 20 && !a->test.auto_succeed && a->test.d20 < a->crit_min && a->test.total < a->ac)
            a->hit = false;
        if (has_flag(s, t, FL_NO_CRIT))
            a->crit = false;
        a->crit &= a->hit;
    }
    report_attack(s, a);
    if (a->hit) {
        fire_args own = {.role = {a->attacker}, .ctx = all.ctx, .unseen = true};
        own.ctx.cancel = nullptr;
        TRY(fire(s, EV_ATTACK_HIT, &own));
    } else {
        all.ctx.cancel = nullptr;
        TRY(fire(s, EV_ATTACK_MISS, &all));
        if (a->hit) // turned into a hit after all (Seeking Spell, Stroke of Luck)
            report_attack(s, a);
    }
    return DND_OK;
}

// --- consequences ----------------------------------------------------------------------------------------------------
status attack_finish(session *s, atk_ctx *a)
{
    if (a->mastery != NO_INDEX) {
        const mastery_def *m = DB_GET(s->db, mastery, s->db->enum_def[K_MASTERY][a->mastery]);
        rctx c = ctx_for_entity(s, a->attacker);
        c.atk = a;
        c.test = &a->test;
        c.dmg = &a->dmg;
        c.item = a->item;
        TRY(run_def_hooks(s, m->effect, hook_id(EV_ATTACK_DONE, 0), &c));
    }
    if (a->ammo_def != 0 && db_item(s->db, a->ammo_def)->effect != 0) { // what magic ammunition does on its own
        rctx c = ctx_for_entity(s, a->attacker);
        c.atk = a;
        c.test = &a->test;
        c.dmg = &a->dmg;
        TRY(run_def_hooks(s, db_item(s->db, a->ammo_def)->effect, hook_id(EV_ATTACK_DONE, 0), &c));
    }
    fire_args all = {.role = {a->attacker, a->target}, .ctx = {.s = s, .atk = a, .test = &a->test,
                                                               .dmg = &a->dmg, .use = a->use}};
    TRY(fire(s, EV_ATTACK_DONE, &all));
    if (a->ammo == 0 || a->ammo_lost || E(s, a->attacker) == nullptr)
        return DND_OK;
    const bool plain = a->ammo_plain && a->ammo_base != 0;
    return leave_ammunition(s, a->attacker, plain ? a->ammo_base : a->ammo_def, plain ? 0 : a->ammo_base);
}

static status spend_ammunition(session *s, atk_ctx *a)
{
    ent *e = E(s, a->attacker);
    const item *w = item_get(&s->w, a->item);
    if (w == nullptr || e == nullptr)
        return DND_OK;
    const item_def *d = db_item(s->db, a->item_def);
    if ((d->wprops & WP_LOADING) && !a->melee)
        e->turn.loaded_shot = true;
    if (a->thrown) { // the weapon lands next to its target, or flies back to the thrower's hand
        const ent *t = E(s, a->target);
        if (db_has_tag(s->db, w->def, str_find(&s->db->strings, SV("returning"))))
            return DND_OK;
        return drop_item(s, a->item, t != nullptr ? t->pos : e->pos, 1);
    }
    const item *shot = item_get(&s->w, a->ammo);
    if (shot == nullptr)
        return DND_OK;
    a->ammo_base = shot->base;
    return take_item(s, a->ammo, 1);
}

status attack_resolve(session *s, atk_ctx *a)
{
    if (E(s, a->target) != nullptr)
        turn_toward(s, a->attacker, E(s, a->target)->pos);
    ent *who = E(s, a->attacker);
    const def_id gear = who != nullptr && a->action != 0 ? gear_for(s, who, a->action) : 0;
    if (gear != 0)
        hold_weapon(s, who, find_item(s, who, gear));
    TRY(attack_roll(s, a));
    if (a->cancelled)
        return DND_OK;
    const action_def *act = a->action != 0 ? db_action(s->db, a->action) : nullptr;
    use_ctx local = {.actor = a->attacker, .action = a->action, .act = act, .n = 1,
                     .targets = {a->target}, .attack = a, .ability = a->ability, .item = a->item};
    use_ctx *u = a->use != nullptr ? a->use : &local;
    if (act != nullptr && a->use == nullptr) {
        const ent *e = E(s, a->attacker);
        rctx q = ctx_for_entity(s, a->attacker);
        q.use = &local;
        local.dc = e->dc_fixed;
        local.mod = e->mod_fixed;
        local.slot = (u8)e->summon_level;
        if (num_present(act->dc))
            TRY(num_eval(&q, act->dc, &local.dc));
    }
    if (a->hit) {
        a->dmg.crit = a->crit;
        if (act != nullptr)
            TRY(conditional_damage(s, a, u));
        if (a->dmg.n > 0) {
            TRY(dmg_roll_all(s, &a->dmg, a->use));
            TRY(dmg_apply(s, &a->dmg, a->target, 1, 1, a->use));
        }
    }
    TRY(spend_ammunition(s, a));
    if (act != nullptr && E(s, a->attacker) != nullptr) {
        rctx c = ctx_for_entity(s, a->attacker);
        c.use = u;
        c.atk = a;
        c.test = &a->test;
        c.dmg = &a->dmg;
        TRY(vm_run(&c, a->hit ? act->on_hit : act->on_miss, nullptr));
    }
    return attack_finish(s, a);
}

// --- the Attack action -----------------------------------------------------------------------------------------------
static status open_attack_action(session *s, ent *e)
{
    turn_state *t = &e->turn;
    TRY(pay_cost(s, e, COST_ACTION, 1, false, AF_ATTACK, 0));
    if (!e->in_combat)
        return DND_OK;
    t->attack_open = true;
    t->attacks_left = (u8)(t->haste_attack ? 1 : attacks_per_action(s, e));
    t->haste_attack = false;
    t->loaded_shot = false;
    return DND_OK;
}

// Consumes one attack of the Attack action, taking the action if necessary.
status spend_attack(session *s, ent *e)
{
    if (!e->in_combat || !s->w.hdr->combat.active)
        return DND_OK;
    if (!is_turn_of(s, e->h.id))
        return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, e->h.id, 0);
    if (has_flag(s, e, FL_CANT_ACT))
        return refuse(s, DND_E_INCAPACITATED, "incapacitated", 0, e->h.id, 0);
    if (!e->turn.attack_open || e->turn.attacks_left == 0)
        TRY(open_attack_action(s, e));
    e->turn.attacks_left--;
    return DND_OK;
}

static bool has_nick(session *s, ent *e, const item *w)
{
    def_id def = 0;
    const item_def *d = weapon_of(s, w, &def);
    const def_id nick = db_find(s->db, K_MASTERY, "nick");
    return d->mastery != 0 && s->db->enum_def[K_MASTERY][d->mastery - 1] == nick &&
           has_choice(s, e->h.id, CH_MASTERY, def);
}

static status pay_light_attack(session *s, ent *e, const item *w)
{
    turn_state *t = &e->turn;
    def_id def = 0;
    const item_def *d = weapon_of(s, w, &def);
    const item *first = item_get(&s->w, t->light_weapon);
    if (!e->in_combat)
        return DND_OK;
    if (option(s, "free_off_hand") != 0 && w->slot == SLOT_OFF) // it needn't come second
        first = first == nullptr || first->h.id == w->h.id ? item_get(&s->w, equipped(s, e, SLOT_MAIN)) : first;
    if (first == nullptr || first->h.id == w->h.id || !(d->wprops & WP_LIGHT) || t->light_done)
        return refuse(s, DND_E_REQUIREMENT, "needs_another_light_weapon", def, e->h.id, 0);
    if (!t->nick_done && (has_nick(s, e, w) || has_nick(s, e, first))) {
        t->nick_done = true; // part of the Attack action
    } else {
        TRY(pay_cost(s, e, COST_BONUS, 1, false, 0, 0));
    }
    t->light_done = true;
    return DND_OK;
}

status attack_command(session *s, const dnd_command *c)
{
    ent *e = E(s, c->actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, c->actor, 0);
    if (c->def != 0)
        return use_action(s, c->actor, c->def, c);
    ent_id target = c->target;
    if (target == 0 && c->has_point) { // a wall
        TRY(wall_section(s, to_point(s, c->point, c->actor), &target));
        e = E(s, c->actor);
    }
    attack_req r = {.attacker = c->actor, .target = target, .item = c->item, .ammo = (item_id)c->b,
                    .two_hands = (c->a & 1) != 0, .thrown = (c->a & 2) != 0, .extra_light = (c->a & 4) != 0,
                    .improvised = (c->a & 8) != 0};
    if (r.item != 0) {
        const item *w = item_get(&s->w, r.item);
        if (w == nullptr || w->owner != c->actor)
            return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
        if (w->slot != SLOT_MAIN && w->slot != SLOT_OFF && w->slot != SLOT_BOTH) {
            // Drawing a weapon is part of the attack.
            TRY(equip_item(s, c->actor, r.item, SLOT_NONE));
            w = item_get(&s->w, r.item);
        }
    }
    atk_ctx *a = arena_new(&s->tmp, atk_ctx);
    if (a == nullptr)
        return DND_E_NOMEM;
    TRY(attack_prepare(s, &r, a)); // refuse impossible attacks before paying for them
    e = E(s, c->actor);
    const item *w = item_get(&s->w, r.item);
    if (r.extra_light) {
        if (w == nullptr)
            return refuse(s, DND_E_REQUIREMENT, "needs_another_light_weapon", 0, c->actor, 0);
        TRY(pay_light_attack(s, e, w));
    } else {
        TRY(spend_attack(s, e));
        if (e->in_combat && (a->wprops & WP_LIGHT) && e->turn.light_weapon == 0)
            e->turn.light_weapon = r.item;
    }
    return attack_resolve(s, a);
}

// Whether the stat block has an attack with this weapon.
static bool stat_block_covers(session *s, const ent *e, def_id weapon)
{
    const monster_def *m = db_monster(s->db, e->monster);
    for (u32 i = 0; i < m->actions.n; i++)
        if (gear_for(s, e, m->actions.p[i]) == weapon)
            return true;
    return false;
}

status opportunity_attack(session *s, ent_id attacker, ent_id target, bool *made)
{
    *made = false;
    ent *e = E(s, attacker), *t = E(s, target);
    dnd_option opts[12];
    attack_req reqs[12];
    u32 n = 0;
    const i32 dist = distance_ft(s, e, t);
    const monster_def *m = stat_block(s, e);
    if (m != nullptr) {
        for (u32 i = 0; i < m->actions.n && n < countof(opts) - 1; i++) {
            const def_id id = m->actions.p[i];
            const action_def *a = db_action(s->db, id);
            if (melee_action(a) && a->reach >= dist && a->cost == COST_ATTACK && !lacks_weapon(s, e, id) &&
                ((a->per == PER_NONE && a->shared_use == 0) || action_available(s, e, &(action_src){.action = id}))) {
                reqs[n] = (attack_req){.attacker = attacker, .target = target, .action = id,
                                       .opportunity = true, .as_reaction = true};
                opts[n++] = (dnd_option){.label = db_id(s->db, id), .def = id};
            }
        }
    }
    const item *w = item_get(&s->w, equipped(s, e, SLOT_MAIN));
    if (w == nullptr)
        w = item_get(&s->w, equipped(s, e, SLOT_BOTH));
    if (w != nullptr && (e->monster == 0 || !stat_block_covers(s, e, w->def))) {
        def_id def = 0;
        const item_def *d = weapon_of(s, w, &def);
        if ((d->wprops & WP_MELEE) && 5 + ((d->wprops & WP_REACH) ? 5 : 0) >= dist) {
            reqs[n] = (attack_req){.attacker = attacker, .target = target, .item = w->h.id,
                                   .opportunity = true, .as_reaction = true};
            opts[n++] = (dnd_option){.label = db_id(s->db, w->def), .def = w->def, .item = w->h.id};
        }
    }
    if ((n == 0 || e->monster == 0) && dist <= 5) {
        reqs[n] = (attack_req){.attacker = attacker, .target = target, .opportunity = true,
                               .as_reaction = true};
        opts[n++] = (dnd_option){.label = "unarmed_strike"};
    }
    // An Unarmed Strike may also grapple or shove.
    static const char *const holds[] = {"unarmed_grapple", "unarmed_shove"};
    for (u32 i = 0; i < countof(holds) && n < countof(opts) - 1 && dist <= 5; i++) {
        const def_id id = db_find(s->db, K_ACTION, holds[i]);
        if (id == 0 || !could_perform(s, e, id, target))
            continue;
        reqs[n] = (attack_req){};
        opts[n++] = (dnd_option){.label = holds[i], .def = id};
    }
    if (n == 0)
        return DND_OK;
    opts[n] = (dnd_option){.label = "decline"};
    dnd_decision q = {.kind = DND_DECIDE_OPTION, .entity = attacker, .prompt = "opportunity_attack",
                      .subject = target, .min = 1, .max = 1, .options = opts, .option_count = n + 1};
    i64 pick = 0;
    u32 got = 0;
    TRY(ask(s, &q, &pick, 1, &got));
    if (pick < 0 || pick >= n)
        return DND_OK;
    atk_ctx *a = arena_new(&s->tmp, atk_ctx);
    if (a == nullptr)
        return DND_E_NOMEM;
    const bool hold = reqs[pick].attacker == 0;
    const status st = hold ? DND_OK : attack_prepare(s, &reqs[pick], a);
    if (st != DND_OK && !is_refusal(st))
        return st;
    if (st != DND_OK)
        return DND_OK;
    e = E(s, attacker);
    if (e->turn.spare_reactions > 0)
        e->turn.spare_reactions--;
    else
        TRY(pay_cost(s, e, COST_REACTION, 1, false, 0, 0));
    *made = true;
    bool held = false;
    return hold ? perform_free(s, attacker, opts[pick].def, target, nullptr, &held) : attack_resolve(s, a);
}
