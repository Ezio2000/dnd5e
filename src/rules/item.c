// Inventory: possession, equipment slots, attunement, charges, light sources, trade.
#include "engine/session.h"

// --- facts about items ---------------------------------------------------------------------------------------
const item_def *weapon_of(session *s, const item *i, def_id *def)
{
    *def = i->base != 0 ? i->base : i->def;
    return db_item(s->db, *def);
}

bool item_works(session *s, const item *i)
{
    const item_def *d = db_item(s->db, i->def);
    if (d->attune && !i->attuned)
        return false;
    return d->slot == SLOT_NONE || d->slot == SLOT_CARRIED || i->slot != SLOT_NONE;
}

i32 item_bonus(session *s, const item *i)
{
    const item_def *d = db_item(s->db, i->def);
    const ent *e = E(s, i->owner);
    if (e != nullptr && e->null_magic > 0)
        return 0; // antimagic
    return i->bonus + (d->attune && !i->attuned ? 0 : d->bonus);
}

item_id equipped(session *s, const ent *e, enum item_slot slot)
{
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        if (i->slot == slot)
            return id;
        id = i->next;
    }
    return 0;
}

item_id find_item(session *s, const ent *e, def_id def)
{
    item_id best = 0;
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        if ((i->def == def || i->base == def) && i->qty > 0 &&
            (best == 0 || i->bonus + db_item(s->db, i->def)->bonus >
                              item_get(&s->w, best)->bonus + db_item(s->db, item_get(&s->w, best)->def)->bonus))
            best = id;
        id = i->next;
    }
    return best;
}

i32 free_hands(session *s, ent *e)
{
    i32 n = 2;
    n -= equipped(s, e, SLOT_MAIN) != 0;
    n -= equipped(s, e, SLOT_OFF) != 0;
    n -= equipped(s, e, SLOT_BOTH) != 0 ? 2 : 0;
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->def == s->db->wk.grappled && f->source == e->h.id && e->monster == 0)
            n--;
    return imax(n, 0);
}

