// Derived statistics: everything on a character sheet or stat block that is computed, not stored.
#include "engine/session.h"

// --- effect iteration ------------------------------------------------------------------------------------------------
// What an area confers under a condition that may change.
bool zone_still_affects(session *s, effect *f)
{
    zone *z = zone_get(&s->w, f->zone);
    if (z == nullptr || !db_zone(s->db, z->def)->fickle)
        return true;
    f->state |= EFS_DORMANT; // keeps the condition from depending on itself
    const bool on = zone_affects(s, z, E(s, f->owner));
    f->state &= (u8)~EFS_DORMANT;
    return on;
}

eff_iter eff_begin(session *s, const ent *e)
{
    return (eff_iter){.s = s, .next = e->eff_first, .stat = -1};
}
eff_iter eff_begin_stat(session *s, const ent *e, stat_id st)
{
    return (eff_iter){.s = s, .next = e->eff_first, .stat = st};
}

const effect_def *eff_next(eff_iter *it, effect **f, def_id *def)
{
    session *s = it->s;
    if (it->conds != 0) { // conditions conferred by the current effect
        const i32 k = lowest_bit(it->conds);
        it->conds &= it->conds - 1;
        *f = it->f;
        *def = s->db->conditions[k];
        return db_effect(s->db, *def);
    }
    while (it->next != 0) {
        effect *e = eff_get(&s->w, it->next);
        if (e == nullptr)
            break;
        it->next = e->next;
        if (e->state & (EFS_DORMANT | EFS_OUTDONE))
            continue;
        const ent *owner = ent_get(&s->w, e->owner);
        if (owner != nullptr && owner->form != 0 &&
            ((e->state & EFS_ITEM) || ((e->state & EFS_PERMANENT) && !(owner->form_keep & FORM_KEEP_FEATURES))) &&
            !db_effect(s->db, e->def)->innate)
            continue; // another shape: gear melds into it, features stay behind unless kept
        const effect_def *d = db_effect(s->db, e->def);
        if (it->stat >= 0 && !(d->stats.w[it->stat / 64] & bit64((u32)it->stat % 64)))
            continue;
        const bool magical = (e->state & EFS_MAGICAL) != 0;
        if (magical && owner != nullptr && owner->null_magic > 0 && !flag_in(d->flags, FL_ANTIMAGIC))
            continue; // suppressed by an antimagic field
        const u64 immune = owner == nullptr ? 0
                                            : owner->d.cond_immune | (magical ? owner->d.cond_immune_magic : 0);
        if (d->cat == CAT_CONDITION && (immune & bit64(d->cond_index)))
            continue;
        if (d->lead != 0 && (immune & bit64(d->lead - 1)))
            continue;
        if (d->active.at != 0) {
            // Evaluated on every visit; the marker keeps the condition from depending on itself.
            e->state |= EFS_DORMANT;
            rctx c = ctx_for_effect(s, e);
            const bool on = vm_test(&c, d->active);
            e->state &= (u8)~EFS_DORMANT;
            if (!on)
                continue;
        }
        if ((e->state & EFS_ZONE) && !zone_still_affects(s, e))
            continue;
        it->f = e;
        it->conds = d->conditions & ~immune;
        if (d->cat == CAT_CONDITION)
            it->conds &= ~bit64(d->cond_index);
        *f = e;
        *def = e->def;
        return d;
    }
    return nullptr;
}

const monster_def *stat_block(session *s, ent *e)
{
    const def_id id = e->form != 0 ? e->form : e->monster;
    return id != 0 ? db_monster(s->db, id) : nullptr;
}

// --- derived facts ---------------------------------------------------------------------------------------------------
void mark_dirty(session *s, ent *e)
{
    e->d.valid = false;
    s->changes++;
}

bool mod_applies(session *s, const effect *f, const modifier *m, const rctx *c)
{
    if (m->when.at == 0)
        return true;
    rctx local = c != nullptr ? *c : ctx_for_effect(s, f);
    if (c != nullptr) {
        const rctx own = ctx_for_effect(s, f);
        local.self = own.self;
        local.source = own.source;
        local.eff = own.eff;
        local.item = own.item;
    }
    return vm_test(&local, m->when);
}

