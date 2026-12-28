// Dice and D20 Tests: ability checks, saving throws, attack rolls, Initiative and Death Saves.
#include "engine/session.h"

// --- dice ------------------------------------------------------------------------------------------------------------
static bool rolls_by_hand(session *s, ent_id who)
{
    // Option manual_dice: 0 = the engine rolls, 1 = players roll physical dice, 2 = everyone does.
    const i32 mode = option(s, "manual_dice");
    const ent *e = E(s, who);
    return mode == 2 || (mode == 1 && e != nullptr && controller_of(s, e) != 0);
}

// "You can expend Heroic Inspiration to reroll any die immediately after rolling it." D20 Tests that failed have an
// offer of their own (run_test); this is about all other dice, if the table wants to be asked.
static status offer_reroll(session *s, ent_id who, const char *purpose, i32 n, i32 sides, u8 *rolled)
{
    constexpr i32 MAX_FACES = 20;
    const ent *e = E(s, who);
    if (e == nullptr || !e->inspired || option(s, "inspiration_on_any_die") == 0 ||
        sv_is(sv_from(purpose), "d20") || sv_is(sv_from(purpose), "reroll"))
        return DND_OK;
    dnd_option faces[MAX_FACES + 1];
    u32 k = 0;
    for (i32 v = 1; v < sides && k < MAX_FACES; v++)
        for (i32 i = 0; i < n; i++)
            if (rolled[i] == v) {
                const char digits[] = {(char)('0' + v / 10), (char)('0' + v % 10)};
                const u32 lead = v < 10;
                faces[k++] = (dnd_option){.label = session_text(s, (sv){digits + lead, 2 - lead}), .value = i};
                break;
            }
    if (k == 0)
        return DND_OK;
    faces[k++] = (dnd_option){.label = "keep", .value = -1};
    u32 pick = 0;
    TRY(ask_option(s, who, "heroic_inspiration_die", 0, faces, k, &pick));
    if (faces[pick].value < 0)
        return DND_OK;
    E(s, who)->inspired = false;
    return roll_many(s, who, "reroll", 1, sides, &rolled[faces[pick].value]);
}

status roll_many(session *s, ent_id who, const char *purpose, i32 n, i32 sides, u8 *out)
{
    if (s->foresees) { // as much as they show on average
        for (i32 i = 0; i < n; i++)
            out[i] = (u8)((sides + 1 + (i & 1)) / 2);
        return DND_OK;
    }
    world_hdr *h = s->w.hdr;
    i32 done = 0;
    while (done < n && h->forced_n > 0) {
        out[done++] = (u8)iclamp(h->forced[0], 1, sides);
        h->forced_n--;
        memmove(h->forced, h->forced + 1, h->forced_n);
    }
    if (done < n && rolls_by_hand(s, who)) {
        const dnd_decision q = {.kind = DND_DECIDE_DICE, .entity = who, .prompt = purpose,
                                .min = n - done, .max = sides};
        i64 results[256];
        u32 got = 0;
        TRY(ask(s, &q, results, countof(results), &got));
        for (u32 i = 0; i < got && done < n; i++)
            out[done++] = (u8)results[i];
    }
    while (done < n)
        out[done++] = (u8)rng_die(&h->dice, sides);
    return offer_reroll(s, who, purpose, n, sides, out);
}

status roll_die(session *s, ent_id who, const char *purpose, i32 sides, i32 *out)
{
    u8 r = 0;
    TRY(roll_many(s, who, purpose, 1, sides, &r));
    *out = r;
    return DND_OK;
}

status roll_dice(session *s, ent_id who, const char *purpose, dice_t d, i32 *total)
{
    const i32 n = imin(dice_n(d), 200), sides = dice_sides(d);
    i32 faces = 0;
    if (n > 0 && sides > 0 && !(dice_flags(d) & DF_MAX)) {
        u8 r[200];
        TRY(roll_many(s, who, purpose, n, sides, r));
        for (i32 i = 0; i < n; i++)
            faces += r[i];
    }
    const i32 sum = dice_flags(d) & DF_MAX ? dice_max(d) : dice_sum(d, faces);
    *total = dice_flags(d) & DF_HALF ? floor_div(sum, 2) : sum;
    return DND_OK;
}