i32 item_value(session *s, def_id def, def_id base)
{
    static const i32 by_rarity[] = {-1, 100, 400, 4'000, 40'000, 200'000, -1}; // gold pieces
    const item_def *d = db_item(s->db, def);
    if (d->rarity == RARITY_NONE || d->cost_cp >= 0)
        return d->cost_cp;
    i32 v = by_rarity[d->rarity];
    if (v < 0)
        return -1;
    if (d->consumable && d->cat != ITEM_SCROLL)
        v /= 2;
    return v * 100 + (base != 0 ? imax(db_item(s->db, base)->cost_cp, 0) : 0);
}

// --- the effect an item has on its user --------------------------------------------------------------------------
static status sync_effect(session *s, item_id id)
{
    const item *i = item_get(&s->w, id);
    const item_def *d = i != nullptr ? db_item(s->db, i->def) : nullptr;
    const ent_id owner = i != nullptr ? i->owner : 0;
    const bool want = i != nullptr && owner != 0 && d->effect != 0 && d->slot != SLOT_NONE && item_works(s, i);
    eff_id have = 0;
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if ((f->state & EFS_ITEM) && f->item == id) {
            if (want && f->owner == owner)
                have = f->h.id;
            else
                TRY(eff_remove(s, f->h.id));
        }
    ent *e = E(s, owner);
    if (e != nullptr)
        mark_dirty(s, e);
    if (!want || have != 0)
        return DND_OK;
    const apply_args a = {.def = d->effect, .source = owner, .item = id, .state = EFS_ITEM | EFS_MAGICAL,
                          .no_cast = true};
    return eff_apply(s, owner, &a, nullptr);
}

// --- lists ----------------------------------------------------------------------------------------------------------
static void unlink_item(session *s, item *i)
{
    ent *e = E(s, i->owner);
    if (e == nullptr)
        return;
    if (e->item_first == i->h.id) {
        e->item_first = i->next;
    } else {
        for (item *p = item_get(&s->w, e->item_first); p != nullptr; p = item_get(&s->w, p->next))
            if (p->next == i->h.id) {
                p->next = i->next;
                break;
            }
    }
    i->next = 0;
    i->owner = 0;
    mark_dirty(s, e);
}

static void link_item(session *s, ent *e, item *i)
{
    i->owner = e->h.id;
    i->next = 0;
    if (e->item_first == 0) {
        e->item_first = i->h.id;
    } else {
        item *p = item_get(&s->w, e->item_first);
        while (p->next != 0)
            p = item_get(&s->w, p->next);
        p->next = i->h.id;
    }
    mark_dirty(s, e);
}

static bool base_fits(session *s, const item_def *magic, def_id base)
{
    const item_def *b = db_item(s->db, base);
    if (b->rarity != RARITY_NONE)
        return false;
    for (u32 i = 0; i < magic->base_items.n; i++)
        if (magic->base_items.p[i] == base)
            return true;
    if (magic->base_items.n > 0)
        return false;
    if (magic->base_armor != 0)
        return b->armor != ARMOR_NONE && (magic->base_armor & (1u << b->armor));
    if (magic->base_all == 0 && magic->base_any == 0)
        return false;
    return b->cat == ITEM_WEAPON && (b->wprops & magic->base_all) == magic->base_all &&
           (magic->base_any == 0 || (b->wprops & magic->base_any) != 0);
}

static bool needs_base(const item_def *d)
{
    return d->base_items.n > 0 || d->base_armor != 0 || d->base_all != 0 || d->base_any != 0;
}

status give_item(session *s, ent_id who, def_id def, def_id base, i32 qty, item_id *out)
{
    item_id ignored;
    if (out == nullptr)
        out = &ignored;
    *out = 0;
    ent *e = E(s, who);
    if (e == nullptr || db_def(s->db, def)->kind != K_ITEM)
        return refuse(s, DND_E_ARG, "not_an_item", def, who, 0);
    if (qty <= 0)
        return DND_OK;
    const item_def *d = db_item(s->db, def);
    if (def == s->db->wk.gold_piece)
        return change_money(s, who, (i64)qty * 100);
    // Equipment packs arrive unpacked.
    if (d->contents.n > 0 && d->rarity == RARITY_NONE) {
        for (u32 i = 0; i < d->contents.n; i++)
            TRY(give_item(s, who, d->contents.p[i].item, 0, d->contents.p[i].qty * qty, nullptr));
        return DND_OK;
    }
    if (needs_base(d)) {
        for (u32 i = 0; base == 0 && i < s->db->by_kind[K_ITEM].len; i++)
            if (base_fits(s, d, s->db->by_kind[K_ITEM].data[i]))
                base = s->db->by_kind[K_ITEM].data[i];
        if (!base_fits(s, d, base))
            return refuse(s, DND_E_ARG, "wrong_base_item", def, who, 0);
    } else {
        base = 0;
    }
    if (d->stackable)
        for (item_id id = e->item_first; id != 0;) {
            item *i = item_get(&s->w, id);
            if (i->def == def && i->base == base && i->spell == 0 && i->bonus == 0 && !i->lit) {
                i->qty += qty;
                *out = id;
                EMIT(s, ITEM_GAINED, item_gained, 0, .who = who, .gained = id, .item_type = def, .quantity = qty);
                return DND_OK;
            }
            id = i->next;
        }
    const i32 copies = d->stackable ? 1 : qty;
    for (i32 k = 0; k < copies; k++) {
        NEW_ROW(s, TB_ITEM, item, i);
        i->def = def;
        i->base = base;
        i->qty = d->stackable ? qty : 1;
        i->charges = d->charges;
        i->burn_left = d->burn_s;
        i->identified = true;
        const item_id id = i->h.id;
        link_item(s, e, i);
        *out = id;
        EMIT(s, ITEM_GAINED, item_gained, 0, .who = who, .gained = id, .item_type = def, .quantity = i->qty);
        TRY(sync_effect(s, id));
        e = E(s, who);
    }
    return DND_OK;
}

status take_item(session *s, item_id id, i32 qty)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr)
        return DND_OK;
    const ent_id owner = i->owner;
    EMIT(s, ITEM_LOST, item_lost, 0, .who = owner, .lost = id, .item_type = i->def,
         .quantity = imin(qty, i->qty));
    if (qty < i->qty) {
        i->qty -= qty;
        return DND_OK;
    }
    i->slot = SLOT_NONE;
    unlink_item(s, i);
    row_free(&s->w, TB_ITEM, id);
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if ((f->state & EFS_ITEM) && f->item == id)
            TRY(eff_remove(s, f->h.id));
    return DND_OK;
}