// Set element computed by a script: a type picked by the player or remembered by the effect.
static u64 picked_bit(session *s, const ent *e, const effect *f, const modifier *m)
{
    const i32 i = num_now(s, e->h.id, f->h.id, (num){.code = m->value});
    return i >= 0 && i < 64 ? bit64((u32)i) : 0;
}

void derive(session *s, ent *e)
{
    if (e->d.valid && (!e->d.fickle || e->d.seen == s->changes))
        return;
    const dnd_content *db = s->db;
    const monster_def *m = stat_block(s, e);
    // Marked valid first: `when` conditions evaluated below may ask for derived facts themselves.
    e->d = (derived){.valid = true, .seen = s->changes};
    if (m != nullptr) {
        e->d.cond_immune = m->cond_immune;
        e->d.languages = m->languages;
        if (m->hover)
            flag_add(&e->d.flags, FL_HOVER);
        e->d.armor_prof = 0xFF; // monsters are trained with the gear in their stat block
    }
    if (e->kind == ENT_OBJECT)
        e->d.cond_immune = UINT64_MAX;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
        if (flag_in(d->flags, FL_FREE_MOVE)) {
            e->d.unhindered = true;
            e->d.cond_immune_magic |= bit64(db_index(db, db->wk.paralyzed)) | bit64(db_index(db, db->wk.restrained));
        }
        for (u32 i = 0; i < d->mods.n; i++)
            if (d->mods.p[i].stat == ST_COND_IMMUNE && mod_applies(s, f, &d->mods.p[i], nullptr))
                e->d.cond_immune |= d->mods.p[i].sel;
    }

    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
        const bool magical = (f->state & EFS_MAGICAL) != 0;
        e->d.conditions |= d->conditions & ~(e->d.cond_immune | (magical ? e->d.cond_immune_magic : 0));
        flagset flags = d->flags;
        if (e->d.unhindered && magical)
            flags.w[FL_SPEED_ZERO / 64] &= ~bit64(FL_SPEED_ZERO % 64);
        flags_merge(&e->d.flags, flags);
        for (u32 w = 0; w < HOOK_WORDS; w++)
            e->d.hook_mask[w] |= d->hook_mask[w];
        if (d->max_stacks > 0 && def == db->wk.exhaustion)
            e->d.exhaustion = (u8)imax(e->d.exhaustion, f->stacks);
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *q = &d->mods.p[i];
            if (q->op != MOP_GRANT || !mod_applies(s, f, q, nullptr))
                continue;
            switch (q->stat) {
            case ST_PROF_SKILL: e->d.skill_prof |= q->sel; break;
            case ST_EXPERTISE: e->d.skill_expert |= q->sel; break;
            case ST_HALF_PROF: e->d.skill_half |= q->sel; break;
            case ST_PROF_SAVE: e->d.save_prof |= (u8)q->sel; break;
            case ST_PROF_ARMOR: e->d.armor_prof |= (u8)q->sel; break;
            case ST_LANGUAGE:
                e->d.languages |= q->value.at != 0 ? picked_bit(s, e, f, q) : q->sel;
                break;
            default: break;
            }
        }
    }
    for (u32 row = e->choice_first; row != 0;) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        row = k->next;
        switch (k->kind) {
        case CH_SKILL: e->d.skill_prof |= bit64(k->value); break;
        case CH_EXPERTISE: e->d.skill_expert |= bit64(k->value); break;
        case CH_SAVE: e->d.save_prof |= (u8)bit64(k->value); break;
        case CH_LANGUAGE: e->d.languages |= bit64(k->value); break;
        default: break;
        }
    }
    for (eff_id id = e->eff_first; id != 0; id = eff_get(&s->w, id)->next) {
        const effect *x = eff_get(&s->w, id);
        const zone *z = (x->state & EFS_ZONE) ? zone_get(&s->w, x->zone) : nullptr;
        e->d.fickle |= db_effect(db, x->def)->fickle || (z != nullptr && db_zone(db, z->def)->fickle);
    }
    derive_triggers(s, e);
}

bool has_flag(session *s, ent *e, enum flag_id f)
{
    derive(s, e);
    if (f == FL_CANT_ACT && e->hp <= 0 && !e->pc && e->kind == ENT_CREATURE)
        return true; // about to die
    return flag_in(e->d.flags, f);
}

