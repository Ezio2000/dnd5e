// Limited uses: class resources, per-rest abilities, recharge, item charges; and spell slots.
#include "engine/session.h"

// Uses of what an item can do are counted on the item, everything else on the creature.
static u32 *use_list(session *s, ent_id owner, item_id thing)
{
    if (thing != 0) {
        item *i = item_get(&s->w, thing);
        return i != nullptr ? &i->use_first : nullptr;
    }
    ent *e = E(s, owner);
    return e != nullptr ? &e->use_first : nullptr;
}

item_id usage_item(session *s, def_id action, item_id thing)
{
    const item *i = item_get(&s->w, thing);
    for (def_id d = db_def(s->db, action)->parent; i != nullptr && d != 0; d = db_def(s->db, d)->parent)
        if (d == i->def)
            return thing;
    return 0;
}

void free_uses(session *s, u32 first)
{
    while (first != 0) {
        const use_count *u = row_at(&s->w, TB_USE, first);
        first = u->next;
        row_free(&s->w, TB_USE, u->h.id);
    }
}

static use_count *find_use(session *s, ent_id owner, item_id item, def_id key)
{
    const u32 *list = use_list(s, owner, item);
    for (u32 row = list != nullptr ? *list : 0; row != 0;) {
        use_count *u = row_at(&s->w, TB_USE, row);
        if (u->key == key)
            return u;
        row = u->next;
    }
    return nullptr;
}

i32 uses_spent(session *s, ent_id owner, item_id item, def_id key)
{
    const use_count *u = find_use(s, owner, item, key);
    return u != nullptr ? u->used : 0;
}

static status open_use(session *s, ent_id owner, item_id item, def_id key, use_count **out)
{
    *out = find_use(s, owner, item, key);
    if (*out != nullptr || use_list(s, owner, item) == nullptr)
        return DND_OK;
    use_count *u = new_row(s, TB_USE);
    if (u == nullptr)
        return DND_E_CAPACITY;
    u32 *list = use_list(s, owner, item);
    u->owner = item != 0 ? 0 : owner;
    u->item = item;
    u->key = key;
    u->next = *list;
    *list = id_index(u->h.id);
    *out = u;
    return DND_OK;
}

status uses_add(session *s, ent_id owner, item_id item, def_id key, i32 delta)
{
    use_count *u = find_use(s, owner, item, key);
    if (u == nullptr && delta > 0)
        TRY(open_use(s, owner, item, key, &u));
    if (u != nullptr)
        u->used = (i16)imax(u->used + delta, 0);
    return DND_OK;
}

i64 ready_at(session *s, ent_id owner, item_id item, def_id key)
{
    const use_count *u = find_use(s, owner, item, key);
    return u != nullptr ? u->ready : 0;
}

status cool_down(session *s, ent_id owner, item_id item, def_id key, i64 seconds)
{
    use_count *u = nullptr;
    TRY(open_use(s, owner, item, key, &u));
    if (u != nullptr)
        u->ready = s->w.hdr->time + seconds;
    return DND_OK;
}

static eff_id resource_holder(session *s, ent *e, def_id res)
{
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->resources.n; i++)
            if (d->resources.p[i] == res)
                return f->h.id;
    return 0;
}

i32 resource_max(session *s, ent *e, def_id res)
{
    const eff_id via = resource_holder(s, e, res);
    return via == 0 ? 0 : num_now(s, e->h.id, via, DB_GET(s->db, resource, res)->max);
}

i32 resource_left(session *s, ent *e, def_id res)
{
    return imax(resource_max(s, e, res) - uses_spent(s, e->h.id, 0, res), 0);
}

status resource_change(session *s, ent *e, def_id res, i32 delta)
{
    const i32 max = resource_max(s, e, res), used = uses_spent(s, e->h.id, 0, res);
    const i32 after = iclamp(used - delta, 0, max);
    if (after == used)
        return DND_OK;
    TRY(uses_add(s, e->h.id, 0, res, after - used));
    EMIT(s, RESOURCE, resource, 0, .who = e->h.id, .resource = res, .used = after, .maximum = max);
    return DND_OK;
}