// --- modifiers of a test ---------------------------------------------------------------------------------------------
void test_term(test_ctx *t, def_id def, const char *label, i32 value, i32 dice, i32 sides)
{
    t->bonus += value;
    if (value != 0 && t->n_terms < MAX_TERMS)
        t->terms[t->n_terms++] = (dnd_term){.def = def, .label = label, .value = value,
                                            .dice = (i16)dice, .sides = (i16)sides};
}

static u64 test_selector(const test_ctx *t, stat_id st, const atk_ctx *a)
{
    switch (st) {
    case ST_SAVE: return t->ability != NO_INDEX ? bit64(t->ability) : 0;
    case ST_CHECK:
    case ST_MIN_D20: {
        u64 m = t->skill != NO_INDEX ? bit64(t->skill) : 0;
        if (t->ability != NO_INDEX)
            m |= bit64(CHECK_ABILITY_SHIFT + t->ability);
        if (t->tool != 0)
            m |= bit64(CHECK_TOOL_BIT);
        return m;
    }
    case ST_ATTACK:
        return a == nullptr ? 0
                            : (a->melee ? 1u : 2u) | (a->weapon ? 4u : 0u) | (a->spell ? 8u : 0u) |
                                  (a->unarmed ? 16u : 0u);
    default: return UINT64_MAX;
    }
}

static bool selector_matches(const modifier *m, stat_id st, u64 have)
{
    if (m->sel == UINT64_MAX)
        return true;
    if (st == ST_ATTACK || st == ST_DAMAGE) // every listed trait must hold: attack[melee weapon]
        return (m->sel & have) == m->sel;
    return (m->sel & have) != 0;
}

static status collect(session *s, test_ctx *t, atk_ctx *atk, use_ctx *use, ent_id owner, u8 role,
                      stat_id st)
{
    ent *e = E(s, owner);
    if (e == nullptr)
        return DND_OK;
    const u64 have = test_selector(t, st, atk);
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *m = &d->mods.p[i];
            if (m->stat != st || m->role != role || !selector_matches(m, st, have))
                continue;
            rctx c = ctx_for_effect(s, f);
            c.test = t;
            c.atk = atk;
            c.use = use;
            if (!vm_test(&c, m->when))
                continue;
            switch (m->op) {
            case MOP_ADV: t->adv++; break;
            case MOP_DIS: t->dis++; break;
            case MOP_FAIL: t->auto_fail = true; break;
            case MOP_SUCCEED: t->auto_succeed = true; break;
            case MOP_FLOOR:
            case MOP_SET: {
                i64 v = m->a;
                if (m->value.at != 0)
                    TRY(vm_run(&c, m->value, &v));
                if (st == ST_MIN_D20)
                    t->min_d20 = imax(t->min_d20, sat_i32(v));
                break;
            }
            case MOP_ADD: {
                i64 v = m->is_dice ? (i64)((u64)(u32)m->a | (u64)(u32)m->b << 32) : m->a;
                if (m->value.at != 0)
                    TRY(vm_run(&c, m->value, &v));
                if (m->is_dice && t->dry) {
                    if (t->n_terms < MAX_TERMS)
                        t->terms[t->n_terms++] = (dnd_term){.def = def, .dice = (i16)dice_signed(v),
                                                            .sides = (i16)dice_sides(v)};
                } else if (m->is_dice) {
                    i32 r = 0;
                    TRY(roll_dice(s, t->roller, "bonus", v, &r));
                    test_term(t, def, nullptr, r, dice_signed(v), dice_sides(v));
                } else {
                    test_term(t, def, nullptr, sat_i32(v), 0, 0);
                }
                break;
            }
            default: break;
            }
        }
    }
    return DND_OK;
}

