// The world between fights: time, rests, travel, survival, crafting, random tables.
#include "engine/session.h"

constexpr i64 HOUR = 3'600;
constexpr i64 DAY = 86'400;
constexpr i64 DAWN = 6 * HOUR;
constexpr i64 DUSK = 18 * HOUR;
constexpr i64 TEN_MINUTES = 600;

// --- daily needs -----------------------------------------------------------------------------------------------------
i32 food_needed(session *s, ent *e) // as many tenths of a gallon of water
{
    static const i16 need[] = {3, 10, 10, 40, 160, 640};
    return need[size_of(s, e)];
}

static status end_of_day(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (option(s, "survival") != 0 && e->pc && !e->dead && !has_tagged_effect(s, e, "fasts_safely")) {
        const i32 need = food_needed(s, e);
        if (e->water_today * 2 < need)
            TRY(add_exhaustion(s, who, 1, db_find(s->db, K_EFFECT, "dehydration")));
        e = E(s, who);
        if (e == nullptr || e->dead)
            return DND_OK;
        const def_id hunger = db_find(s->db, K_EFFECT, "malnutrition");
        if (e->food_today == 0) {
            if (++e->hungry_days >= 5)
                TRY(add_exhaustion(s, who, 1, hunger));
        } else if (e->food_today * 2 < need) {
            bool ok = false;
            TRY(saving_throw(s, &(save_req){.who = who, .ability = 2, .dc = 10, .cause = hunger}, &ok, nullptr));
            if (!ok)
                TRY(add_exhaustion(s, who, 1, hunger));
        } else {
            e->hungry_days = 0;
        }
        e = E(s, who);
        if (e != nullptr)
            e->food_today = e->water_today = 0;
    }
    return eff_saves(s, who, SAVE_DAY);
}

// --- breathing -------------------------------------------------------------------------------------------------------
static bool can_breathe(session *s, ent *e)
{
    if (has_flag(s, e, FL_NO_BREATH) || e->pos.map == 0 || e->pos.map >= MAX_MAPS)
        return true;
    const terrain_def *t = terrain_at(s, e->pos);
    const bool under = map_info(&s->w, e->pos.map)->underwater;
    const bool afloat = t != nullptr && t->liquid && e->pos.z <= height_at(s, e->pos) && !has_flag(s, e, FL_WATER_WALK);
    // Anybody can swim at the surface; the helpless sink.
    const bool air = !under && !(afloat && t->deep && has_flag(s, e, FL_CANT_ACT));
    return (air && !has_flag(s, e, FL_BREATHE_AIR_NOT)) || ((under || afloat) && has_flag(s, e, FL_BREATHE_WATER));
}

// Air lasts for 1 minute plus 1 per point of the Constitution modifier, at least 30 seconds. After that
// every 6 seconds cost a level of Exhaustion, all of which end with the first breath.
status breathe(session *s, ent_id who, i64 seconds)
{
    ent *e = E(s, who);
    const def_id drowning = db_find(s->db, K_EFFECT, "drowning");
    if (e == nullptr || e->dead || e->kind == ENT_OBJECT || drowning == 0)
        return DND_OK;
    if (can_breathe(s, e)) {
        e->breath = -1;
        return eff_remove_def(s, who, drowning, nullptr);
    }
    if (e->breath < 0) {
        const i32 held = imax(60 * (1 + ability_mod(s, e, 2)), 30);
        e->breath = stat_value(s, e, ST_BREATH, 0, held, nullptr, nullptr);
    }
    const i64 over = seconds - e->breath;
    e->breath = (i32)i64_max(-over, 0);
    if (over <= 0)
        return DND_OK;
    eff_id id = eff_find(s, e, drowning, 0);
    if (id == 0)
        TRY(eff_apply(s, who, &(apply_args){.def = drowning, .source = who, .no_cast = true}, &id));
    for (i64 n = (over + 5) / 6; n > 0; n--) {
        effect *f = eff_get(&s->w, id);
        e = E(s, who);
        if (f == nullptr || e == nullptr || e->dead)
            break;
        f->vars[0]++; // levels to give back
        TRY(add_exhaustion(s, who, 1, drowning));
    }
    return DND_OK;
}

// --- the clock -------------------------------------------------------------------------------------------------------
static bool somebody_counts_minutes(session *s)
{
    const u32 hook = hook_id(EV_TEN_MINUTES, 0);
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (db_effect(s->db, f->def)->hook_mask[hook / 64] & bit64(hook % 64))
            return true;
    return false;
}

