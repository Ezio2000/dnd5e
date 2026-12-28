// Is this a world the rules can work on? Saved games come from outside: before one replaces the running game,
// everything the engine relies on without looking twice is verified here. Stale ids are harmless, because every
// lookup compares generations; what matters are indices, list links, cycles, flags and absurd numbers.
#include "world/world.h"

typedef struct checker {
    const world *w;
    const dnd_content *db;
} checker;

constexpr i64 ANY_TIME = INT64_C(1) << 53;
constexpr i32 ANY_AMOUNT = 1'000'000;

static u32 length(const checker *c, enum table_id t) { return c->w->hdr->t[t].len; }
static bool of_kind(const checker *c, def_id d, def_kind k) { return d == 0 || db_def(c->db, d)->kind == k; }
static bool index_of(const checker *c, u32 i, def_kind k) { return i == NO_INDEX || i < c->db->by_kind[k].len; }
static bool when(i64 t) { return t == NEVER || (t >= -ANY_TIME && t <= ANY_TIME); }
static bool amount(i32 v) { return v >= -ANY_AMOUNT && v <= ANY_AMOUNT; }

// Only 0 and 1 may reach a bool.
static bool bools(const void *row, const u16 *at, u32 n)
{
    for (u32 i = 0; i < n; i++)
        if (((const u8 *)row)[at[i]] > 1)
            return false;
    return true;
}
#define BOOLS(row, list) bools((row), (list), countof(list))

// --- tables ----------------------------------------------------------------------------------------------------------
static bool rows_sound(const checker *c, enum table_id t)
{
    const table_state *s = &c->w->hdr->t[t];
    if (s->len == 0 || s->len > s->cap)
        return false;
    u32 live = 0, unused = 0;
    for (u32 i = 1; i < s->len; i++) {
        const row_hdr *h = row_at(c->w, t, i);
        if (h->gen > ID_GEN_MASK || (h->id != 0 && h->id != (h->gen << ID_INDEX_BITS | i)))
            return false;
        live += h->id != 0;
    }
    for (u32 i = s->free_head; i != 0; unused++) { // the free list visits every free row once
        if (i >= s->len || unused >= s->len)
            return false;
        const row_hdr *h = row_at(c->w, t, i);
        if (h->id != 0)
            return false;
        i = h->link;
    }
    return live == s->live && live + unused == s->len - 1;
}

static bool header_sound(const checker *c)
{
    static const u16 map_bools[] = {offsetof(map_rec, lair), offsetof(map_rec, strong_wind),
                                    offsetof(map_rec, heavy_rain),
                                    offsetof(map_rec, underwater), offsetof(map_rec, sunlit)};
    static const u16 fight_bools[] = {offsetof(combat_state, active), offsetof(combat_state, acted_legendary)};
    const world_hdr *h = c->w->hdr;
    if (!BOOLS(&h->combat, fight_bools) || h->forced_n > MAX_FORCED || h->combat.n > MAX_ORDER ||
        (h->combat.active && h->combat.n > 0 && h->combat.current >= h->combat.n) || h->time < 0 ||
        h->time > ANY_TIME ||
        length(c, TB_CELL) > h->t[TB_CELL].cap)
        return false;
    for (u32 i = 0; i < MAX_MAPS; i++) {
        const map_rec *m = &h->maps[i];
        if (!BOOLS(m, map_bools) || m->light > 3 || m->used > 1 || m->grid >= GRID_COUNT ||
            (m->used && (u64)m->first + (u64)m->w * m->h > length(c, TB_CELL)))
            return false;
    }
    for (u32 i = 0; i < length(c, TB_CELL); i++) {
        const cell *k = row_at(c->w, TB_CELL, i);
        if (k->terrain >= umax(c->db->by_kind[K_TERRAIN].len, 1) || k->light > 3)
            return false;
    }
    return true;
}

// --- lists of an owner -----------------------------------------------------------------------------------------------
static bool outdone(const checker *c, const ent *e, const effect *f)
{
    for (const effect *x = eff_get(c->w, e->eff_first); x != nullptr; x = eff_get(c->w, x->next))
        if (x->def == f->def && !(x->state & EFS_OUTDONE))
            return true;
    return false;
}