static status collect_all(session *s, test_ctx *t, atk_ctx *atk, use_ctx *use)
{
    static const stat_id own[] = {[TEST_ATTACK] = ST_ATTACK, [TEST_SAVE] = ST_SAVE,
                                  [TEST_CHECK] = ST_CHECK, [TEST_INIT] = ST_INIT,
                                  [TEST_DEATH] = ST_DEATH_SAVE};
    for (u8 role = 0; role < 2; role++) {
        const ent_id who = role == 0 ? t->roller : t->opponent;
        if (who == 0)
            continue;
        TRY(collect(s, t, atk, use, who, role, own[t->kind]));
        TRY(collect(s, t, atk, use, who, role, ST_D20));
        if (t->kind == TEST_INIT) // Initiative is a Dexterity check
            TRY(collect(s, t, atk, use, who, role, ST_CHECK));
        if (t->kind == TEST_DEATH) // ... and a Death Saving Throw is a saving throw
            TRY(collect(s, t, atk, use, who, role, ST_SAVE));
        if (t->concentration)
            TRY(collect(s, t, atk, use, who, role, ST_CONCENTRATION));
    }
    if (t->kind == TEST_CHECK)
        TRY(collect(s, t, atk, use, t->roller, 0, ST_MIN_D20));
    return DND_OK;
}

static void weather_and_armor(session *s, test_ctx *t)
{
    ent *e = E(s, t->roller);
    if (e == nullptr)
        return;
    if (t->kind == TEST_CHECK && t->skill == db_index(s->db, s->db->wk.perception) && in_heavy_rain(s, e))
        t->dis++;
    if (e->monster != 0 || t->kind == TEST_DEATH)
        return;
    const item *worn = item_get(&s->w, equipped(s, e, SLOT_ARMOR));
    if (worn == nullptr)
        return;
    def_id armor = 0;
    const item_def *d = weapon_of(s, worn, &armor);
    derive(s, e);
    if (!(e->d.armor_prof & (1u << d->armor)) && t->ability <= 1)
        t->dis++; // untrained: Disadvantage on Strength and Dexterity tests
    if (d->stealth_dis && !db_item(s->db, worn->def)->mithral && t->kind == TEST_CHECK &&
        t->skill == db_index(s->db, s->db->wk.stealth) &&
        db_item(s->db, worn->def)->rarity != RARITY_ARTIFACT)
        t->dis++;
}

status preview_test(session *s, test_ctx *t)
{
    t->dry = true;
    weather_and_armor(s, t);
    return collect_all(s, t, nullptr, nullptr);
}

i32 test_edge(const test_ctx *t)
{
    return (t->adv > 0 && !t->no_adv) - (t->dis > 0 && !t->no_dis);
}

void settle_outcome(test_ctx *t, const atk_ctx *atk)
{
    t->total = t->d20 + t->bonus;
    if (t->forced)
        return;
    if (atk != nullptr) {
        t->success = t->d20 == 20 || (t->d20 != 1 && t->total >= t->dc);
        if (t->auto_succeed)
            t->success = true;
        if (t->auto_fail)
            t->success = false;
        return;
    }
    t->success = t->natural && (t->d20 == 1 || t->d20 == 20) ? t->d20 == 20 : t->total >= t->dc;
}

void report_test(session *s, const test_ctx *t, bool revised)
{
    static const char *const names[] = {"attack", "save", "check", "initiative", "death_save"};
    if (t->quiet)
        return;
    const i32 adv = test_edge(t);
    emit_event(s, &(dnd_event){
                      .type = DND_EV_D20_TEST,
                      .cause = t->cause,
                      .terms = t->terms,
                      .term_count = t->n_terms,
                      .u.d20_test = {.kind = names[t->kind],
                                     .who = t->roller,
                                     .against = t->opponent,
                                     .ability = t->ability != NO_INDEX
                                                    ? s->db->enum_def[K_ABILITY][t->ability]
                                                    : 0,
                                     .skill = t->skill != NO_INDEX ? s->db->enum_def[K_SKILL][t->skill]
                                                                   : t->tool,
                                     .d20 = t->d20,
                                     .other = t->other,
                                     .advantage = adv,
                                     .total = t->total,
                                     .target_number = t->dc,
                                     .success = t->success,
                                     .revised = revised}});
}