static i32 regained(session *s, ent *e, const use_count *u, enum usage_per rest)
{
    const defn *d = db_def(s->db, u->key);
    if (d->kind == K_RESOURCE) {
        const resource_def *r = d->data;
        const eff_id via = resource_holder(s, e, u->key);
        if (rest == PER_SHORT)
            return r->short_all                    ? u->used
                   : num_present(r->short_regain) ? num_now(s, e->h.id, via, r->short_regain)
                                                  : 0;
        if (rest == PER_LONG)
            return num_present(r->long_regain) ? num_now(s, e->h.id, via, r->long_regain) : u->used;
        return rest == PER_DAWN && r->dawn ? u->used : 0;
    }
    enum usage_per per = PER_LONG;
    if (d->kind == K_ACTION) {
        per = ((const action_def *)d->data)->per;
    } else if (d->kind == K_SPELL && u->item != 0) {
        const item_def *k = db_item(s->db, item_get(&s->w, u->item)->def);
        for (u32 i = 0; i < k->casts.n; i++)
            if (k->casts.p[i].spell == u->key && k->casts.p[i].per != PER_NONE)
                per = (enum usage_per)k->casts.p[i].per;
    } else if (d->kind == K_SPELL) { // free castings granted by features
        effect *f;
        def_id def;
        const effect_def *k;
        for (eff_iter it = eff_begin(s, e); (k = eff_next(&it, &f, &def)) != nullptr;)
            for (u32 i = 0; i < k->spells.n; i++)
                if (k->spells.p[i].spell == u->key && k->spells.p[i].per != PER_NONE)
                    per = (enum usage_per)k->spells.p[i].per;
    }
    switch (rest) {
    case PER_SHORT: return per == PER_ROUND || per == PER_SHORT || per == PER_RECHARGE ? u->used : 0;
    case PER_LONG:
        return per == PER_ROUND || per == PER_SHORT || per == PER_LONG || per == PER_RECHARGE ? u->used : 0;
    case PER_ROUND: return per == PER_ROUND ? u->used : 0; // renewed at the start of its own turn
    case PER_DAWN: return per == PER_DAWN ? u->used : 0;
    case PER_COMBAT: return per == PER_COMBAT ? u->used : 0;
    default: return 0;
    }
}

static status renew(session *s, ent *e, u32 first, enum usage_per rest)
{
    for (u32 row = first; row != 0;) {
        use_count *u = row_at(&s->w, TB_USE, row);
        row = u->next;
        if (u->used == 0)
            continue;
        const i32 n = imin(regained(s, e, u, rest), u->used);
        if (n <= 0)
            continue;
        u->used = (i16)(u->used - n);
        EMIT(s, RESOURCE, resource, 0, .who = e != nullptr ? e->h.id : 0, .resource = u->key, .used = u->used,
             .maximum = db_def(s->db, u->key)->kind == K_RESOURCE ? resource_max(s, e, u->key) : 0);
    }
    return DND_OK;
}

status recharge_item(session *s, const item *i, enum usage_per when)
{
    return renew(s, E(s, i->owner), i->use_first, when);
}

status recharge_uses(session *s, ent *e, enum usage_per rest)
{
    TRY(renew(s, e, e->use_first, rest));
    for (item_id id = rest != PER_DAWN ? e->item_first : 0; id != 0;) { // at dawn all items renew by themselves
        const item *i = item_get(&s->w, id);
        id = i->next;
        TRY(recharge_item(s, i, rest));
    }
    return DND_OK;
}

// --- spell slots -----------------------------------------------------------------------------------------------------
static const caster_spec *spec_of(session *s, const class_level *k)
{
    if (k->sub != 0 && DB_GET(s->db, subclass, k->sub)->caster.kind != CASTER_NONE)
        return &DB_GET(s->db, subclass, k->sub)->caster;
    return &DB_GET(s->db, class, k->cls)->caster;
}