bool has_cond(session *s, ent *e, def_id condition)
{
    derive(s, e);
    return (e->d.conditions & bit64(db_index(s->db, condition))) != 0;
}

// --- generic numeric statistics --------------------------------------------------------------------------------------
static i32 mod_value(session *s, const effect *f, const modifier *m)
{
    if (m->value.at == 0)
        return m->a;
    rctx c = ctx_for_effect(s, f);
    i64 v = 0;
    return vm_run(&c, m->value, &v) == DND_OK ? sat_i32(v) : 0;
}

static void add_term(dnd_term *terms, u32 *n, def_id def, const char *label, i32 value)
{
    if (terms != nullptr && *n < MAX_TERMS && value != 0)
        terms[(*n)++] = (dnd_term){.def = def, .label = label, .value = value};
}

// What depends on itself is taken for what it is without its modifiers.
static bool being_worked_out(const session *s, const ent *e, u32 stat, u32 sel)
{
    for (const open_stat *k = s->open; k != nullptr; k = k->outer)
        if (k->who == e->h.id && k->stat == stat && k->sel == sel)
            return true;
    return false;
}

i32 stat_value(session *s, ent *e, stat_id st, u32 sel_bit, i32 base, dnd_term *terms, u32 *n_terms)
{
    i32 v = base, add = 0, floor = INT32_MIN, cap = INT32_MAX, mul = 1, div = 1;
    if (being_worked_out(s, e, st, sel_bit))
        return base;
    const open_stat here = {.outer = s->open, .who = e->h.id, .stat = st, .sel = sel_bit};
    s->open = &here;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin_stat(s, e, st); (d = eff_next(&it, &f, &def)) != nullptr;) {
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *m = &d->mods.p[i];
            if (m->stat != st || (m->sel & bit64(sel_bit)) == 0 || m->is_dice ||
                !mod_applies(s, f, m, nullptr))
                continue;
            const i32 x = m->op == MOP_MUL ? 0 : mod_value(s, f, m);
            if (st == ST_SPEED && e->d.unhindered && (f->state & EFS_MAGICAL) &&
                (m->op == MOP_CAP || (m->op == MOP_ADD && x < 0) || (m->op == MOP_MUL && m->a < m->b)))
                continue; // magic can't slow it down
            switch (m->op) {
            case MOP_SET: v = st == ST_SIZE ? x : imax(v, x); break; // another shape may well be smaller
            case MOP_ADD:
                add += x;
                add_term(terms, n_terms, def, nullptr, x);
                break;
            case MOP_FLOOR: floor = imax(floor, x); break;
            case MOP_CAP: cap = imin(cap, x); break;
            case MOP_MUL:
                mul *= m->a;
                div *= m->b;
                break;
            default: break;
            }
        }
    }
    s->open = here.outer;
    v += add;
    v = (i32)((i64)v * mul / div);
    return imin(imax(v, floor), cap);
}

// --- abilities -------------------------------------------------------------------------------------------------------
i32 ability_score(session *s, ent *e, u32 a)
{
    if (a >= MAX_ABILITIES)
        return 10;
    i32 base = e->ability[a];
    if (e->form != 0 && !(a >= 3 && (e->form_keep & FORM_KEEP_MIND)))
        base = db_monster(s->db, e->form)->ability[a];
    return iclamp(stat_value(s, e, ST_ABILITY, a, base, nullptr, nullptr), 0, 30);
}

i32 ability_mod(session *s, ent *e, u32 a) { return floor_div(ability_score(s, e, a) - 10, 2); }

i32 prof_bonus(session *s, ent *e)
{
    i32 base;
    if (e->pb_fixed != 0)
        base = e->pb_fixed;
    else if (e->monster != 0)
        base = db_monster(s->db, e->monster)->pb;
    else
        base = 2 + (imax(e->level, 1) - 1) / 4;
    return stat_value(s, e, ST_PB, 0, base, nullptr, nullptr);
}

i32 class_level_of(session *s, ent *e, def_id cls)
{
    const defn *d = db_def(s->db, cls);
    if (d->kind == K_SUBCLASS)
        cls = ((const subclass_def *)d->data)->cls;
    else if (d->kind != K_CLASS)
        return e->level;
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == cls)
            return e->cls[i].level;
    return 0;
}