static status each_creature(session *s, event_id ev)
{
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (!e->dead && e->kind == ENT_CREATURE)
            TRY(fire_simple(s, ev, e->h.id));
    return DND_OK;
}

// Effects that count days do so from the moment they began.
static bool counts_days(const session *s, const effect *f)
{
    const u32 hid = hook_id(EV_DAY, 0);
    return (db_effect(s->db, f->def)->hook_mask[hid / 64] & bit64(hid % 64)) != 0;
}

static status another_day(session *s)
{
    const u32 hid = hook_id(EV_DAY, 0);
    const i64 now = s->w.hdr->time;
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        if ((f->state & EFS_ENDING) || now == f->since || (now - f->since) % DAY != 0 || !counts_days(s, f))
            continue;
        const ent *e = E(s, f->owner);
        if (e != nullptr && !e->dead) {
            const rctx c = ctx_for_effect(s, f);
            TRY(run_effect_hooks(s, f->h.id, hid, &c));
        }
    }
    return DND_OK;
}

static status dying_and_stable(session *s, bool *urgent)
{
    *urgent = false;
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (e->dead || e->hp > 0 || !e->pc)
            continue;
        if (!e->stable) {
            TRY(death_save(s, e->h.id));
            *urgent |= !e->dead && !e->stable && e->hp <= 0;
        } else if (e->stable_until <= s->w.hdr->time) {
            TRY(heal(s, e->h.id, e->h.id, 1, 0, false, nullptr));
        }
    }
    return DND_OK;
}

status pass_time(session *s, i64 seconds)
{
    world_hdr *h = s->w.hdr;
    if (seconds <= 0)
        return DND_OK;
    if (h->combat.active)
        return refuse(s, DND_E_STATE, "not_during_combat", 0, 0, 0);
    for (i64 left = seconds; left > 0;) {
        bool dying = false;
        FOR_ROWS(&s->w, TB_ENT, ent, e)
            dying |= e->pc && !e->dead && e->hp <= 0 && !e->stable;
        // Advance to the next moment at which something can happen.
        const i64 beat = somebody_counts_minutes(s) ? TEN_MINUTES : HOUR;
        i64 step = i64_min(left, beat - h->time % beat);
        FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
            if (f->expires > h->time)
                step = i64_min(step, f->expires - h->time);
            if (counts_days(s, f))
                step = i64_min(step, DAY - (h->time - f->since) % DAY);
        }
        if (dying)
            step = i64_min(step, 6);
        h->time += step;
        h->turn_no++;
        left -= step;
        TRY(burn_items(s, step));
        TRY(eff_expire_time(s));
        TRY(another_day(s));
        TRY(dying_and_stable(s, &dying));
        FOR_ROWS(&s->w, TB_ENT, ent, b)
            TRY(breathe(s, b->h.id, step));
        if (beat == TEN_MINUTES && h->time % TEN_MINUTES == 0)
            TRY(each_creature(s, EV_TEN_MINUTES));
        if (h->time % HOUR != 0)
            continue;
        TRY(each_creature(s, EV_HOUR));
        TRY(bonds_fade(s));
        if (h->time % DAY == DAWN) {
            TRY(each_creature(s, EV_DAWN));
            FOR_ROWS(&s->w, TB_EFFECT, effect, f)
                renew_hooks(s, f, PER_DAWN);
            FOR_ROWS(&s->w, TB_ENT, ent, e) {
                TRY(recharge_uses(s, e, PER_DAWN));
                TRY(eff_expire_until(s, e->h.id, UNTIL_DAWN));
            }
            TRY(recharge_items(s, PER_DAWN));
        }
        if (h->time % DAY == DUSK)
            TRY(recharge_items(s, PER_DUSK));
        if (h->time % DAY == 0) {
            TRY(each_creature(s, EV_MIDNIGHT));
            FOR_ROWS(&s->w, TB_ENT, ent, e)
                if (!e->dead && e->kind == ENT_CREATURE)
                    TRY(end_of_day(s, e->h.id));
        }
    }
    EMIT(s, TIME_PASSED, time_passed, 0, .seconds = sat_i32(seconds), .day = (i32)(h->time / DAY),
         .second_of_day = (i32)(h->time % DAY));
    return DND_OK;
}