static bool effects_listed(const checker *c, const ent *e, u32 *seen)
{
    eff_id prev = 0;
    for (eff_id id = e->eff_first; id != 0;) {
        const effect *f = eff_get(c->w, id);
        if (f == nullptr || f->owner != e->h.id || f->prev != prev || ++*seen > length(c, TB_EFFECT))
            return false;
        prev = id;
        id = f->next;
    }
    for (const effect *f = eff_get(c->w, e->eff_first); f != nullptr; f = eff_get(c->w, f->next))
        if ((f->state & EFS_OUTDONE) && !outdone(c, e, f))
            return false;
    return prev == e->eff_last;
}

static bool items_listed(const checker *c, const ent *e, u32 *seen)
{
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(c->w, id);
        if (i == nullptr || i->owner != e->h.id || ++*seen > length(c, TB_ITEM))
            return false;
        id = i->next;
    }
    return true;
}

static bool uses_listed(const checker *c, u32 row, ent_id owner, item_id thing, u32 *seen)
{
    while (row != 0) {
        const use_count *u = row < length(c, TB_USE) ? row_at(c->w, TB_USE, row) : nullptr;
        if (u == nullptr || u->h.id == 0 || u->owner != owner || u->item != thing || ++*seen > length(c, TB_USE) ||
            u->key == 0 || u->key >= c->db->defs.len || !when(u->ready))
            return false;
        row = u->next;
    }
    return true;
}

static bool spells_listed(const checker *c, const ent *e, u32 *seen)
{
    for (u32 row = e->spell_first; row != 0;) {
        const known_spell *k = row < length(c, TB_KNOWN) ? row_at(c->w, TB_KNOWN, row) : nullptr;
        if (k == nullptr || k->h.id == 0 || k->owner != e->h.id || ++*seen > length(c, TB_KNOWN) || k->spell == 0 ||
            !of_kind(c, k->spell, K_SPELL) || k->cls >= c->db->defs.len || !index_of(c, k->ability, K_ABILITY) ||
            k->free_per > PER_COOLDOWN)
            return false;
        row = k->next;
    }
    return true;
}

static bool choices_listed(const checker *c, const ent *e, u32 *seen)
{
    for (u32 row = e->choice_first; row != 0;) {
        const choice_rec *k = row < length(c, TB_CHOICE) ? row_at(c->w, TB_CHOICE, row) : nullptr;
        if (k == nullptr || k->h.id == 0 || k->owner != e->h.id || ++*seen > length(c, TB_CHOICE) ||
            k->effect >= c->db->defs.len || k->kind > CH_COMPONENT) // a feature, or a spell and its component
            return false;
        const bool small = k->kind == CH_SKILL || k->kind == CH_EXPERTISE || k->kind == CH_LANGUAGE ||
                           k->kind == CH_ABILITY || k->kind == CH_DAMAGE || k->kind == CH_SAVE;
        if (k->value >= (small ? 64 : c->db->defs.len))
            return false;
        row = k->next;
    }
    return true;
}

// --- rows ------------------------------------------------------------------------------------------------------------
static bool place_sound(const checker *c, point p)
{
    return p.map == 0 || p.map == MAP_ELSEWHERE || map_cell(c->w, p.map, p.x, p.y) != nullptr;
}