i32 xp_for_level(i32 level)
{
    static const i32 table[] = {0,       0,       300,     900,     2'700,   6'500,   14'000,
                                23'000,  34'000,  48'000,  64'000,  85'000,  100'000, 120'000,
                                140'000, 165'000, 195'000, 225'000, 265'000, 305'000, 355'000};
    return level <= 1 ? 0 : level > 20 ? 355'000 + (level - 20) * 30'000 : table[level];
}

// --- body ------------------------------------------------------------------------------------------------------------
i32 size_of(session *s, ent *e)
{
    const i32 base = e->form != 0 ? db_monster(s->db, e->form)->size : e->size;
    return iclamp(stat_value(s, e, ST_SIZE, 0, base, nullptr, nullptr), SZ_TINY, SZ_GARGANTUAN);
}

u8 type_of(session *, ent *e) { return e->ctype; }

i32 max_hp(session *s, ent *e)
{
    const def_id form = e->form;
    e->form = 0; // Hit Points stay the creature's own whatever its shape, bonuses of its features included
    i32 base = e->hp_base;
    if (e->monster == 0 && e->kind == ENT_CREATURE) // Constitution counts for every level
        base += ability_mod(s, e, 2) * e->level;
    const i32 v = stat_value(s, e, ST_MAX_HP, 0, base, nullptr, nullptr) - e->hp_reduced;
    e->form = form;
    return e->hp_reduced > 0 ? imax(v, 0) : imax(v, 1);
}

// What the AC of a stat block loses while the armor or the Shield among its gear is off, torn or gone.
static i32 missing_gear(session *s, ent *e, const monster_def *m, i32 dex)
{
    i32 loss = 0;
    for (u32 i = 0; e->form == 0 && i < m->gear.n; i++) {
        const def_id def = m->gear.p[i].item;
        const item_def *a = db_item(s->db, def);
        if (a->armor == ARMOR_NONE)
            continue;
        const bool shield = a->armor == ARMOR_SHIELD;
        const item *on = item_get(&s->w, equipped(s, e, shield ? SLOT_OFF : SLOT_ARMOR));
        if (on != nullptr && on->def == def)
            loss -= imin(item_bonus(s, on), 0);
        else
            loss += shield ? a->ac : imax(a->ac + imin(dex, a->dex_cap) - 10 - dex, 0);
    }
    return loss;
}

i32 armor_class(session *s, ent *e, dnd_term *terms, u32 *n_terms)
{
    const dnd_content *db = s->db;
    const monster_def *m = stat_block(s, e);
    const i32 dex = ability_mod(s, e, 1);
    i32 base;
    def_id armor_def = 0;
    bool uses_gear = false;
    if (e->form == 0 && e->ac_fixed != 0) {
        base = e->ac_fixed;
    } else if (m != nullptr) {
        base = m->ac.k - missing_gear(s, e, m, dex); // stat blocks already include natural armor and gear ...
        const item *worn = e->form == 0 ? item_get(&s->w, equipped(s, e, SLOT_ARMOR)) : nullptr;
        def_id put_on = 0;
        const item_def *a = worn != nullptr ? weapon_of(s, worn, &put_on) : nullptr;
        const i32 x = a != nullptr ? a->ac + imin(dex, a->dex_cap) + item_bonus(s, worn) : 0;
        if (x > base) { // ... but barding and other armor put on later may be better
            base = x;
            armor_def = put_on;
        }
    } else {
        base = 10 + dex;
        uses_gear = true;
    }
    i32 shield = 0, armor_bonus = 0;
    def_id shield_def = 0;
    if (uses_gear) {
        derive(s, e);
        const item *worn = item_get(&s->w, equipped(s, e, SLOT_ARMOR));
        const item *off = item_get(&s->w, equipped(s, e, SLOT_OFF));
        if (worn != nullptr) {
            const item_def *a = weapon_of(s, worn, &armor_def);
            base = a->ac + imin(dex, a->dex_cap);
            armor_bonus = item_bonus(s, worn);
        }
        if (off != nullptr) {
            const item_def *a = weapon_of(s, off, &shield_def);
            if (a->armor == ARMOR_SHIELD && (e->d.armor_prof & (1u << ARMOR_SHIELD)))
                shield = a->ac + item_bonus(s, off);
        }
    }
    // Alternative base calculations (`set ac`) replace the base when better, never add to it.
    i32 alt = INT32_MIN;
    def_id alt_def = 0;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *q = &d->mods.p[i];
            if (q->stat != ST_AC || q->op != MOP_SET || !mod_applies(s, f, q, nullptr))
                continue;
            const i32 x = mod_value(s, f, q);
            if (x > alt) {
                alt = x;
                alt_def = def;
            }
        }
    const i32 own = base + armor_bonus;
    if (alt > own) {
        base = alt;
        add_term(terms, n_terms, alt_def, "base", alt);
    } else {
        add_term(terms, n_terms, armor_def, armor_def == 0 ? "base" : nullptr, base);
        add_term(terms, n_terms, armor_def, "magic", armor_bonus);
        base = own;
    }
    add_term(terms, n_terms, shield_def, nullptr, shield);
    (void)db;
    // SET entries were handled above; stat_value would pick them again, so pass only the rest.
    i32 total = base + shield, floor = INT32_MIN, cap = INT32_MAX;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *q = &d->mods.p[i];
            if (q->stat != ST_AC || q->op == MOP_SET || !mod_applies(s, f, q, nullptr))
                continue;
            const i32 x = mod_value(s, f, q);
            if (q->op == MOP_ADD) {
                total += x;
                add_term(terms, n_terms, def, nullptr, x);
            } else if (q->op == MOP_FLOOR) {
                floor = imax(floor, x);
            } else if (q->op == MOP_CAP) {
                cap = imin(cap, x);
            }
        }
    return imin(imax(total, floor), cap);
}