status drop_item(session *s, item_id id, point at, i32 qty)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || i->owner == 0)
        return DND_OK;
    const ent_id owner = i->owner;
    EMIT(s, ITEM_LOST, item_lost, 0, .who = owner, .lost = id, .item_type = i->def,
         .quantity = imin(qty, i->qty));
    if (qty < i->qty) { // part of a stack: the rest stays
        NEW_ROW(s, TB_ITEM, item, part);
        const row_hdr h = part->h;
        i = item_get(&s->w, id);
        *part = *i;
        part->h = h;
        part->qty = qty;
        part->slot = SLOT_NONE;
        part->owner = part->next = 0;
        part->pos = at;
        part->thrower = owner;
        i->qty -= qty;
        return DND_OK;
    }
    i->slot = SLOT_NONE;
    unlink_item(s, i);
    i->pos = at;
    i->thrower = owner;
    return sync_effect(s, id);
}

status drop_held(session *s, ent_id who)
{
    static const enum item_slot hands[] = {SLOT_MAIN, SLOT_OFF, SLOT_BOTH};
    for (u32 k = 0; k < countof(hands); k++) {
        const ent *e = E(s, who);
        const item_id id = equipped(s, e, hands[k]);
        const item *i = item_get(&s->w, id);
        if (i == nullptr)
            continue;
        def_id def = 0;
        if (weapon_of(s, i, &def)->armor == ARMOR_SHIELD)
            continue; // strapped to the arm
        TRY(drop_item(s, id, e->pos, i->qty));
    }
    return DND_OK;
}

// --- equipment -----------------------------------------------------------------------------------------------------------
static status swap_cost(session *s, ent *e, const item_def *d)
{
    turn_state *t = &e->turn;
    if (!s->w.hdr->combat.active || !e->in_combat)
        return DND_OK;
    if (d->armor != ARMOR_NONE && d->armor != ARMOR_SHIELD)
        return refuse(s, DND_E_STATE, "takes_too_long_in_combat", 0, e->h.id, 0);
    if (!is_turn_of(s, e->h.id))
        return refuse(s, DND_E_NOT_TURN, "not_your_turn", 0, e->h.id, 0);
    if (d->armor != ARMOR_SHIELD) {
        if (!t->object_used) {
            t->object_used = true;
            return DND_OK;
        }
        if (t->attacks_made > t->swaps || t->attack_open) { // drawing or stowing is part of an attack
            t->swaps++;
            return DND_OK;
        }
    }
    return pay_cost(s, e, COST_ACTION, 1, false, AF_UTILIZE, 0);
}

static status stow(session *s, ent_id who, enum item_slot slot)
{
    const item_id id = equipped(s, E(s, who), slot);
    item *i = item_get(&s->w, id);
    if (i == nullptr)
        return DND_OK;
    i->slot = SLOT_NONE;
    EMIT(s, ITEM_UNEQUIPPED, item_unequipped, 0, .who = who, .unequipped = id);
    return sync_effect(s, id);
}

status equip_item(session *s, ent_id who, item_id id, enum item_slot slot)
{
    const item *i = item_get(&s->w, id);
    def_id def = 0;
    const item_def *d = i != nullptr ? weapon_of(s, i, &def) : nullptr;
    const bool worn = i != nullptr && i->slot == SLOT_ARMOR;
    if (d != nullptr && i->owner == who && !worn && slot != SLOT_CARRIED && d->armor != ARMOR_NONE &&
        d->armor != ARMOR_SHIELD && !s->w.hdr->combat.active && d->don_s > 0)
        TRY(pass_time(s, d->don_s)); // putting on armor takes minutes
    return equip_now(s, who, id, slot);
}