status reroll_d20(session *s, test_ctx *t, bool advantage)
{
    if (!t->rolled)
        return DND_OK;
    i32 r = 0;
    TRY(roll_die(s, t->roller, "reroll", 20, &r));
    // Only one die may be rerolled; the lower one is always the right choice.
    if (advantage) { // a completely new roll
        i32 q = 0;
        TRY(roll_die(s, t->roller, "reroll", 20, &q));
        t->d20 = imax(r, q);
        t->other = imin(r, q);
    } else if (test_edge(t) > 0) {
        const i32 high = imax(t->d20, t->other);
        t->other = imin(high, r);
        t->d20 = imax(high, r);
    } else if (test_edge(t) < 0) {
        const i32 high = imax(t->d20, t->other);
        t->other = imax(high, r);
        t->d20 = imin(high, r);
    } else {
        t->other = t->d20;
        t->d20 = r;
    }
    t->d20 = imax(t->d20, t->min_d20);
    t->rerolls++;
    return DND_OK;
}

static status fire_test(session *s, test_ctx *t, atk_ctx *atk, use_ctx *use, event_id generic,
                        event_id specific)
{
    fire_args a = {.role = {t->roller, t->opponent != t->roller ? t->opponent : 0},
                   .ctx = {.s = s, .test = t, .atk = atk, .use = use}};
    TRY(fire(s, generic, &a));
    settle_outcome(t, atk);
    TRY(fire(s, specific, &a));
    if (t->rolled)
        settle_outcome(t, atk);
    return DND_OK;
}

// Of a hundred attempts, how many succeed; certain is only what is.
static i32 percent_of(const test_ctx *t, const atk_ctx *atk, i32 sides)
{
    test_ctx probe = *t;
    i64 good = 0;
    for (i32 face = 1; face <= sides; face++) {
        probe.d20 = imax(face, t->min_d20);
        settle_outcome(&probe, atk);
        good += probe.success;
    }
    const i64 bad = sides - good, all = (i64)sides * sides;
    good = test_edge(t) > 0 ? all - bad * bad : test_edge(t) < 0 ? good * good : good * sides;
    if (atk == nullptr && t->auto_fail != t->auto_succeed)
        return t->auto_succeed ? 100 : 0;
    return good == 0 ? 0 : good == all ? 100 : iclamp((i32)((good * 200 + all) / (2 * all)), 1, 99);
}

// Looking ahead: the chance is noted, and it turns out well for the side of whoever is acting.
static status foresee(session *s, test_ctx *t, atk_ctx *atk, use_ctx *use, event_id generic, event_id specific)
{
    static const char *const kinds[] = {[TEST_ATTACK] = "attack", [TEST_SAVE] = "save", [TEST_CHECK] = "check",
                                        [TEST_INIT] = "initiative", [TEST_DEATH] = "death_save"};
    const i32 percent = percent_of(t, atk, t->kind == TEST_INIT ? option(s, "initiative_die") : 20);
    const ent *who = E(s, t->roller), *actor = E(s, s->foreseer);
    TRY(vec_push(&s->alloc, &s->chances,
                 ((dnd_chance){.kind = kinds[t->kind], .who = t->roller, .against = t->opponent, .cause = t->cause,
                               .percent = percent, .advantage = isign(test_edge(t)), .bonus = t->bonus,
                               .target_number = t->dc})));
    const bool ours = who == nullptr || actor == nullptr || who->team == actor->team;
    t->success = percent == 100 || (ours && percent > 0);
    t->d20 = 10;
    t->total = t->success ? imax(t->d20 + t->bonus, t->dc) : imin(t->d20 + t->bonus, t->dc - 1);
    t->rolled = t->forced = true;
    const bool so = t->success;
    fire_args a = {.role = {t->roller, t->opponent != t->roller ? t->opponent : 0},
                   .ctx = {.s = s, .test = t, .atk = atk, .use = use}};
    TRY(fire(s, generic, &a));
    TRY(fire(s, specific, &a));
    t->success = so;
    return DND_OK;
}