i32 speed_of(session *s, ent *e, enum move_mode mode)
{
    if (has_flag(s, e, FL_SPEED_ZERO) || e->kind == ENT_OBJECT)
        return 0;
    const monster_def *m = stat_block(s, e);
    i32 base = 0;
    if (m != nullptr)
        base = m->speed[mode];
    else if (mode == MM_WALK && e->species != 0)
        base = DB_GET(s->db, species, e->species)->speed;
    if (being_worked_out(s, e, ST_COUNT, mode))
        return base;
    const open_stat here = {.outer = s->open, .who = e->h.id, .stat = ST_COUNT, .sel = mode};
    s->open = &here;
    // A mode the creature doesn't have stays at zero however much its Speed is raised.
    i32 own = base;
    bool like_walking = false;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin_stat(s, e, ST_SPEED); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *q = &d->mods.p[i];
            if (q->stat != ST_SPEED || !(q->sel & bit64(mode)) ||
                (q->op != MOP_GRANT && q->op != MOP_SET && q->op != MOP_FLOOR) ||
                !mod_applies(s, f, q, nullptr))
                continue;
            if (q->op == MOP_GRANT)
                like_walking = mode != MM_WALK;
            else
                own = imax(own, mod_value(s, f, q));
        }
    s->open = here.outer;
    if (own <= 0)
        return like_walking ? speed_of(s, e, MM_WALK) : 0;
    i32 v = stat_value(s, e, ST_SPEED, mode, own, nullptr, nullptr);
    if (like_walking)
        v = imax(v, speed_of(s, e, MM_WALK));
    const item *worn = m == nullptr ? item_get(&s->w, equipped(s, e, SLOT_ARMOR)) : nullptr;
    def_id armor = 0;
    if (worn != nullptr && !db_item(s->db, worn->def)->mithral &&
        weapon_of(s, worn, &armor)->str_req > ability_score(s, e, 0) && !has_tagged_effect(s, e, "unburdened"))
        v -= 10;
    const bool own_strength = mode != MM_FLY || base > 0; // a flying broom has limits of its own
    if (v > 5 && own_strength && e->item_first != 0 && option(s, "carrying_capacity") != 0) {
        const i64 load = carried_weight(s, e), most = (i64)carry_capacity(s, e) * 100;
        if (load > most && !has_tagged_effect(s, e, "unburdened"))
            v = load > 2 * most ? 0 : 5; // dragging more than one can carry, or more than one can move at all
    }
    return imax(v, 0);
}