status equip_now(session *s, ent_id who, item_id id, enum item_slot slot)
{
    static const char *const names[] = {
#define X(n, t) t,
        SLOT_LIST(X)
#undef X
    };
    ent *e = E(s, who);
    item *i = item_get(&s->w, id);
    if (e == nullptr || i == nullptr || i->owner != who)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, who, 0);
    def_id def = 0;
    const item_def *d = weapon_of(s, i, &def);
    const item_def *own = db_item(s->db, i->def);
    if (slot == SLOT_NONE) {
        slot = own->slot != SLOT_NONE ? own->slot : d->slot;
        if (slot == SLOT_NONE)
            slot = SLOT_MAIN; // anything can be held (and swung)
        const bool two = (d->wprops & WP_TWO_HANDED) ||
                         ((d->wprops & WP_TWO_HANDED_UNMOUNTED) && e->mount == 0);
        if (slot == SLOT_MAIN && two && size_of(s, e) <= SZ_MEDIUM + 1)
            slot = SLOT_BOTH;
        else if (slot == SLOT_MAIN && equipped(s, e, SLOT_MAIN) != 0 && equipped(s, e, SLOT_OFF) == 0 &&
                 equipped(s, e, SLOT_BOTH) == 0)
            slot = SLOT_OFF;
    }
    if (slot == SLOT_CARRIED || i->slot == slot)
        return DND_OK;
    TRY(swap_cost(s, e, d));
    if (slot == SLOT_BOTH) {
        TRY(stow(s, who, SLOT_MAIN));
        TRY(stow(s, who, SLOT_OFF));
    }
    if (slot == SLOT_MAIN || slot == SLOT_OFF)
        TRY(stow(s, who, SLOT_BOTH));
    if (slot != SLOT_RING) {
        TRY(stow(s, who, slot));
    } else {
        u32 rings = 0;
        for (item_id k = E(s, who)->item_first; k != 0; k = item_get(&s->w, k)->next)
            rings += item_get(&s->w, k)->slot == SLOT_RING;
        if (rings >= 10)
            return refuse(s, DND_E_HANDS, "no_finger_left", 0, who, 0);
    }
    i = item_get(&s->w, id);
    if (i->qty > 1 && slot != SLOT_MAIN) { // wield one of a stack
        TRY(drop_item(s, id, E(s, who)->pos, 1));
        FOR_ROWS(&s->w, TB_ITEM, item, k)
            if (k->owner == 0 && k->thrower == who && k->def == item_get(&s->w, id)->def && k->qty == 1 &&
                k->slot == SLOT_NONE) {
                link_item(s, E(s, who), k);
                i = k;
                id = k->h.id;
            }
    }
    i->slot = (u8)slot;
    mark_dirty(s, E(s, who));
    EMIT(s, ITEM_EQUIPPED, item_equipped, 0, .who = who, .equipped = id, .slot = names[slot]);
    return sync_effect(s, id);
}

status unequip_item(session *s, ent_id who, item_id id)
{
    ent *e = E(s, who);
    item *i = item_get(&s->w, id);
    if (e == nullptr || i == nullptr || i->owner != who || i->slot == SLOT_NONE)
        return refuse(s, DND_E_NOT_FOUND, "not_equipped", 0, who, 0);
    if (db_item(s->db, i->def)->cursed && i->attuned && !i->curse_broken)
        return refuse(s, DND_E_REQUIREMENT, "cursed", i->def, who, 0);
    def_id def = 0;
    const item_def *d = weapon_of(s, i, &def);
    TRY(swap_cost(s, e, d));
    if (d->armor != ARMOR_NONE && d->armor != ARMOR_SHIELD && !s->w.hdr->combat.active && d->doff_s > 0)
        TRY(pass_time(s, d->doff_s));
    return stow(s, who, (enum item_slot)i->slot);
}

// --- attunement and identification -------------------------------------------------------------------------------------------
static i32 attuned_count(session *s, const ent *e)
{
    i32 n = 0;
    for (item_id id = e->item_first; id != 0; id = item_get(&s->w, id)->next)
        n += item_get(&s->w, id)->attuned;
    return n;
}