// Multiclass Spellcaster table; single-class full and half casters read the same rows.
static const u8 SLOTS[21][9] = {
    {},
    {2}, {3}, {4, 2}, {4, 3}, {4, 3, 2}, {4, 3, 3}, {4, 3, 3, 1}, {4, 3, 3, 2}, {4, 3, 3, 3, 1},
    {4, 3, 3, 3, 2}, {4, 3, 3, 3, 2, 1}, {4, 3, 3, 3, 2, 1}, {4, 3, 3, 3, 2, 1, 1},
    {4, 3, 3, 3, 2, 1, 1}, {4, 3, 3, 3, 2, 1, 1, 1}, {4, 3, 3, 3, 2, 1, 1, 1},
    {4, 3, 3, 3, 2, 1, 1, 1, 1}, {4, 3, 3, 3, 3, 1, 1, 1, 1}, {4, 3, 3, 3, 3, 2, 1, 1, 1},
    {4, 3, 3, 3, 3, 2, 2, 1, 1},
};

static i32 caster_levels(session *s, const ent *e)
{
    i32 sum = 0;
    for (u32 i = 0; i < e->n_cls; i++) {
        const i32 lv = e->cls[i].level;
        switch (spec_of(s, &e->cls[i])->kind) {
        case CASTER_FULL: sum += lv; break;
        case CASTER_HALF: sum += (lv + 1) / 2; break; // rounded up
        case CASTER_THIRD: sum += lv / 3; break;
        default: break;
        }
    }
    return imin(sum, 20);
}

i32 slots_max(session *s, ent *e, u32 level)
{
    if (level < 1 || level > 9)
        return 0;
    return SLOTS[caster_levels(s, e)][level - 1] + e->slots_extra[level];
}

i32 slots_left(session *s, ent *e, u32 level) { return slots_max(s, e, level) - e->slots_used[level]; }

i32 pact_level(session *s, ent *e)
{
    for (u32 i = 0; i < e->n_cls; i++)
        if (spec_of(s, &e->cls[i])->kind == CASTER_PACT)
            return imin((e->cls[i].level + 1) / 2, 5);
    return 0;
}

i32 pact_max(session *s, ent *e)
{
    for (u32 i = 0; i < e->n_cls; i++)
        if (spec_of(s, &e->cls[i])->kind == CASTER_PACT) {
            const i32 lv = e->cls[i].level;
            return lv == 1 ? 1 : lv < 11 ? 2 : lv < 17 ? 3 : 4;
        }
    return 0;
}

i32 max_spell_level(session *s, ent *e, def_id cls)
{
    for (u32 i = 0; i < e->n_cls; i++) {
        if (e->cls[i].cls != cls && e->cls[i].sub != cls)
            continue;
        const i32 lv = e->cls[i].level;
        switch (spec_of(s, &e->cls[i])->kind) {
        case CASTER_FULL: return imin((lv + 1) / 2, 9);
        case CASTER_HALF: return imin((lv + 3) / 4, 5);
        case CASTER_PACT: return imin((lv + 1) / 2, 5);
        case CASTER_THIRD: return imin((lv + 5) / 6, 4);
        default: break;
        }
    }
    return 0;
}

static void report_slot(session *s, ent *e, u32 level, bool pact)
{
    EMIT(s, SPELL_SLOT, spell_slot, 0, .who = e->h.id, .level = (i32)level,
         .left = pact ? pact_max(s, e) - e->pact_used : slots_left(s, e, level), .pact = pact);
}

status spend_slot(session *s, ent *e, u32 level, bool pact)
{
    if (pact)
        e->pact_used++;
    else
        e->slots_used[level]++;
    e->slot_turn = s->w.hdr->turn_no;
    report_slot(s, e, level, pact);
    return DND_OK;
}

void regain_slot(session *s, ent *e, u32 level, i32 n)
{
    if (level == 0) {
        e->pact_used = (u8)imax(e->pact_used - n, 0);
        report_slot(s, e, (u32)pact_level(s, e), true);
        return;
    }
    if (level > 9)
        return;
    const i32 back = imin(n, e->slots_used[level]);
    e->slots_used[level] = (u8)(e->slots_used[level] - back);
    if (back < n) // created beyond the normal maximum (Font of Magic); lost on a Long Rest
        e->slots_extra[level] = (u8)(e->slots_extra[level] + n - back);
    report_slot(s, e, level, false);
}