status run_test(session *s, test_ctx *t, atk_ctx *atk, use_ctx *use)
{
    static const struct {
        event_id roll, rolled;
    } events[] = {
        [TEST_ATTACK] = {EV_ATTACK_ROLL, EV_ATTACK_ROLLED},
        [TEST_SAVE] = {EV_SAVE_ROLL, EV_SAVE_ROLLED},
        [TEST_CHECK] = {EV_CHECK_ROLL, EV_CHECK_ROLLED},
        [TEST_INIT] = {EV_INIT_ROLL, EV_INIT_ROLLED},
        [TEST_DEATH] = {EV_DEATH_ROLL, EV_DEATH_ROLLED},
    };
    const i32 die = t->kind == TEST_INIT ? iclamp(option(s, "initiative_die"), 1, 100) : 20;
    t->natural = (t->kind == TEST_CHECK || t->kind == TEST_SAVE) && option(s, "natural_checks") != 0;
    weather_and_armor(s, t);
    TRY(collect_all(s, t, atk, use));
    TRY(fire_test(s, t, atk, use, EV_D20_ROLL, events[t->kind].roll));
    if (s->foresees)
        return foresee(s, t, atk, use, EV_D20_ROLLED, events[t->kind].rolled);
    if (t->auto_fail && !t->auto_succeed && atk == nullptr) {
        t->success = false;
        t->total = 0;
        report_test(s, t, false);
        // Legendary Resistance and the like can still turn an automatic failure around.
        const bool was = t->success;
        TRY(fire_test(s, t, atk, use, EV_D20_ROLLED, events[t->kind].rolled));
        t->success = t->forced ? t->success : false;
        if (t->success != was)
            report_test(s, t, true);
        return DND_OK;
    }
    if (t->auto_succeed && !t->auto_fail && atk == nullptr) {
        t->success = true;
        report_test(s, t, false);
        return DND_OK;
    }
    TRY(roll_die(s, t->roller, "d20", die, &t->d20));
    if (test_edge(t) != 0) {
        TRY(roll_die(s, t->roller, "d20", die, &t->other));
        if ((test_edge(t) > 0) == (t->other > t->d20)) {
            const i32 swap = t->d20;
            t->d20 = t->other;
            t->other = swap;
        }
    }
    t->d20 = imax(t->d20, t->min_d20);
    t->rolled = true;
    settle_outcome(t, atk);
    report_test(s, t, false);
    const i32 before = t->total, shown = t->d20;
    const bool won = t->success;
    TRY(fire_test(s, t, atk, use, EV_D20_ROLLED, events[t->kind].rolled));
    ent *e = E(s, t->roller);
    if (!t->success && !t->forced && e != nullptr && e->inspired && t->kind != TEST_INIT) {
        bool yes = false;
        TRY(ask_confirm(s, t->roller, "heroic_inspiration", 0, t->opponent, &yes));
        if (yes) {
            e->inspired = false;
            TRY(reroll_d20(s, t, false));
            settle_outcome(t, atk);
        }
    }
    if (t->total != before || t->d20 != shown || t->success != won)
        report_test(s, t, true);
    return DND_OK;
}

// --- saving throws and checks ----------------------------------------------------------------------------------------
// "If something gives you Heroic Inspiration and you already have it, you can give it to a player character in your
// group who lacks it."
status give_inspiration(session *s, ent_id who, def_id cause, bool *gained)
{
    constexpr u32 MAX_FRIENDS = 32;
    const ent *e = E(s, who);
    ent_id to = who;
    if (e == nullptr)
        return DND_OK;
    if (e->inspired) {
        dnd_option friends[MAX_FRIENDS + 1];
        u32 n = 0;
        FOR_ROWS(&s->w, TB_ENT, ent, f)
            if (f->pc && !f->dead && !f->inspired && is_ally(s, e, f) && n < MAX_FRIENDS)
                friends[n++] = (dnd_option){.label = session_text(s, sv_from(f->name)), .entity = f->h.id};
        if (n == 0)
            return DND_OK;
        friends[n++] = (dnd_option){.label = "decline"};
        u32 pick = 0;
        TRY(ask_option(s, who, "pass_on_inspiration", cause, friends, n, &pick));
        to = friends[pick].entity;
    }
    if (to == 0)
        return DND_OK;
    E(s, to)->inspired = true;
    *gained = true;
    note(s, to, "heroic_inspiration_gained", cause, 0);
    return DND_OK;
}