static bool creature_sound(const checker *c, const ent *e)
{
#define T(m) offsetof(ent, turn) + offsetof(turn_state, m)
    static const u16 flags[] = {
        offsetof(ent, pc), offsetof(ent, dead), offsetof(ent, stable), offsetof(ent, inspired),
            offsetof(ent, in_combat),
        offsetof(ent, surprised), offsetof(ent, flying), offsetof(ent, climbing), offsetof(ent, no_body),
        offsetof(ent, extra_turn),
        offsetof(ent, independent), T(action_used), T(bonus_used), T(reaction_used), T(object_used), T(attack_open),
        T(extra_haste), T(haste_attack), T(loaded_shot), T(light_done), T(nick_done), T(cleave_done),
        T(shares)};
#undef T
    if (!BOOLS(e, flags) || e->kind > ENT_OBJECT || e->name[NAME_LEN - 1] != '\0' || e->n_cls > MAX_CLASSES ||
        e->level > 20 || e->size > SZ_GARGANTUAN || !index_of(c, e->ctype, K_CTYPE) || e->alignment > 9 ||
        !amount(e->hp) || e->hp < 0 || !amount(e->temp_hp) || !amount(e->hp_base) || !amount(e->hp_reduced) ||
        e->xp < 0 || e->money < 0 || e->money > ANY_TIME || !place_sound(c, e->pos) || e->summon_level > 9 ||
        !of_kind(c, e->monster, K_MONSTER) || !of_kind(c, e->form, K_MONSTER) ||
        !of_kind(c, e->species, K_SPECIES) || !of_kind(c, e->background, K_BACKGROUND) ||
        !of_kind(c, e->turn.multi, K_ACTION) || !when(e->stable_until) || !when(e->last_long_rest) ||
        !when(e->last_short_rest) ||
        !when(e->created) || !when(e->ice_stamp) || !when(e->rest_broken) || !amount(e->rest_left) ||
        !when(e->died_at) || !when(e->preserved_at))
        return false;
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == 0 || !of_kind(c, e->cls[i].cls, K_CLASS) || !of_kind(c, e->cls[i].sub, K_SUBCLASS) ||
            e->cls[i].level < 1 || e->cls[i].level > 20 || e->cls[i].hd_used > e->cls[i].level ||
            !bools(&e->cls[i], &(const u16){offsetof(class_level, exchanged)}, 1))
            return false;
    const ent *m = ent_get(c->w, e->mount), *r = ent_get(c->w, e->rider);
    return (e->section_of == 0 ||
            (e->kind == ENT_OBJECT && (e->section_of == OF_THE_GROUND || zone_get(c->w, e->section_of) != nullptr))) &&
           (e->mount == 0 || (m != nullptr && m->rider == e->h.id)) &&
           (e->rider == 0 || (r != nullptr && r->mount == e->h.id)) &&
           (e->carrier == 0 || ent_get(c->w, e->carrier) != nullptr);
}

static bool effect_sound(const checker *c, const effect *f)
{
    return f->def != 0 && of_kind(c, f->def, K_EFFECT) && f->origin < c->db->defs.len && when(f->expires) &&
        when(f->since) &&
           f->until <= UNTIL_DAWN && !(f->state & EFS_ENDING);
}

static bool item_sound(const checker *c, const item *i)
{
    static const u16 flags[] = {offsetof(item, identified), offsetof(item, lit),
                                offsetof(item, curse_broken), offsetof(item, has_vars),
                                offsetof(item, hooded), offsetof(item, spent)};
    return BOOLS(i, flags) && (!i->spent || (i->owner == 0 && ent_get(c->w, i->thrower) != nullptr)) && i->def != 0 &&
           of_kind(c, i->def, K_ITEM) && of_kind(c, i->base, K_ITEM) && i->qty > 0 && i->qty <= INT32_MAX / 2 &&
           i->slot < SLOT_COUNT && of_kind(c, i->spell, K_SPELL) && i->spell_level <= 9 &&
           index_of(c, i->spell_ability, K_ABILITY) && (i->owner == 0 || ent_get(c->w, i->owner) != nullptr) &&
           (i->attuned_to == 0 || ent_get(c->w, i->attuned_to) != nullptr) && when(i->parted);
}

static bool cast_sound(const checker *c, const cast_rec *k)
{
    static const u16 flags[] = {offsetof(cast_rec, concentration), offsetof(cast_rec, ritual),
                                offsetof(cast_rec, ended)};
    u32 refs = 0;
    FOR_ROWS(c->w, TB_EFFECT, effect, f)
        refs += f->cast == k->h.id;
    FOR_ROWS(c->w, TB_ZONE, zone, z)
        refs += z->cast == k->h.id;
    FOR_ROWS(c->w, TB_ENT, ent, e)
        refs += e->summon_cast == k->h.id;
    return BOOLS(k, flags) && of_kind(c, k->spell, K_SPELL) && k->action < c->db->defs.len && k->level <= 20 &&
           index_of(c, k->ability, K_ABILITY) && refs == k->refs && when(k->ends);
}