i32 sense_range(session *s, ent *e, stat_id sense)
{
    const monster_def *m = stat_block(s, e);
    i32 base = 0;
    if (m != nullptr) {
        base = sense == ST_DARKVISION    ? m->darkvision
               : sense == ST_BLINDSIGHT  ? m->blindsight
               : sense == ST_TREMORSENSE ? m->tremorsense
               : sense == ST_TRUESIGHT   ? m->truesight
               : sense == ST_TELEPATHY   ? m->telepathy
                                         : 0;
    }
    return stat_value(s, e, sense, 0, base, nullptr, nullptr);
}

i32 carry_capacity(session *s, ent *e)
{
    // Str x 15 for Small/Medium, doubling per size above Medium; Tiny halves it.
    static const i32 tenths[] = {75, 150, 150, 300, 600, 1'200};
    const i32 lb = ability_score(s, e, 0) * tenths[size_of(s, e)] / 10;
    return stat_value(s, e, ST_CARRY, 0, lb, nullptr, nullptr);
}

i32 item_weight(session *s, const item *i)
{
    const item_def *d = db_item(s->db, i->def);
    return d->weight != 0 || i->base == 0 ? d->weight : db_item(s->db, i->base)->weight * imax(d->base_weight, 1);
}

i32 carried_weight(session *s, ent *e)
{
    const str_id extradimensional = str_find(&s->db->strings, SV("extradimensional"));
    i64 sum = 0;
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        id = i->next;
        // Extradimensional containers weigh the same however full they are.
        bool elsewhere = false;
        for (const item *box = item_get(&s->w, i->container); box != nullptr; box = item_get(&s->w, box->container))
            elsewhere |= db_has_tag(s->db, box->def, extradimensional);
        if (!elsewhere)
            sum += (i64)item_weight(s, i) * i->qty;
    }
    return sat_i32(sum);
}

// --- proficiency -----------------------------------------------------------------------------------------------------
bool has_choice(session *s, ent_id who, u8 kind, u32 value)
{
    const ent *e = E(s, who);
    for (u32 row = e != nullptr ? e->choice_first : 0; row != 0;) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        if (k->kind == kind && k->value == value)
            return true;
        row = k->next;
    }
    return false;
}

i32 choice_count(session *s, ent_id who, def_id eff, u8 kind)
{
    const ent *e = E(s, who);
    i32 n = 0;
    for (u32 row = e != nullptr ? e->choice_first : 0; row != 0;) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        n += k->effect == eff && k->kind == kind;
        row = k->next;
    }
    return n;
}

bool skill_proficient(session *s, ent *e, u32 skill)
{
    derive(s, e);
    if (e->d.skill_prof & bit64(skill))
        return true;
    const monster_def *m = stat_block(s, e);
    for (u32 i = 0; m != nullptr && i < m->skills.n; i++)
        if (m->skills.p[i].skill == skill)
            return true;
    return false;
}

bool item_proficient(session *s, ent *e, def_id id)
{
    if (id == 0)
        return false;
    if (e->monster != 0)
        return true;
    const def_id group = db_item(s->db, id)->group;
    if (has_choice(s, e->h.id, CH_TOOL, id))
        return true;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++)
            if (d->mods.p[i].stat == ST_PROF_ITEM &&
                ((def_id)d->mods.p[i].a == id || (group != 0 && (def_id)d->mods.p[i].a == group)))
                return true;
    return false;
}

bool weapon_proficient(session *s, ent *e, def_id weapon, u32 wprops)
{
    if (e->monster != 0)
        return !(wprops & WP_IMPROVISED);
    if (wprops & (WP_UNARMED | WP_NATURAL))
        return true;
    if (wprops & WP_IMPROVISED)
        return false;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *m = &d->mods.p[i];
            const u32 all = (u32)m->sel, any = (u32)(m->sel >> 32);
            if (m->stat == ST_PROF_WEAPON && (wprops & all) == all &&
                (any == 0 || (wprops & any) != 0))
                return true;
        }
    return item_proficient(s, e, weapon);
}

// --- rolls: static part of saves and checks --------------------------------------------------------------------------
static void term(test_ctx *t, i32 *sum, def_id def, const char *label, i32 v)
{
    if (t != nullptr)
        test_term(t, def, label, v, 0, 0);
    *sum += v;
}