static status can_attune(session *s, ent *e, const item *i)
{
    const item_def *d = db_item(s->db, i->def);
    if (!d->attune)
        return refuse(s, DND_E_ATTUNEMENT, "needs_no_attunement", i->def, e->h.id, 0);
    if (i->attuned)
        return refuse(s, DND_E_ALREADY, "already_attuned", i->def, e->h.id, 0);
    const i32 limit = stat_value(s, e, ST_ATTUNEMENT, 0, 3, nullptr, nullptr);
    if (attuned_count(s, e) >= limit)
        return refuse(s, DND_E_ATTUNEMENT, "attuned_to_too_many_items", i->def, e->h.id, limit);
    for (item_id id = e->item_first; id != 0; id = item_get(&s->w, id)->next)
        if (item_get(&s->w, id)->attuned && item_get(&s->w, id)->def == i->def)
            return refuse(s, DND_E_ATTUNEMENT, "attuned_to_another_copy", i->def, e->h.id, 0);
    rctx c = ctx_for_entity(s, e->h.id);
    c.item = i->h.id;
    if (!vm_test(&c, d->attune_req))
        return refuse(s, DND_E_ATTUNEMENT, "attunement_prerequisite", i->def, e->h.id, 0);
    return DND_OK;
}

status attune_now(session *s, ent_id who, item_id id)
{
    ent *e = E(s, who);
    item *i = item_get(&s->w, id);
    if (e == nullptr || i == nullptr || i->owner != who)
        return DND_OK;
    TRY(can_attune(s, e, i));
    i->attuned = true;
    EMIT(s, ITEM_ATTUNED, item_attuned, i->def, .who = who, .attuned = id, .active = true);
    return sync_effect(s, id);
}

static status end_attunement(session *s, ent_id who, item_id id)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || i->owner != who || !i->attuned)
        return refuse(s, DND_E_ATTUNEMENT, "not_attuned", 0, who, 0);
    if (db_item(s->db, i->def)->cursed && !i->curse_broken)
        return refuse(s, DND_E_ATTUNEMENT, "cursed", i->def, who, 0);
    i->attuned = false;
    EMIT(s, ITEM_ATTUNED, item_attuned, i->def, .who = who, .attuned = id, .active = false);
    return sync_effect(s, id);
}

status identify_now(session *s, ent_id who, item_id id)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || i->identified)
        return DND_OK;
    i->identified = true;
    EMIT(s, ITEM_IDENTIFIED, item_identified, 0, .who = who, .identified = id, .item_type = i->def);
    return DND_OK;
}

// --- charges, light, money ------------------------------------------------------------------------------------------------------
status spend_charges(session *s, item_id id, i32 n)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || n <= 0)
        return DND_OK;
    ent *user = E(s, i->owner);
    if (user != nullptr && has_tagged_effect(s, user, "use_magic_device")) {
        i32 r = 0;
        TRY(roll_die(s, i->owner, "saves_charges", 6, &r));
        if (r == 6)
            return DND_OK;
    }
    i->charges = (i16)imax(i->charges - n, 0);
    EMIT(s, ITEM_CHARGES, item_charges, i->def, .who = i->owner, .charged = id, .charges = i->charges);
    if (i->charges == 0 && db_item(s->db, i->def)->destroy_on_empty) {
        i32 r = 0;
        TRY(roll_die(s, i->owner, "item_survives", 20, &r));
        if (r == 1) {
            note(s, i->owner, "item_destroyed", i->def, 0);
            return take_item(s, id, i->qty);
        }
    }
    return DND_OK;
}

status recharge_items(session *s, enum usage_per when)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i) {
        const item_def *d = db_item(s->db, i->def);
        for (u32 k = 0; k < s->w.hdr->t[TB_USE].len; k++) { // castings limited per dawn
            use_count *u = row_at(&s->w, TB_USE, k);
            if (k > 0 && u->h.id != 0 && u->item == i->h.id && when == PER_DAWN)
                u->used = 0;
        }
        if (d->charges == 0 || d->recharge_per != when || i->charges >= d->charges)
            continue;
        i32 n = d->charges;
        if (!d->recharge_all)
            TRY(roll_dice(s, i->owner, "item_recharge", d->recharge, &n));
        i->charges = (i16)imin(i->charges + n, d->charges);
        EMIT(s, ITEM_CHARGES, item_charges, i->def, .who = i->owner, .charged = i->h.id, .charges = i->charges);
    }
    return DND_OK;
}