// Every surface has a number of its own, and no cell knows one that nobody has.
static bool pools_sound(const checker *c)
{
    bool taken[UINT8_MAX + 1] = {true};
    FOR_ROWS(c->w, TB_ZONE, zone, z) {
        if ((z->pool != 0) != db_zone(c->db, z->def)->surface || (z->pool != 0 && taken[z->pool]))
            return false;
        taken[z->pool] = true;
    }
    for (u32 i = 0; i < length(c, TB_CELL); i++)
        if (!taken[((const cell *)row_at(c->w, TB_CELL, i))->pool])
            return false;
    return true;
}

static bool zone_sound(const checker *c, const zone *z)
{
    static const u16 flags[] = {offsetof(zone, secret), offsetof(zone, ethereal)};
    return BOOLS(z, flags) && z->def != 0 && of_kind(c, z->def, K_ZONE) && z->shape <= AREA_MAP &&
           z->n_hit <= ZONE_HITS && z->exempt_n <= countof(z->exempt) && z->until <= UNTIL_DAWN && when(z->expires) &&
           z->size >= 0 && z->width >= 0 && z->thick >= 0 && z->n_gaps <= ZONE_GAPS;
}

// Nothing may carry, contain or depend on itself, not even in a roundabout way.
static bool no_cycles(const checker *c)
{
    const world *w = c->w;
    FOR_ROWS(w, TB_ENT, ent, e) {
        u32 steps = 0;
        for (const ent *q = e; q != nullptr; q = ent_get(w, q->carrier != 0 ? q->carrier : q->mount))
            if (++steps > 64)
                return false;
        steps = 0;
        for (const ent *q = e; q != nullptr; q = ent_get(w, q->summoner))
            if (++steps > 1'000)
                return false;
    }
    FOR_ROWS(w, TB_ITEM, item, i) {
        u32 steps = 0;
        for (const item *q = i; q != nullptr; q = item_get(w, q->container))
            if (++steps > 64)
                return false;
    }
    FOR_ROWS(w, TB_EFFECT, effect, f) {
        u32 steps = 0;
        for (const effect *q = f; q != nullptr; q = eff_get(w, q->parent))
            if (++steps > 1'000)
                return false;
    }
    return true;
}

const char *world_fault(const world *w, const dnd_content *db)
{
    const checker k = {w, db}, *c = &k;
    if (!header_sound(c))
        return "header";
    for (u32 t = 0; t < TB_COUNT; t++)
        if (t != TB_CELL && !rows_sound(c, (enum table_id)t))
            return "table";
    u32 effects = 0, items = 0, uses = 0, spells = 0, choices = 0, lying = 0;
    FOR_ROWS(w, TB_ENT, ent, e) {
        if (!creature_sound(c, e))
            return "creature";
        if (!effects_listed(c, e, &effects))
            return "list of effects";
        if (!items_listed(c, e, &items))
            return "list of items";
        if (!uses_listed(c, e->use_first, e->h.id, 0, &uses))
            return "list of uses";
        if (!spells_listed(c, e, &spells))
            return "list of spells";
        if (!choices_listed(c, e, &choices))
            return "list of choices";
    }
    FOR_ROWS(w, TB_ITEM, item, i) {
        if (!item_sound(c, i))
            return "item";
        if (!uses_listed(c, i->use_first, 0, i->h.id, &uses))
            return "list of an item's uses";
        lying += i->owner == 0;
    }
    FOR_ROWS(w, TB_EFFECT, effect, f)
        if (!effect_sound(c, f))
            return "effect";
    FOR_ROWS(w, TB_ZONE, zone, z)
        if (!zone_sound(c, z))
            return "zone";
    if (!pools_sound(c))
        return "surface";
    FOR_ROWS(w, TB_CAST, cast_rec, q)
        if (!cast_sound(c, q))
            return "spell in progress";
    const table_state *t = w->hdr->t;
    return effects != t[TB_EFFECT].live          ? "effect without an owner"
           : items + lying != t[TB_ITEM].live    ? "item outside of lists"
           : uses != t[TB_USE].live              ? "use without an owner"
           : spells != t[TB_KNOWN].live          ? "spell without an owner"
           : choices != t[TB_CHOICE].live        ? "choice without an owner"
           : !no_cycles(c)                       ? "cycle"
                                                 : nullptr;
}