// --- rests -----------------------------------------------------------------------------------------------------------
static status rest_party(session *s, const dnd_command *c, ent_id *list, u32 *n)
{
    *n = 0;
    if (s->w.hdr->combat.active)
        return refuse(s, DND_E_STATE, "not_during_combat", 0, 0, 0);
    if (c->target_count == 0 && c->actor != 0)
        list[(*n)++] = c->actor;
    for (u32 i = 0; i < c->target_count && *n < 64; i++)
        list[(*n)++] = c->targets[i];
    if (c->target_count == 0 && c->actor == 0)
        FOR_ROWS(&s->w, TB_ENT, ent, e)
            if (e->pc && !e->dead && *n < 64)
                list[(*n)++] = e->h.id;
    for (u32 i = 0; i < *n; i++) {
        const ent *e = E(s, list[i]);
        if (e == nullptr || e->dead)
            return refuse(s, DND_E_TARGET, "cannot_rest", 0, list[i], 0);
        if (e->hp < 1)
            return refuse(s, DND_E_REQUIREMENT, "needs_at_least_one_hit_point", 0, list[i], 0);
    }
    return *n > 0 ? DND_OK : refuse(s, DND_E_ARG, "nobody_rests", 0, 0, 0);
}

static status spend_hit_dice(session *s, ent_id who)
{
    const i32 share = iclamp(option(s, "short_rest_heals"), 0, 100); // instead of rolling
    ent *tired = share > 0 ? E(s, who) : nullptr;
    if (tired != nullptr)
        return heal(s, who, who, max_hp(s, tired) * share / 100, 0, false, nullptr);
    for (;;) {
        ent *e = E(s, who);
        if (e == nullptr || e->hp >= max_hp(s, e))
            return DND_OK;
        // Largest dice first.
        i32 die = 0;
        u32 from = 0;
        if (e->monster != 0) {
            const monster_def *m = db_monster(s->db, e->monster);
            if (e->monster_hd_used < dice_n(m->hp))
                die = dice_sides(m->hp);
        } else {
            for (u32 i = 0; i < e->n_cls; i++) {
                const i32 d = DB_GET(s->db, class, e->cls[i].cls)->hit_die;
                if (e->cls[i].hd_used < e->cls[i].level && d > die) {
                    die = d;
                    from = i;
                }
            }
        }
        if (die == 0)
            return DND_OK;
        bool yes = false;
        TRY(ask_confirm(s, who, "spend_hit_die", 0, 0, &yes));
        if (!yes)
            return DND_OK;
        i32 r = die;
        if (!has_tagged_effect(s, e, "maximizes_hit_dice")) // Potion of Vitality
            TRY(roll_die(s, who, "hit_die", die, &r));
        e = E(s, who);
        if (e->monster != 0)
            e->monster_hd_used++;
        else
            e->cls[from].hd_used++;
        const i32 n = stat_value(s, e, ST_HIT_DIE, 0, imax(r + ability_mod(s, e, 2), 1), nullptr, nullptr);
        TRY(heal(s, who, who, n, 0, false, nullptr));
    }
}

static status finish_study(session *s, ent_id who)
{
    ent *e = E(s, who);
    const item_id bond = e->attuning, study = e->studying;
    e->attuning = e->studying = 0;
    if (study != 0) // the same Short Rest can't serve both purposes
        return identify_now(s, who, study);
    return bond != 0 && item_get(&s->w, bond) != nullptr ? attune_now(s, who, bond) : DND_OK;
}

status rest_benefits(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || has_tagged_effect(s, e, "no_short_rest"))
        return DND_OK;
    TRY(spend_hit_dice(s, who));
    e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    e->last_short_rest = s->w.hdr->time;
    for (u32 i = 0; i < e->n_cls; i++)
        e->cls[i].exchanged = false;
    e->pact_used = 0;
    TRY(recharge_uses(s, e, PER_SHORT));
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->owner == who)
            renew_hooks(s, f, PER_SHORT);
    TRY(eff_expire_until(s, who, UNTIL_SHORT_REST));
    TRY(eff_remove_def(s, who, s->db->wk.knocked_out, nullptr));
    return fire_simple(s, EV_SHORT_REST, who);
}