status burn_items(session *s, i64 seconds)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i) {
        const item_def *d = db_item(s->db, i->def);
        if (!i->lit || d->burn_s == 0)
            continue;
        i->burn_left = sat_i32(i->burn_left - seconds);
        if (i->burn_left > 0)
            continue;
        i->lit = false;
        i->burn_left = d->burn_s;
        note(s, i->owner, "light_burned_out", i->def, 0);
        TRY(take_item(s, i->h.id, 1));
    }
    return DND_OK;
}

status change_money(session *s, ent_id who, i64 cp)
{
    ent *e = E(s, who);
    if (e == nullptr || cp == 0)
        return DND_OK;
    if (e->money + cp < 0)
        return refuse(s, DND_E_MONEY, "not_enough_money", 0, who, sat_i32(-cp));
    e->money += cp;
    EMIT(s, MONEY, money, 0, .who = who, .change_cp = sat_i32(cp), .total_cp = sat_i32(e->money));
    return DND_OK;
}

static status buy(session *s, const dnd_command *c)
{
    const i32 qty = imax(c->a, 1);
    if (db_def(s->db, c->def)->kind != K_ITEM)
        return refuse(s, DND_E_ARG, "not_an_item", c->def, c->actor, 0);
    const i32 price = item_value(s, c->def, c->def2);
    if (price < 0)
        return refuse(s, DND_E_REQUIREMENT, "not_for_sale", c->def, c->actor, 0);
    TRY(change_money(s, c->actor, -(i64)price * qty));
    return give_item(s, c->actor, c->def, c->def2, qty * imax(db_item(s->db, c->def)->bundle, 1), nullptr);
}

static status sell(session *s, const dnd_command *c)
{
    const item *i = item_get(&s->w, c->item);
    if (i == nullptr || i->owner != c->actor)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
    const i32 qty = iclamp(c->a > 0 ? c->a : i->qty, 1, i->qty);
    const i32 price = item_value(s, i->def, i->base);
    if (price < 0)
        return refuse(s, DND_E_REQUIREMENT, "nobody_buys_that", i->def, c->actor, 0);
    const item_def *d = db_item(s->db, i->def);
    const i32 percent = d->cat == ITEM_TREASURE ? 100 : option(s, "sell_percent");
    const i64 total = (i64)price * qty * percent / 100 / imax(d->bundle, 1);
    TRY(take_item(s, c->item, qty));
    return change_money(s, c->actor, total);
}

// --- commands ------------------------------------------------------------------------------------------------------------------------
static status transfer(session *s, const dnd_command *c)
{
    item *i = item_get(&s->w, c->item);
    ent *from = E(s, c->actor), *to = E(s, c->target);
    if (from == nullptr || i == nullptr || i->owner != c->actor)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
    if (i->slot != SLOT_NONE && db_item(s->db, i->def)->cursed && i->attuned && !i->curse_broken)
        return refuse(s, DND_E_REQUIREMENT, "cursed", i->def, c->actor, 0);
    const i32 qty = iclamp(c->a > 0 ? c->a : i->qty, 1, i->qty);
    if (to == nullptr)
        return drop_item(s, c->item, from->pos, qty);
    if (distance_ft(s, from, to) > 5)
        return refuse(s, DND_E_RANGE, "too_far_away", i->def, c->target, 5);
    if (from->in_combat && !from->turn.object_used)
        from->turn.object_used = true;
    else if (from->in_combat)
        TRY(pay_cost(s, from, COST_ACTION, 1, false, AF_UTILIZE, 0));
    const def_id def = i->def;
    TRY(drop_item(s, c->item, from->pos, qty));
    FOR_ROWS(&s->w, TB_ITEM, item, k)
        if (k->owner == 0 && k->thrower == c->actor && k->def == def && k->qty == qty) {
            link_item(s, E(s, c->target), k);
            EMIT(s, ITEM_GAINED, item_gained, 0, .who = c->target, .gained = k->h.id, .item_type = def,
                 .quantity = qty);
            return sync_effect(s, k->h.id);
        }
    return DND_OK;
}