i32 save_bonus(session *s, ent *e, u32 ability, test_ctx *t)
{
    i32 sum = 0;
    derive(s, e);
    const monster_def *m = stat_block(s, e);
    const i32 mod = ability_mod(s, e, ability);
    const bool own_prof = (e->d.save_prof & (1u << ability)) != 0;
    if (m != nullptr && m->save[ability] != INT8_MIN) {
        const i32 own = own_prof ? mod + prof_bonus(s, e) : INT32_MIN;
        term(t, &sum, 0, "save", imax(m->save[ability], own));
    } else {
        term(t, &sum, s->db->enum_def[K_ABILITY][ability], nullptr, mod);
        if (own_prof)
            term(t, &sum, 0, "proficiency", prof_bonus(s, e));
    }
    if (t != nullptr)
        t->proficient = own_prof || (m != nullptr && m->save[ability] != INT8_MIN);
    return sum;
}

// Some checks can be made with another ability than usual.
static u32 ability_for(session *s, ent *e, u32 ability, u32 skill)
{
    effect *f;
    def_id def;
    const effect_def *d;
    if (skill != NO_INDEX)
        for (eff_iter it = eff_begin_stat(s, e, ST_CHECK_ABILITY); (d = eff_next(&it, &f, &def)) != nullptr;)
            for (u32 i = 0; i < d->mods.n; i++)
                if (d->mods.p[i].stat == ST_CHECK_ABILITY && (d->mods.p[i].sel & bit64(skill)) &&
                    mod_applies(s, f, &d->mods.p[i], nullptr))
                    return (u32)d->mods.p[i].a;
    return ability;
}

i32 check_bonus(session *s, ent *e, u32 ability, u32 skill, def_id tool, test_ctx *t)
{
    i32 sum = 0;
    derive(s, e);
    ability = ability_for(s, e, ability, skill);
    if (t != nullptr)
        t->ability = (u8)ability;
    const monster_def *m = stat_block(s, e);
    const i32 mod = ability != NO_INDEX ? ability_mod(s, e, ability) : 0;
    const i32 pb = prof_bonus(s, e);
    const u64 bit = skill != NO_INDEX ? bit64(skill) : 0;
    // Stat blocks print total skill bonuses.
    if (m != nullptr && skill != NO_INDEX) {
        for (u32 i = 0; i < m->skills.n; i++) {
            if (m->skills.p[i].skill != skill)
                continue;
            const u32 usual = DB_GET(s->db, skill, s->db->enum_def[K_SKILL][skill])->ability;
            i32 v = m->skills.p[i].bonus;
            if (ability != usual && ability != NO_INDEX) // unusual ability: swap the modifier
                v += mod - floor_div(m->ability[usual] - 10, 2);
            term(t, &sum, s->db->enum_def[K_SKILL][skill], nullptr, v);
            if (t != nullptr)
                t->proficient = true;
            return sum;
        }
    }
    if (ability != NO_INDEX)
        term(t, &sum, s->db->enum_def[K_ABILITY][ability], nullptr, mod);
    const bool skilled = (e->d.skill_prof & bit) != 0;
    const bool tooled = tool != 0 && item_proficient(s, e, tool);
    if (skilled || tooled) {
        const bool expert = (e->d.skill_expert & bit) != 0;
        term(t, &sum, 0, expert ? "expertise" : "proficiency", expert ? 2 * pb : pb);
        if (t != nullptr) {
            t->proficient = true;
            if (skilled && tooled)
                t->adv++; // both proficiencies apply: Advantage instead of a second bonus
        }
    } else if (e->d.skill_half & bit) {
        term(t, &sum, 0, "half_proficiency", pb / 2);
    }
    return sum;
}