// "If you don't want to resist the effect, you can choose to fail the save without rolling." Nobody wants to be asked
// that about every fireball: the option decides how often.
static status gives_in(session *s, const save_req *r, bool *yes)
{
    const i32 when = option(s, "ask_to_fail_saves"); // 0 never, 1 harmless effects of allies, 2 always
    const ent *by = E(s, r->source), *e = E(s, r->who);
    const bool harmful = r->harmful ||
                         (r->use != nullptr && r->use->act != nullptr && (r->use->act->flags & AF_DAMAGES));
    const bool friendly = by != nullptr && by != e && is_ally(s, by, e);
    if (when == 0 || (when == 1 && (!friendly || harmful)))
        return DND_OK;
    return ask_confirm(s, r->who, "fail_save", r->cause, r->source, yes);
}

status saving_throw(session *s, const save_req *r, bool *ok, i32 *margin)
{
    const ent_id who = r->who;
    const u32 ability = r->ability;
    use_ctx *use = r->use;
    ent *e = E(s, who);
    if (e == nullptr) {
        *ok = true;
        return DND_OK;
    }
    if (r->dc <= 0 && !r->open) // it would always succeed: the DC got lost on the way
        return refuse(s, DND_E_SCRIPT, "save_without_dc", r->cause, who, 0);
    if (e->kind == ENT_OBJECT) { // no ability scores: every save fails
        *ok = false;
        return DND_OK;
    }
    bool willing = false;
    TRY(gives_in(s, r, &willing));
    if (willing) {
        *ok = false;
        if (margin != nullptr)
            *margin = -r->dc;
        note(s, who, "failed_the_save_willingly", r->cause, 0);
        return DND_OK;
    }
    test_ctx t = {.kind = TEST_SAVE, .roller = who, .opponent = r->source, .ability = (u8)ability,
                  .skill = NO_INDEX, .dc = r->dc, .cause = r->cause, .magic = r->magic, .spell = r->spell,
                  .against = r->against, .adv = imax(r->adv, 0), .dis = imax(-r->adv, 0)};
    (void)save_bonus(s, e, ability, &t);
    if (use != nullptr) {
        if (ability == 1 && use->act != nullptr && !(use->act->flags & AF_NO_COVER)) {
            const ent *actor = E(s, use->actor) != nullptr ? begins_at(s, use, E(s, use->actor)) : nullptr;
            const bool from_area = use->has_point && use->act->tgt.kind == TGT_AREA &&
                                   !use->act->tgt.area.from_self;
            if (actor != nullptr && actor->h.id != who) {
                const u8 cover = cover_between(s, from_area ? use->point : actor->pos,
                                               from_area ? 0 : actor->h.id, e);
                if (cover == 1 || cover == 2)
                    test_term(&t, 0, "cover", cover == 1 ? 2 : 5, 0, 0);
            }
        }
        if (use->heightened == who)
            t.dis++;
        for (u32 i = 0; i < use->n; i++)
            if (use->targets[i] == who && (use->protected_mask & bit64(i)))
                t.auto_succeed = true;
    }
    TRY(run_test(s, &t, nullptr, use));
    *ok = t.success;
    if (margin != nullptr)
        *margin = t.total - t.dc;
    return DND_OK;
}

status ability_check(session *s, ent_id who, u32 ability, u32 skill, def_id tool, i32 dc, ent_id opponent,
                     def_id cause, i32 adv, bool *ok, i32 *total)
{
    ent *e = E(s, who);
    if (e == nullptr || e->kind == ENT_OBJECT) {
        *ok = false;
        return DND_OK;
    }
    const def_id task = db_def(s->db, tool)->kind == K_TAG ? tool : 0;
    if (task != 0)
        tool = 0;
    if (ability == NO_INDEX && skill != NO_INDEX)
        ability = DB_GET(s->db, skill, s->db->enum_def[K_SKILL][skill])->ability;
    if (ability == NO_INDEX && tool != 0)
        ability = db_item(s->db, tool)->tool_ability;
    test_ctx t = {.kind = TEST_CHECK, .roller = who, .opponent = opponent, .ability = (u8)ability,
                  .skill = (u8)skill, .tool = tool, .dc = dc, .cause = cause, .task = task};
    t.adv = adv > 0 ? adv : 0;
    t.dis = adv < 0 ? -adv : 0;
    t.social = opponent != 0 && ability == 5;
    (void)check_bonus(s, e, ability, skill, tool, &t);
    TRY(run_test(s, &t, nullptr, nullptr));
    *ok = t.success;
    if (total != nullptr)
        *total = t.total;
    return DND_OK;
}