status take_up_item(session *s, ent_id who, item_id id)
{
    item *i = item_get(&s->w, id);
    ent *e = E(s, who);
    if (e == nullptr || i == nullptr || i->owner != 0)
        return DND_OK;
    link_item(s, e, i);
    EMIT(s, ITEM_GAINED, item_gained, 0, .who = who, .gained = id, .item_type = i->def, .quantity = i->qty);
    return sync_effect(s, id);
}

static status pick_up(session *s, const dnd_command *c)
{
    const item *i = item_get(&s->w, c->item);
    ent *e = E(s, c->actor);
    if (e == nullptr || i == nullptr || i->owner != 0)
        return refuse(s, DND_E_NOT_FOUND, "nothing_there", 0, c->actor, 0);
    if (distance_point(s, e, i->pos) > 5)
        return refuse(s, DND_E_RANGE, "too_far_away", i->def, c->actor, 5);
    if (e->in_combat && !e->turn.object_used)
        e->turn.object_used = true;
    else if (e->in_combat)
        TRY(pay_cost(s, e, COST_ACTION, 1, false, AF_UTILIZE, 0));
    return take_up_item(s, c->actor, c->item);
}

static status light(session *s, const dnd_command *c)
{
    item *i = item_get(&s->w, c->item);
    ent *e = E(s, c->actor);
    if (e == nullptr || i == nullptr || i->owner != c->actor)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
    const item_def *d = db_item(s->db, i->def);
    if (d->light_bright + d->light_dim == 0)
        return refuse(s, DND_E_REQUIREMENT, "gives_no_light", i->def, c->actor, 0);
    const bool on = c->a != 0;
    if (i->lit == on)
        return DND_OK;
    if (on)
        TRY(pay_cost(s, e, COST_BONUS, 1, false, 0, 0)); // with a Tinderbox
    i->lit = on;
    note(s, c->actor, on ? "light_on" : "light_off", i->def, 0);
    return DND_OK;
}

status item_command(session *s, const dnd_command *c)
{
    ent *e = E(s, c->type == DND_CMD_GIVE_ITEM ? c->target : c->actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, c->actor, 0);
    item *i = item_get(&s->w, c->item);
    switch (c->type) {
    case DND_CMD_GIVE_ITEM: {
        item_id id = 0;
        TRY(give_item(s, c->target, c->def, c->def2, imax(c->a, 1), &id));
        i = item_get(&s->w, id);
        if (i != nullptr && c->c != 0)
            i->identified = false;
        return DND_OK;
    }
    case DND_CMD_TRANSFER: return transfer(s, c);
    case DND_CMD_PICK_UP: return pick_up(s, c);
    case DND_CMD_EQUIP: return equip_item(s, c->actor, c->item, (enum item_slot)iclamp(c->a, 0, SLOT_COUNT - 1));
    case DND_CMD_UNEQUIP: return unequip_item(s, c->actor, c->item);
    case DND_CMD_LIGHT_ITEM: return light(s, c);
    case DND_CMD_BUY: return buy(s, c);
    case DND_CMD_SELL: return sell(s, c);
    case DND_CMD_ATTUNE:
        if (i == nullptr || i->owner != c->actor)
            return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
        TRY(can_attune(s, e, i));
        if (c->a != 0)
            return attune_now(s, c->actor, c->item);
        e->attuning = c->item;
        note(s, c->actor, "will_attune_at_short_rest", i->def, 0);
        return DND_OK;
    case DND_CMD_END_ATTUNEMENT: return end_attunement(s, c->actor, c->item);
    case DND_CMD_IDENTIFY:
        if (i == nullptr)
            return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
        if (c->a != 0)
            return identify_now(s, c->actor, c->item);
        e->studying = c->item;
        note(s, c->actor, "will_study_at_short_rest", 0, 0);
        return DND_OK;
    default: return DND_E_ARG;
    }
}