i32 passive_score(session *s, ent *e, u32 skill)
{
    const u32 ability = DB_GET(s->db, skill, s->db->enum_def[K_SKILL][skill])->ability;
    const monster_def *m = stat_block(s, e);
    if (m != nullptr && m->passive != 0 && skill == db_index(s->db, s->db->wk.perception) &&
        !(e->form_keep & FORM_KEEP_SKILLS))
        return stat_value(s, e, ST_PASSIVE, skill, m->passive - (in_heavy_rain(s, e) ? 5 : 0), nullptr, nullptr);
    i32 v = 10 + check_bonus(s, e, ability, skill, 0, nullptr);
    // Standing Advantage or Disadvantage shifts the score by 5.
    i32 adv = 0, dis = skill == db_index(s->db, s->db->wk.perception) && in_heavy_rain(s, e);
    test_ctx t = {.kind = TEST_CHECK, .roller = e->h.id, .ability = (u8)ability, .skill = (u8)skill};
    effect *f;
    def_id def;
    const effect_def *d;
    const u64 sel = bit64(skill) | bit64(CHECK_ABILITY_SHIFT + ability);
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++) {
            const modifier *q = &d->mods.p[i];
            if ((q->stat != ST_CHECK && q->stat != ST_D20) || q->role != 0 || !(q->sel & sel))
                continue;
            rctx c = ctx_for_effect(s, f);
            c.test = &t;
            if (!mod_applies(s, f, q, &c))
                continue;
            if (q->op == MOP_ADV)
                adv++;
            else if (q->op == MOP_DIS)
                dis++;
            else if (q->op == MOP_ADD && !q->is_dice)
                v += mod_value(s, f, q);
        }
    if (adv > 0 && dis == 0)
        v += 5;
    if (dis > 0 && adv == 0)
        v -= 5;
    return stat_value(s, e, ST_PASSIVE, skill, v, nullptr, nullptr);
}

u64 damage_mask(session *s, ent *e, stat_id which, const rctx *how)
{
    const monster_def *m = stat_block(s, e);
    u64 mask = 0;
    if (m != nullptr)
        mask = which == ST_RESIST ? m->resist : which == ST_IMMUNE ? m->immune
               : which == ST_VULNERABLE                            ? m->vulnerable
                                                                   : 0;
    if (e->kind == ENT_OBJECT && which == ST_IMMUNE)
        mask |= bit64(db_index(s->db, s->db->wk.poison)) | bit64(db_index(s->db, s->db->wk.psychic));
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->mods.n; i++)
            if (d->mods.p[i].stat == which && mod_applies(s, f, &d->mods.p[i], how)) {
                const modifier *m2 = &d->mods.p[i];
                mask |= m2->value.at != 0 ? picked_bit(s, e, f, m2) : m2->sel;
            }
    return mask;
}

// --- spellcasting numbers --------------------------------------------------------------------------------------------
static const caster_spec *caster_of(session *s, def_id cls, def_id sub)
{
    if (sub != 0) {
        const subclass_def *k = DB_GET(s->db, subclass, sub);
        if (k->caster.kind != CASTER_NONE)
            return &k->caster;
    }
    if (db_def(s->db, cls)->kind != K_CLASS)
        return nullptr;
    const class_def *k = DB_GET(s->db, class, cls);
    return k->caster.kind != CASTER_NONE ? &k->caster : nullptr;
}

u32 spell_ability_of(session *s, ent *e, def_id cls)
{
    if (db_def(s->db, cls)->kind == K_SUBCLASS)
        cls = DB_GET(s->db, subclass, cls)->cls;
    u32 best = NO_INDEX;
    i32 best_mod = INT32_MIN;
    for (u32 i = 0; i < e->n_cls; i++) {
        const caster_spec *k = caster_of(s, e->cls[i].cls, e->cls[i].sub);
        if (k == nullptr)
            continue;
        if (e->cls[i].cls == cls)
            return k->ability;
        const i32 m = ability_mod(s, e, k->ability);
        if (m > best_mod) {
            best_mod = m;
            best = k->ability;
        }
    }
    if (best == NO_INDEX && e->monster != 0) {
        const monster_def *m = db_monster(s->db, e->monster);
        for (u32 i = 0; i < m->actions.n; i++) {
            const action_def *a = db_action(s->db, m->actions.p[i]);
            if (a->cast_ability != 0xFF)
                return a->cast_ability;
        }
    }
    return best;
}

i32 spell_dc_of(session *s, ent *e, u32 ability)
{
    const i32 base = 8 + prof_bonus(s, e) + ability_mod(s, e, ability);
    return stat_value(s, e, ST_SPELL_DC, 0, base, nullptr, nullptr);
}

i32 spell_attack_of(session *s, ent *e, u32 ability)
{
    const i32 base = prof_bonus(s, e) + ability_mod(s, e, ability);
    return stat_value(s, e, ST_SPELL_ATTACK, 0, base, nullptr, nullptr);
}