status short_rest(session *s, const dnd_command *c)
{
    ent_id list[64];
    u32 n = 0;
    TRY(rest_party(s, c, list, &n));
    const i32 most = option(s, "short_rests"), minutes = iclamp(option(s, "short_rest_minutes"), 0, 1'440);
    for (u32 i = 0; i < n && most > 0; i++)
        if (E(s, list[i])->short_rests >= most)
            return refuse(s, DND_E_NO_USES, "no_short_rest_left", 0, list[i], most);
    for (u32 i = 0; i < n; i++)
        EMIT(s, REST, rest, 0, .who = list[i], .kind = "short");
    if (minutes > 0)
        TRY(pass_time(s, (i64)minutes * 60));
    for (u32 i = 0; i < n; i++) {
        ent *e = E(s, list[i]);
        if (e == nullptr || e->dead)
            continue;
        e->short_rests += e->short_rests < UINT8_MAX;
        TRY(rest_benefits(s, list[i]));
        if (c->b != 0) // review picks that may change now
            TRY(review_choices(s, list[i], true, RENEW_REST));
        TRY(finish_study(s, list[i]));
        EMIT(s, REST, rest, 0, .who = list[i], .kind = "short", .finished = true);
    }
    return DND_OK;
}

static i32 night(session *s, ent *e)
{
    const i32 hours = option(s, "long_rest_hours");
    return (i32)HOUR * (has_tagged_effect(s, e, "trance") ? imin(hours, 4) : hours);
}

// Something interrupts a Long Rest: it is worth a Short Rest if it lasted an hour, and can be resumed at once;
// finishing it takes an hour longer for every interruption.
static status break_rest(session *s, ent *e, i32 slept)
{
    e->rest_left += (i32)HOUR - slept;
    e->rest_broken = s->w.hdr->time;
    note(s, e->h.id, "rest_interrupted", 0, e->rest_left);
    return slept >= HOUR ? rest_benefits(s, e->h.id) : DND_OK;
}

// A camp needs supplies. If those who rest carry enough between them, that much is used up, the least valuable first.
static status make_camp(session *s, const ent_id *list, u32 n, bool *enough)
{
    i32 need = option(s, "rest_supplies") * (i32)n;
    i64 have = 0;
    *enough = true;
    for (u32 i = 0; i < n && need > 0; i++)
        for (item_id id = E(s, list[i])->item_first; id != 0; id = item_get(&s->w, id)->next)
            have += (i64)item_get(&s->w, id)->qty * db_item(s->db, item_get(&s->w, id)->def)->supplies;
    *enough = have >= need;
    while (*enough && need > 0) {
        const item *least = nullptr;
        i32 worth = 0;
        for (u32 i = 0; i < n; i++)
            for (item_id id = E(s, list[i])->item_first; id != 0; id = item_get(&s->w, id)->next) {
                const item *k = item_get(&s->w, id);
                const i32 v = db_item(s->db, k->def)->supplies;
                if (v > 0 && (least == nullptr || v < worth)) {
                    least = k;
                    worth = v;
                }
            }
        const i32 taken = imin(least->qty, ceil_div(need, worth));
        need -= taken * worth;
        TRY(take_item(s, least->h.id, taken));
    }
    return DND_OK;
}

// Without supplies sleep restores half of everything at most.
static status rest_badly(session *s, ent_id who)
{
    ent *e = E(s, who);
    const i32 half = max_hp(s, e) / 2;
    if (e->hp < half)
        TRY(heal(s, who, who, half - e->hp, 0, false, nullptr));
    e = E(s, who);
    for (u32 lv = 1; lv < SPELL_LEVELS; lv++)
        e->slots_used[lv] = (u8)imax(e->slots_used[lv] - slots_max(s, e, lv) / 2, 0);
    e->last_short_rest = s->w.hdr->time;
    e->pact_used = 0;
    TRY(recharge_uses(s, e, PER_SHORT));
    TRY(eff_expire_until(s, who, UNTIL_SHORT_REST));
    TRY(fire_simple(s, EV_SHORT_REST, who));
    EMIT(s, REST, rest, 0, .who = who, .kind = "partial", .finished = true);
    return DND_OK;
}

status long_rest(session *s, const dnd_command *c)
{
    ent_id list[64];
    u32 n = 0;
    TRY(rest_party(s, c, list, &n));
    const i64 now = s->w.hdr->time, wait = iclamp(option(s, "long_rest_wait"), 0, 1'000) * HOUR;
    const bool resumes = c->c != 0;
    i32 need = 0;
    for (u32 i = 0; i < n; i++) {
        ent *e = E(s, list[i]);
        if (resumes && (e->rest_left == 0 || now - e->rest_broken > HOUR))
            return refuse(s, DND_E_STATE, "no_rest_to_resume", 0, list[i], 0);
        if (!resumes && e->last_long_rest > e->created && now - e->last_long_rest < wait)
            return refuse(s, DND_E_STATE, "rested_too_recently", 0, list[i],
                          (i32)((wait - (now - e->last_long_rest)) / 60));
        if (!resumes)
            e->rest_left = night(s, e);
        need = imax(need, e->rest_left);
        EMIT(s, REST, rest, 0, .who = list[i], .kind = "long");
    }
    const i32 slept = (i32)i64_min((i64)imax(c->a, 0) * HOUR, INT32_MAX);
    const bool broken = slept > 0 && slept < need;
    bool fed = true;
    if (!resumes && !broken)
        TRY(make_camp(s, list, n, &fed));
    TRY(pass_time(s, broken ? slept : need));
    for (u32 i = 0; i < n; i++) {
        const ent_id who = list[i];
        ent *e = E(s, who);
        if (e == nullptr || e->dead)
            continue;
        if (broken && slept < e->rest_left) {
            TRY(break_rest(s, e, slept));
            continue;
        }
        e->rest_left = 0;
        if (!fed) {
            TRY(rest_badly(s, who));
            continue;
        }
        e->short_rests = 0;
        if (has_tagged_effect(s, e, "no_long_rest")) {
            note(s, who, "rest_brings_no_relief", 0, 0);
            TRY(fire_simple(s, EV_BAD_REST, who));
            continue;
        }
        const bool restless = has_tagged_effect(s, e, "restless");
        if (!has_tagged_effect(s, e, "maximum_stays_reduced"))
            e->hp_reduced = 0;
        mark_dirty(s, e);
        const i32 lost = max_hp(s, e) - e->hp;
        mark_dirty(s, e);
        set_temp_hp(s, e, 0);
        for (u32 k = 0; k < e->n_cls; k++) {
            e->cls[k].hd_used = 0;
            e->cls[k].exchanged = false;
        }
        e->monster_hd_used = 0;
        memset(e->slots_used, 0, sizeof e->slots_used);
        memset(e->slots_extra, 0, sizeof e->slots_extra);
        e->pact_used = 0;
        e->last_long_rest = s->w.hdr->time;
        e->travel_hours = 0;
        TRY(eff_expire_until(s, who, UNTIL_SHORT_REST));
        TRY(eff_expire_until(s, who, UNTIL_LONG_REST));
        FOR_ROWS(&s->w, TB_EFFECT, effect, f)
            if (f->owner == who)
                renew_hooks(s, f, PER_LONG);
        if (!restless) {
            TRY(heal(s, who, who, lost, 0, false, nullptr));
            TRY(add_exhaustion(s, who, -1, 0));
        }
        TRY(recharge_uses(s, E(s, who), PER_SHORT));
        TRY(recharge_uses(s, E(s, who), PER_LONG));
        TRY(eff_saves(s, who, SAVE_LONG_REST));
        TRY(fire_simple(s, EV_LONG_REST, who));
        e = E(s, who);
        if (e == nullptr)
            continue;
        TRY(finish_study(s, who));
        if (c->b != 0) { // review picks that may change after a Long Rest (Weapon Mastery, ...)
            TRY(review_choices(s, who, true, RENEW_LONG_REST));
            TRY(review_choices(s, who, true, RENEW_REST));
        }
        EMIT(s, REST, rest, 0, .who = who, .kind = "long", .finished = true);
    }
    return DND_OK;
}

// --- travel ----------------------------------------------------------------------------------------------------------
status travel(session *s, const dnd_command *c)
{
    static const char *const names[] = {"slow", "normal", "fast"};
    static const i32 thirds[] = {2, 3, 4};
    const vehicle_def *v = db_def(s->db, c->def2)->kind == K_VEHICLE ? DB_GET(s->db, vehicle, c->def2) : nullptr;
    const bool special = c->dir_x > 0; // Wind Walk, a Carpet of Flying: no terrain slows it down
    if (db_def(s->db, c->def)->kind != K_BIOME || c->target_count == 0)
        return refuse(s, DND_E_ARG, "needs_terrain_and_travelers", c->def, 0, 0);
    if (s->w.hdr->combat.active)
        return refuse(s, DND_E_STATE, "not_during_combat", 0, 0, 0);
    const biome_def *b = DB_GET(s->db, biome, c->def);
    i32 limit = special ? 2 : imin(b->pace + (c->c != 0 ? 1 : 0), 2); // a good road quickens the pace
    for (u32 i = 0; i < c->target_count; i++) {
        ent *e = E(s, c->targets[i]);
        if (e == nullptr || e->dead)
            return refuse(s, DND_E_TARGET, "cannot_travel", 0, c->targets[i], 0);
        const i32 base = e->species != 0 ? DB_GET(s->db, species, e->species)->speed : speed_of(s, e, MM_WALK);
        if (speed_of(s, e, MM_WALK) * 2 <= base && !special)
            limit = 0; // the slowest traveler sets the pace
    }
    const i32 pace = iclamp(c->a, 0, limit), hours = iclamp(c->b, 1, 24);
    bool lost = false;
    if (c->actor != 0 && b->navigate_dc > 0) {
        bool ok = false;
        TRY(ability_check(s, c->actor, 4, db_index(s->db, s->db->wk.survival), 0, b->navigate_dc, 0, c->def,
                          pace == 2 ? -1 : pace == 0 ? 1 : 0, &ok, nullptr));
        lost = !ok;
    }
    for (i32 h = 1; h <= hours; h++) {
        TRY(pass_time(s, HOUR));
        for (u32 i = 0; i < c->target_count; i++) {
            ent *e = E(s, c->targets[i]);
            if (e == nullptr || e->dead || v != nullptr) // passengers don't tire
                continue;
            const bool thin_air = has_tagged_effect(s, e, "thin_air"); // each hour counts as two
            e->travel_hours = (u8)imin(e->travel_hours + (thin_air ? 2 : 1), 200);
            if (e->travel_hours <= 8)
                continue;
            bool ok = false; // a forced march
            const save_req r = {.who = c->targets[i], .ability = 2, .dc = 10 + e->travel_hours - 8, .cause = c->def};
            TRY(saving_throw(s, &r, &ok, nullptr));
            if (!ok)
                TRY(add_exhaustion(s, c->targets[i], 1, c->def));
        }
    }
    if (c->d != 0 && c->actor != 0) { // foraging along the way
        bool ok = false;
        TRY(ability_check(s, c->actor, 4, db_index(s->db, s->db->wk.survival), 0, b->forage_dc, 0, c->def,
                          pace == 2 ? -1 : pace == 0 ? 1 : 0, &ok, nullptr));
        EMIT(s, CHECK_RESULT, check_result, c->def, .who = c->actor, .purpose = "forage", .success = ok);
    }
    forget_ammunition(s, 0); // it stays behind
    i32 feet = 0;
    TRY(roll_dice(s, 0, "encounter_distance", b->distance, &feet));
    note(s, c->actor, "encounter_distance", c->def, feet * 10);
    // On foot 3 miles an hour; by special movement a tenth of the Speed; vehicles have their own speed and no pace.
    const i32 mph10 = v != nullptr ? v->speed10 : (special ? c->dir_x : 30) * thirds[pace] / 3;
    const i32 gallop = c->dir_y != 0 && v == nullptr ? 1 : 0; // mounts cover twice the distance for one hour
    EMIT(s, TRAVELED, traveled, c->def, .miles_tenths = mph10 * (hours + gallop), .hours = hours,
         .pace = v != nullptr ? "vehicle" : names[pace], .lost = lost);
    return DND_OK;
}

status consume(session *s, const dnd_command *c)
{
    ent *e = E(s, c->actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, c->actor, 0);
    e->food_today = (i16)iclamp(e->food_today + c->a, 0, 30'000);
    e->water_today = (i16)iclamp(e->water_today + c->b, 0, 30'000);
    if (c->a > 0) { // a day of Rations covers a Medium creature
        const item_id food = find_item(s, e, s->db->wk.rations);
        if (food != 0)
            return take_item(s, food, imax(ceil_div(c->a, 10), 1));
    }
    return DND_OK;
}

// --- crafting --------------------------------------------------------------------------------------------------------
static bool tool_makes(session *s, def_id tool, def_id product)
{
    const item_def *t = db_item(s->db, tool);
    for (u32 i = 0; i < t->crafts.n; i++)
        if (t->crafts.p[i] == product)
            return true;
    return false;
}

static def_id tool_for(session *s, const item_def *d, def_id def, def_id base)
{
    const dnd_content *db = s->db;
    static const struct {
        enum item_cat cat;
        const char *tool;
    } magic[] = {{ITEM_POTION, "herbalism_kit"}, {ITEM_RING, "jewelers_tools"}, {ITEM_ROD, "woodcarvers_tools"},
                 {ITEM_SCROLL, "calligraphers_supplies"}, {ITEM_STAFF, "woodcarvers_tools"},
                 {ITEM_WAND, "woodcarvers_tools"}, {ITEM_WONDROUS, "tinkers_tools"}};
    if (d->rarity != RARITY_NONE && base == 0)
        for (u32 i = 0; i < countof(magic); i++)
            if (magic[i].cat == d->cat)
                return db_find(db, K_ITEM, magic[i].tool);
    const def_id product = base != 0 ? base : def;
    for (u32 i = 0; i < db->by_kind[K_ITEM].len; i++) {
        const def_id t = db->by_kind[K_ITEM].data[i];
        if (db_item(db, t)->cat == ITEM_TOOL && tool_makes(s, t, product))
            return t;
    }
    return 0;
}

static status craft_requirements(session *s, ent_id who, def_id tool, bool magic, const item_def *d)
{
    ent *e = E(s, who);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, who, 0);
    if (tool != 0 && !item_proficient(s, e, tool))
        return refuse(s, DND_E_REQUIREMENT, "needs_tool_proficiency", tool, who, 0);
    derive(s, e);
    if (magic && !(e->d.skill_prof & bit64(db_index(s->db, s->db->wk.arcana))))
        return refuse(s, DND_E_REQUIREMENT, "needs_arcana", 0, who, 0);
    for (u32 i = 0; magic && i < d->casts.n; i++)
        if (!find_spell(s, e, d->casts.p[i].spell).ok)
            return refuse(s, DND_E_NOT_PREPARED, "needs_spell_prepared", d->casts.p[i].spell, who, 0);
    return DND_OK;
}

static status make_item(session *s, const dnd_command *c, i64 cost, i32 days, item_id *made)
{
    const i32 workers = 1 + imin((i32)c->target_count, 1);
    days = ceil_div(days, workers);
    TRY(change_money(s, c->actor, -cost));
    if (c->c == 0) // c=1: the host tracks the working days itself
        TRY(pass_time(s, (i64)days * DAY));
    TRY(give_item(s, c->actor, c->def, c->def2, imax(db_item(s->db, c->def)->bundle, 1), made));
    EMIT(s, CRAFTED, crafted, 0, .who = c->actor, .item_type = c->def, .days = days, .cost_cp = sat_i32(cost));
    return DND_OK;
}

static status scribe(session *s, const dnd_command *c)
{
    static const struct {
        i32 days, gp;
    } table[] = {{1, 15}, {1, 25}, {3, 100}, {5, 150}, {10, 1'000}, {25, 1'500}, {40, 10'000},
                 {50, 12'500}, {60, 15'000}, {120, 50'000}};
    ent *e = E(s, c->actor);
    if (e == nullptr || db_def(s->db, c->def)->kind != K_SPELL)
        return refuse(s, DND_E_ARG, "not_a_spell", c->def, c->actor, 0);
    derive(s, e);
    if (!(e->d.skill_prof & bit64(db_index(s->db, s->db->wk.arcana))) &&
        !item_proficient(s, e, s->db->wk.calligraphers_supplies))
        return refuse(s, DND_E_REQUIREMENT, "needs_arcana_or_calligraphy", 0, c->actor, 0);
    const spell_access a = find_spell(s, e, c->def);
    if (!a.ok)
        return refuse(s, DND_E_NOT_PREPARED, "spell_not_prepared", c->def, c->actor, 0);
    const spell_def *sp = db_spell(s->db, c->def);
    dnd_command k = *c;
    k.def = s->db->wk.spell_scroll;
    k.def2 = 0;
    const i64 cost = (i64)table[sp->level].gp * 100 + (sp->consumed ? sp->material_cp : 0);
    item_id id = 0;
    TRY(make_item(s, &k, cost, table[sp->level].days, &id));
    item *i = item_get(&s->w, id);
    if (i != nullptr) {
        e = E(s, c->actor);
        i->spell = c->def;
        i->spell_level = sp->level;
        i->spell_dc = (i16)(a.ability != NO_INDEX ? spell_dc_of(s, e, a.ability) : 13);
        i->spell_atk = (i16)(a.ability != NO_INDEX ? spell_attack_of(s, e, a.ability) : 5);
    }
    return DND_OK;
}

// Assistants only need to know how to use the tool; the crafter needs it at hand.
static status has_the_tool(session *s, const ent *e, def_id tool)
{
    return find_item(s, e, tool) != 0 ? DND_OK : refuse(s, DND_E_REQUIREMENT, "needs_the_tool", tool, e->h.id, 0);
}

status craft(session *s, const dnd_command *c)
{
    static const struct {
        i32 days, gp;
    } magic[] = {{0, 0}, {5, 50}, {10, 200}, {50, 2'000}, {125, 20'000}, {250, 100'000}, {0, 0}};
    if (s->w.hdr->combat.active)
        return refuse(s, DND_E_STATE, "not_during_combat", 0, 0, 0);
    if (c->type == DND_CMD_SCRIBE)
        return scribe(s, c);
    if (db_def(s->db, c->def)->kind != K_ITEM)
        return refuse(s, DND_E_ARG, "not_an_item", c->def, c->actor, 0);
    const item_def *d = db_item(s->db, c->def);
    ent *maker = E(s, c->actor);
    def_id tool = tool_for(s, d, c->def, c->def2);
    if (tool == 0)
        return refuse(s, DND_E_REQUIREMENT, "cannot_be_crafted", c->def, c->actor, 0);
    if (maker == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, c->actor, 0);
    if (c->def == s->db->wk.healing_potion) { // brewed in a day by any herbalist
        TRY(craft_requirements(s, c->actor, s->db->wk.herbalism_kit, false, d));
        TRY(has_the_tool(s, maker, s->db->wk.herbalism_kit));
        return make_item(s, c, 2'500, 1, nullptr);
    }
    const def_id alchemy = db_find(s->db, K_ITEM, "alchemists_supplies");
    if (d->cat == ITEM_POTION && alchemy != 0 && find_item(s, maker, alchemy) != 0 &&
        item_proficient(s, maker, alchemy))
        tool = alchemy; // potions may be brewed either way
    TRY(has_the_tool(s, maker, tool));
    const bool is_magic = d->rarity != RARITY_NONE;
    TRY(craft_requirements(s, c->actor, tool, is_magic, d));
    for (u32 i = 0; i < c->target_count; i++)
        TRY(craft_requirements(s, c->targets[i], tool, is_magic, d));
    if (is_magic) {
        const i32 share = d->consumable && d->cat != ITEM_SCROLL ? 2 : 1;
        if (magic[d->rarity].days == 0)
            return refuse(s, DND_E_REQUIREMENT, "cannot_be_crafted", c->def, c->actor, 0);
        const i64 base = c->def2 != 0 ? imax(db_item(s->db, c->def2)->cost_cp, 0) : 0;
        return make_item(s, c, (i64)magic[d->rarity].gp * 100 / share + base,
                         ceil_div(magic[d->rarity].days, share), nullptr);
    }
    if (d->cost_cp < 0)
        return refuse(s, DND_E_REQUIREMENT, "cannot_be_crafted", c->def, c->actor, 0);
    return make_item(s, c, d->cost_cp / 2, imax(ceil_div(d->cost_cp, 1'000), 1), nullptr);
}

// --- tables ----------------------------------------------------------------------------------------------------------
status roll_table(session *s, ent_id who, def_id table, rctx *ctx, i32 *result, const table_row **row)
{
    const table_def *t = DB_GET(s->db, table, table);
    i32 r = result != nullptr ? *result : 0; // a result known beforehand
    if (r == 0)
        TRY(roll_dice(s, who, "table", t->dice, &r));
    const table_row *hit = nullptr;
    for (u32 i = 0; i < t->rows.n; i++)
        if (r >= t->rows.p[i].lo && r <= t->rows.p[i].hi)
            hit = &t->rows.p[i];
    if (result != nullptr)
        *result = r;
    if (row != nullptr)
        *row = hit;
    EMIT(s, TABLE_ROLLED, table_rolled, 0, .who = who, .table = table, .result = r,
         .text = hit != nullptr ? db_str(s->db, hit->text) : "");
    if (hit == nullptr)
        return DND_OK;
    if (hit->ref != 0 && db_def(s->db, hit->ref)->kind == K_ITEM) {
        i32 n = 1;
        if (hit->qty != 0)
            TRY(roll_dice(s, who, "quantity", hit->qty, &n));
        TRY(give_item(s, who, hit->ref, 0, n, nullptr));
    }
    if (hit->code.at != 0) {
        use_ctx u = {.actor = who, .ability = NO_INDEX, .n = 1, .targets = {who}};
        rctx c = ctx != nullptr ? *ctx : ctx_for_entity(s, who);
        if (c.use == nullptr)
            c.use = &u;
        TRY(vm_run(&c, hit->code, nullptr));
    }
    return DND_OK;
}
