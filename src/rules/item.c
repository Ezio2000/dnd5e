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
    if (d->attune && !is_attuned(i))
        return false;
    return d->slot == SLOT_NONE || d->slot == SLOT_CARRIED || i->slot != SLOT_NONE;
}

i32 item_bonus(session *s, const item *i)
{
    const item_def *d = db_item(s->db, i->def);
    const ent *e = E(s, i->owner);
    if (e != nullptr && e->null_magic > 0)
        return 0; // antimagic
    return i->bonus + (d->attune && !is_attuned(i) ? 0 : d->bonus);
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

enum armor_cat armor_worn(session *s, const ent *e, bool shield)
{
    const item *i = item_get(&s->w, equipped(s, e, shield ? SLOT_OFF : SLOT_ARMOR));
    def_id base = 0;
    if (i == nullptr && e->monster != 0) // a stat block wears the armor among its gear
        for (item_id id = e->item_first; id != 0 && i == nullptr;) {
            const item *j = item_get(&s->w, id);
            const enum armor_cat a = weapon_of(s, j, &base)->armor;
            if (a != ARMOR_NONE && (a == ARMOR_SHIELD) == shield)
                i = j;
            id = j->next;
        }
    const enum armor_cat a = i != nullptr ? weapon_of(s, i, &base)->armor : ARMOR_NONE;
    return (a == ARMOR_SHIELD) == shield ? a : ARMOR_NONE;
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

bool carries_tagged(session *s, const ent *e, const char *tag)
{
    const str_id id = str_find(&s->db->strings, sv_from(tag));
    for (const item *i = item_get(&s->w, e->item_first); i != nullptr && id != 0; i = item_get(&s->w, i->next))
        if (db_has_tag(s->db, i->def, id))
            return true;
    return false;
}

bool shield_hovers(session *s, ent *e)
{
    def_id def = 0;
    const item *i = item_get(&s->w, equipped(s, e, SLOT_OFF));
    return i != nullptr && weapon_of(s, i, &def)->armor == ARMOR_SHIELD && has_flag(s, e, FL_SHIELD_HOVERS);
}

i32 free_hands(session *s, ent *e)
{
    i32 n = 2;
    n -= equipped(s, e, SLOT_MAIN) != 0;
    n -= equipped(s, e, SLOT_OFF) != 0 && !shield_hovers(s, e);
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
    if (d->base_cost > 0)
        return base != 0 ? db_item(s->db, base)->cost_cp * d->base_cost : -1;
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
static status keep_effect(session *s, item_id id, def_id def, ent_id owner, bool want)
{
    bool have = false;
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if ((f->state & EFS_ITEM) && f->item == id && f->def == def) {
            if (want && f->owner == owner)
                have = true;
            else
                TRY(eff_remove(s, f->h.id));
        }
    if (!want || have)
        return DND_OK;
    const apply_args a = {.def = def, .source = owner, .item = id, .state = EFS_ITEM | EFS_MAGICAL,
                          .no_cast = true};
    return eff_apply(s, owner, &a, nullptr);
}

static status sync_effect(session *s, item_id id)
{
    const item *i = item_get(&s->w, id);
    if (i == nullptr)
        return DND_OK;
    const item_def *d = db_item(s->db, i->def);
    const ent_id owner = i->owner;
    const bool works = owner != 0 && d->slot != SLOT_NONE && (!d->while_lit || i->lit) && item_works(s, i);
    ent *e = E(s, owner);
    if (e != nullptr)
        mark_dirty(s, e);
    if (d->effect != 0)
        TRY(keep_effect(s, id, d->effect, owner, works));
    return d->burden != 0 ? keep_effect(s, id, d->burden, owner, owner != 0) : DND_OK;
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
    i->parted = s->w.hdr->time;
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
        i->burn_left = d->fuel != 0 ? 0 : d->burn_s;
        i->identified = true;
        const item_id id = i->h.id;
        if (d->charges_dice != 0) {
            i32 n = 0;
            TRY(roll_dice(s, who, "item_charges", d->charges_dice, &n));
            i = item_get(&s->w, id);
            i->charges = (i16)n;
        }
        link_item(s, e, i);
        *out = id;
        EMIT(s, ITEM_GAINED, item_gained, 0, .who = who, .gained = id, .item_type = def, .quantity = i->qty);
        TRY(sync_effect(s, id));
        e = E(s, who);
    }
    return DND_OK;
}

static status move_contents(session *s, item_id box, ent_id to, point at, u32 depth);

void put_inside(session *s, item *i, item_id box)
{
    if (i->container == box)
        return;
    i->container = box;
    EMIT(s, ITEM_STOWED, item_stowed, 0, .who = i->owner, .stowed = i->h.id, .container = box);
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
    free_uses(s, i->use_first);
    row_free(&s->w, TB_ITEM, id);
    FOR_ROWS(&s->w, TB_ITEM, item, k)
        if (k->container == id)
            put_inside(s, k, 0); // spills out
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if ((f->state & EFS_ITEM) && f->item == id)
            TRY(eff_remove(s, f->h.id));
    return DND_OK;
}

// Takes some items off a stack; they belong to nobody yet.
static status split_stack(session *s, item_id id, i32 qty, item_id *out)
{
    NEW_ROW(s, TB_ITEM, item, part);
    const row_hdr h = part->h;
    item *i = item_get(&s->w, id);
    *part = *i;
    part->h = h;
    part->qty = qty;
    part->slot = SLOT_NONE;
    part->owner = part->next = 0;
    part->container = 0;
    part->use_first = 0;
    part->thrower = i->owner;
    i->qty -= qty;
    *out = part->h.id;
    return DND_OK;
}

// What a container holds goes wherever it goes: to its new owner or to the ground.
static status move_contents(session *s, item_id box, ent_id to, point at, u32 depth)
{
    if (depth > 4)
        return DND_OK;
    FOR_ROWS(&s->w, TB_ITEM, item, k) {
        if (k->container != box)
            continue;
        const item_id id = k->h.id;
        if (k->owner != 0)
            EMIT(s, ITEM_LOST, item_lost, 0, .who = k->owner, .lost = id, .item_type = k->def, .quantity = k->qty);
        unlink_item(s, k);
        k->pos = at;
        ent *e = E(s, to);
        if (e != nullptr) {
            link_item(s, e, k);
            EMIT(s, ITEM_GAINED, item_gained, 0, .who = to, .gained = id, .item_type = k->def, .quantity = k->qty);
            EMIT(s, ITEM_STOWED, item_stowed, 0, .who = to, .stowed = id, .container = box);
        }
        TRY(sync_effect(s, id));
        TRY(move_contents(s, id, to, at, depth + 1));
    }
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
        item_id part = 0;
        TRY(split_stack(s, id, qty, &part));
        item_get(&s->w, part)->pos = at;
        return DND_OK;
    }
    i->slot = SLOT_NONE;
    i->container = 0;
    unlink_item(s, i);
    i->pos = at;
    i->thrower = owner;
    TRY(sync_effect(s, id));
    return move_contents(s, id, 0, at, 0);
}

// --- spent ammunition ---------------------------------------------------------------------------------------------------
status leave_ammunition(session *s, ent_id who, def_id def, def_id base)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->spent && i->thrower == who && i->def == def && i->base == base) {
            i->qty++;
            return DND_OK;
        }
    NEW_ROW(s, TB_ITEM, item, k);
    const row_hdr h = k->h;
    *k = (item){.h = h, .def = def, .base = base, .qty = 1, .identified = true, .spent = true, .thrower = who,
                .pos = {.map = MAP_ELSEWHERE}};
    return DND_OK;
}

i32 spent_ammunition(session *s, ent_id who)
{
    i32 n = 0;
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->spent && i->thrower == who)
            n += i->qty;
    return n;
}

void forget_ammunition(session *s, ent_id who)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->spent && (who == 0 || i->thrower == who))
            row_free(&s->w, TB_ITEM, i->h.id);
}

status gather_ammunition(session *s, ent_id who)
{
    i32 left = spent_ammunition(s, who) / 2;
    for (u32 pass = 0; pass < 2; pass++) // half of every kind, then what rounding has left over
        FOR_ROWS(&s->w, TB_ITEM, item, i) {
            if (!i->spent || i->thrower != who)
                continue;
            const i32 n = imin(pass == 0 ? i->qty / 2 : i->qty % 2, left);
            left -= n;
            TRY(give_item(s, who, i->def, i->base, n, nullptr));
        }
    forget_ammunition(s, who);
    return DND_OK;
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

static const char *const SLOT_WORDS[] = {
#define X(n, t) t,
    SLOT_LIST(X)
#undef X
};

// A stat block's attack named after a piece of the creature's gear takes that very thing: whoever makes a guard drop its
// spear has taken away its Spear attack.
def_id gear_for(session *s, const ent *e, def_id action)
{
    if (e->monster == 0 || e->form != 0)
        return 0;
    const monster_def *m = db_monster(s->db, e->monster);
    const char *id = db_id(s->db, action), *name = id;
    for (const char *p = id; *p != '\0'; p++)
        if (*p == '.')
            name = p + 1;
    for (u32 i = 0; i < m->gear.n; i++)
        if (sv_is(sv_from(name), db_id(s->db, m->gear.p[i].item)))
            return m->gear.p[i].item;
    return 0;
}

bool lacks_weapon(session *s, const ent *e, def_id action)
{
    const def_id gear = gear_for(s, e, action);
    return gear != 0 && find_item(s, e, gear) == 0;
}

void hold_weapon(session *s, ent *e, item_id id)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || i->slot == SLOT_MAIN || i->slot == SLOT_BOTH || i->slot == SLOT_OFF)
        return;
    static const enum item_slot hands[] = {SLOT_MAIN, SLOT_BOTH};
    for (u32 k = 0; k < countof(hands); k++) {
        item *other = item_get(&s->w, equipped(s, e, hands[k]));
        if (other == nullptr)
            continue;
        other->slot = SLOT_NONE;
        EMIT(s, ITEM_UNEQUIPPED, item_unequipped, 0, .who = e->h.id, .unequipped = other->h.id);
    }
    i->slot = (db_item(s->db, i->def)->wprops & WP_TWO_HANDED) != 0 ? SLOT_BOTH : SLOT_MAIN;
    mark_dirty(s, e);
    EMIT(s, ITEM_EQUIPPED, item_equipped, 0, .who = e->h.id, .equipped = id, .slot = SLOT_WORDS[i->slot]);
}

// A stat block comes with its armor on and its Shield on the arm, whatever its hands are doing.
void wear_armor(session *s, ent *e, item_id id)
{
    item *i = item_get(&s->w, id);
    def_id def = 0;
    if (i == nullptr)
        return;
    i->slot = weapon_of(s, i, &def)->armor == ARMOR_SHIELD ? SLOT_OFF : SLOT_ARMOR;
    mark_dirty(s, e);
    EMIT(s, ITEM_EQUIPPED, item_equipped, 0, .who = e->h.id, .equipped = id, .slot = SLOT_WORDS[i->slot]);
}

// --- equipment -----------------------------------------------------------------------------------------------------------
static status swap_cost(session *s, ent *e, const item_def *d, bool on)
{
    turn_state *t = &e->turn;
    if (!s->w.hdr->combat.active || !e->in_combat)
        return DND_OK;
    if (d->slot == SLOT_ORBIT) // tossed into the air as a Magic action, seized with a Utilize action
        return pay_cost(s, e, COST_ACTION, 1, on, on ? AF_MAGIC : AF_UTILIZE, 0);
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

static status put_away(session *s, item_id id)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || i->slot == SLOT_NONE)
        return DND_OK;
    i->slot = SLOT_NONE;
    EMIT(s, ITEM_UNEQUIPPED, item_unequipped, 0, .who = i->owner, .unequipped = id);
    return sync_effect(s, id);
}

static status stow(session *s, ent_id who, enum item_slot slot)
{
    return put_away(s, equipped(s, E(s, who), slot));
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
    ent *e = E(s, who);
    item *i = item_get(&s->w, id);
    if (e == nullptr || i == nullptr || i->owner != who)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, who, 0);
    def_id def = 0;
    const item_def *d = weapon_of(s, i, &def);
    const item_def *own = db_item(s->db, i->def);
    if (slot == SLOT_NONE) {
        slot = own->slot != SLOT_NONE && (own->slot != SLOT_CARRIED || d->slot == SLOT_NONE) ? own->slot : d->slot;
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
    TRY(swap_cost(s, e, own->slot == SLOT_ORBIT ? own : d, true));
    if (slot == SLOT_BOTH) {
        TRY(stow(s, who, SLOT_MAIN));
        if (!shield_hovers(s, E(s, who)))
            TRY(stow(s, who, SLOT_OFF));
    }
    if (slot == SLOT_MAIN || slot == SLOT_OFF)
        TRY(stow(s, who, SLOT_BOTH));
    if (slot != SLOT_RING && slot != SLOT_ORBIT) {
        TRY(stow(s, who, slot));
    } else {
        u32 worn = 0;
        for (item_id k = E(s, who)->item_first; k != 0; k = item_get(&s->w, k)->next)
            worn += item_get(&s->w, k)->slot == slot;
        if (slot == SLOT_RING && worn >= 10)
            return refuse(s, DND_E_HANDS, "no_finger_left", 0, who, 0);
        if (slot == SLOT_ORBIT && worn >= 3)
            return refuse(s, DND_E_LIMIT, "three_stones_orbit_already", i->def, who, 3);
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
                EMIT(s, ITEM_GAINED, item_gained, 0, .who = who, .gained = id, .item_type = k->def, .quantity = 1);
            }
    }
    i->slot = (u8)slot;
    i->container = 0;
    mark_dirty(s, E(s, who));
    EMIT(s, ITEM_EQUIPPED, item_equipped, 0, .who = who, .equipped = id, .slot = SLOT_WORDS[slot]);
    return sync_effect(s, id);
}

status unequip_item(session *s, ent_id who, item_id id)
{
    ent *e = E(s, who);
    item *i = item_get(&s->w, id);
    if (e == nullptr || i == nullptr || i->owner != who || i->slot == SLOT_NONE)
        return refuse(s, DND_E_NOT_FOUND, "not_equipped", 0, who, 0);
    if (db_item(s->db, i->def)->cursed && is_attuned(i) && !i->curse_broken)
        return refuse(s, DND_E_REQUIREMENT, "cursed", i->def, who, 0);
    def_id def = 0;
    const item_def *d = weapon_of(s, i, &def);
    const item_def *own = db_item(s->db, i->def);
    TRY(swap_cost(s, e, own->slot == SLOT_ORBIT ? own : d, false));
    if (d->armor != ARMOR_NONE && d->armor != ARMOR_SHIELD && !s->w.hdr->combat.active && d->doff_s > 0)
        TRY(pass_time(s, d->doff_s));
    return put_away(s, id); // not just any item in that slot: there may be several rings
}

// --- attunement and identification -------------------------------------------------------------------------------------------
static i32 attuned_count(session *s, const ent *e)
{
    i32 n = 0;
    FOR_ROWS(&s->w, TB_ITEM, item, i) // the bond lasts for a while even if the item is elsewhere
        n += i->attuned_to == e->h.id;
    return n;
}

static status end_bond(session *s, item *i)
{
    const ent_id who = i->attuned_to;
    if (who == 0)
        return DND_OK;
    i->attuned_to = 0;
    EMIT(s, ITEM_ATTUNED, item_attuned, i->def, .who = who, .attuned = i->h.id, .active = false);
    return sync_effect(s, i->h.id);
}

static status can_attune(session *s, ent *e, const item *i)
{
    const item_def *d = db_item(s->db, i->def);
    if (!d->attune)
        return refuse(s, DND_E_ATTUNEMENT, "needs_no_attunement", i->def, e->h.id, 0);
    if (is_attuned(i))
        return refuse(s, DND_E_ALREADY, "already_attuned", i->def, e->h.id, 0);
    const i32 limit = stat_value(s, e, ST_ATTUNEMENT, 0, 3, nullptr, nullptr);
    if (attuned_count(s, e) >= limit)
        return refuse(s, DND_E_ATTUNEMENT, "attuned_to_too_many_items", i->def, e->h.id, limit);
    FOR_ROWS(&s->w, TB_ITEM, item, k)
        if (k->attuned_to == e->h.id && k->def == i->def && k != i)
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
    TRY(end_bond(s, i)); // nobody shares it
    i->attuned_to = who;
    EMIT(s, ITEM_ATTUNED, item_attuned, i->def, .who = who, .attuned = id, .active = true);
    return sync_effect(s, id);
}

static status end_attunement(session *s, ent_id who, item_id id)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || i->owner != who || !is_attuned(i))
        return refuse(s, DND_E_ATTUNEMENT, "not_attuned", 0, who, 0);
    if (db_item(s->db, i->def)->cursed && !i->curse_broken)
        return refuse(s, DND_E_ATTUNEMENT, "cursed", i->def, who, 0);
    return end_bond(s, i);
}

status end_bonds(session *s, ent_id who)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->attuned_to == who)
            TRY(end_bond(s, i));
    return DND_OK;
}

// Attunement ends if the item has been more than 100 feet away for at least 24 hours.
status bonds_fade(session *s)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i) {
        const ent *e = E(s, i->attuned_to), *holder = E(s, i->owner);
        if (e == nullptr || holder == e)
            continue;
        const point there = holder != nullptr ? holder->pos : i->pos;
        if (there.map == e->pos.map && point_distance(there, e->pos) <= 100)
            i->parted = s->w.hdr->time;
        else if (s->w.hdr->time - i->parted >= 24 * 3'600)
            TRY(end_bond(s, i));
    }
    return DND_OK;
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
    const item_def *d = db_item(s->db, i->def);
    if (i->charges > 0)
        return DND_OK;
    if (d->on_empty.at != 0) {
        rctx c = ctx_for_entity(s, i->owner);
        c.item = id;
        return vm_run(&c, d->on_empty, nullptr);
    }
    i32 r = 1;
    if (d->destroy_on_empty)
        TRY(roll_die(s, i->owner, "item_survives", 20, &r));
    if (r > 1 || (!d->destroy_on_empty && !d->used_up))
        return DND_OK;
    note(s, i->owner, "item_destroyed", i->def, 0);
    return take_item(s, id, i->qty);
}

// `n` of a stack become other items. The new kind may need the old item as its mundane base.
status turn_into(session *s, item_id id, def_id def, i32 n, item_id *out)
{
    item_id fresh = 0;
    if (out != nullptr)
        *out = 0;
    const item *i = item_get(&s->w, id);
    if (i == nullptr || def == 0)
        return DND_OK;
    const ent_id owner = i->owner;
    const def_id base = i->base != 0 ? i->base : i->def;
    const enum item_slot slot = (enum item_slot)i->slot;
    n = iclamp(n, 1, i->qty);
    const bool whole = n == i->qty;
    TRY(take_item(s, id, n));
    TRY(give_item(s, owner, def, needs_base(db_item(s->db, def)) ? base : 0, n, &fresh));
    if (out != nullptr)
        *out = fresh;
    item *k = item_get(&s->w, fresh);
    if (k != nullptr && whole && slot != SLOT_NONE && k->slot == SLOT_NONE) {
        k->slot = (u8)slot;
        mark_dirty(s, E(s, owner));
        return sync_effect(s, fresh);
    }
    return DND_OK;
}

status recharge_items(session *s, enum usage_per when)
{
    FOR_ROWS(&s->w, TB_ITEM, item, i) {
        const item_def *d = db_item(s->db, i->def);
        TRY(recharge_item(s, i, when));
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
        const ent *e = E(s, i->owner);
        while (i->burn_left <= 0 && d->fuel != 0 && e != nullptr && find_item(s, e, d->fuel) != 0) {
            TRY(take_item(s, find_item(s, e, d->fuel), 1)); // refilled in passing
            i->burn_left = sat_i32((i64)i->burn_left + d->burn_s);
        }
        if (i->burn_left > 0)
            continue;
        const item_id id = i->h.id;
        i->lit = false;
        i->burn_left = d->fuel != 0 ? 0 : d->burn_s;
        note(s, i->owner, "light_burned_out", i->def, 0);
        if (d->fuel != 0)
            TRY(sync_effect(s, id));
        else
            TRY(take_item(s, id, 1));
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

// Spell Scrolls: the level of the spell determines save DC, attack bonus and value (twice what scribing it costs).
static const struct {
    i16 dc, attack;
    i32 gp;
} SCROLLS[10] = {{13, 5, 30},     {13, 5, 50},      {13, 5, 200},     {15, 7, 300},     {15, 7, 2'000},
                 {17, 9, 3'000},  {17, 9, 20'000},  {18, 10, 25'000}, {18, 10, 30'000}, {19, 11, 100'000}};

static status check_inscription(session *s, def_id def, def_id spell)
{
    if (def == s->db->wk.spell_scroll ? db_def(s->db, spell)->kind == K_SPELL : spell == 0)
        return DND_OK;
    return refuse(s, DND_E_ARG, def == s->db->wk.spell_scroll ? "which_spell" : "holds_no_spell", def, 0, 0);
}

void inscribe(session *s, item_id id, def_id spell)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || spell == 0)
        return;
    const i32 level = db_spell(s->db, spell)->level;
    i->spell = spell;
    i->spell_level = (u8)level;
    i->spell_dc = SCROLLS[level].dc;
    i->spell_atk = SCROLLS[level].attack;
}

static status buy(session *s, const dnd_command *c)
{
    const i32 qty = imax(c->a, 1);
    const def_id spell = (def_id)c->d;
    if (db_def(s->db, c->def)->kind != K_ITEM)
        return refuse(s, DND_E_ARG, "not_an_item", c->def, c->actor, 0);
    TRY(check_inscription(s, c->def, spell));
    const i32 price = spell != 0 ? SCROLLS[db_spell(s->db, spell)->level].gp * 100 : item_value(s, c->def, c->def2);
    if (price < 0)
        return refuse(s, DND_E_REQUIREMENT, "not_for_sale", c->def, c->actor, 0);
    TRY(change_money(s, c->actor, -(i64)price * qty));
    item_id id = 0;
    TRY(give_item(s, c->actor, c->def, c->def2, qty * imax(db_item(s->db, c->def)->bundle, 1), &id));
    inscribe(s, id, spell);
    return DND_OK;
}

static status sell(session *s, const dnd_command *c)
{
    const item *i = item_get(&s->w, c->item);
    if (i == nullptr || i->owner != c->actor)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
    const i32 qty = iclamp(c->a > 0 ? c->a : i->qty, 1, i->qty);
    const i32 price = i->def == s->db->wk.spell_scroll && i->spell != 0 ? SCROLLS[i->spell_level % 10].gp * 100
                                                                        : item_value(s, i->def, i->base);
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
    if (i->slot != SLOT_NONE && db_item(s->db, i->def)->cursed && is_attuned(i) && !i->curse_broken)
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
    item_id moved = c->item;
    EMIT(s, ITEM_LOST, item_lost, 0, .who = c->actor, .lost = c->item, .item_type = def, .quantity = qty);
    if (qty < i->qty) {
        TRY(split_stack(s, c->item, qty, &moved));
    } else {
        i->slot = SLOT_NONE;
        i->container = 0;
        unlink_item(s, i);
        TRY(sync_effect(s, moved));
    }
    link_item(s, E(s, c->target), item_get(&s->w, moved));
    EMIT(s, ITEM_GAINED, item_gained, 0, .who = c->target, .gained = moved, .item_type = def, .quantity = qty);
    TRY(sync_effect(s, moved));
    return move_contents(s, moved, c->target, from->pos, 0);
}

// --- containers -------------------------------------------------------------------------------------------------------
static i32 weight_of(session *s, const item *i, u32 depth)
{
    const item_def *d = db_item(s->db, i->def);
    i64 w = (i64)item_weight(s, i) * i->qty;
    if (d->capacity > 0 && depth < 5 && !db_has_tag(s->db, i->def, str_find(&s->db->strings, SV("extradimensional"))))
        FOR_ROWS(&s->w, TB_ITEM, item, k)
            if (k->container == i->h.id)
                w += weight_of(s, k, depth + 1);
    return sat_i32(w);
}

// One extradimensional space inside another tears a hole into the Astral Plane.
static status astral_rift(session *s, item_id one, item_id other, point at)
{
    note(s, item_get(&s->w, one)->owner, "rift_to_the_astral_plane", item_get(&s->w, other)->def, 10);
    TRY(take_item(s, one, 1));
    TRY(take_item(s, other, 1));
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (e->kind == ENT_CREATURE && !e->dead && e->pos.map == at.map && distance_point(s, e, at) <= 10) {
            const ent_id who = e->h.id;
            TRY(relocate(s, who, (point){.map = MAP_ELSEWHERE}, true));
            TRY(leave_combat(s, who));
        }
    return DND_OK;
}

static status stow_item(session *s, const dnd_command *c)
{
    ent *e = E(s, c->actor);
    item *i = item_get(&s->w, c->item), *box = item_get(&s->w, (item_id)c->a);
    if (e == nullptr || i == nullptr || i->owner != c->actor || (c->a != 0 && (box == nullptr || box->owner != c->actor)))
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
    if (i->container == (item_id)c->a)
        return DND_OK;
    if (e->in_combat && !e->turn.object_used)
        e->turn.object_used = true;
    else if (e->in_combat)
        TRY(pay_cost(s, e, COST_ACTION, 1, false, AF_UTILIZE, 0));
    if (box == nullptr) {
        put_inside(s, i, 0);
        return DND_OK;
    }
    const item_def *d = db_item(s->db, box->def);
    for (const item *k = box; k != nullptr; k = item_get(&s->w, k->container))
        if (k == i)
            return refuse(s, DND_E_ARG, "inside_itself", i->def, c->actor, 0);
    if (d->capacity == 0)
        return refuse(s, DND_E_REQUIREMENT, "not_a_container", box->def, c->actor, 0);
    const i32 qty = iclamp(c->b > 0 ? c->b : i->qty, 1, i->qty);
    i64 inside = (i64)weight_of(s, i, 0) * qty / i->qty;
    FOR_ROWS(&s->w, TB_ITEM, item, k)
        if (k->container == box->h.id)
            inside += weight_of(s, k, 0);
    if (inside > d->capacity)
        return refuse(s, DND_E_LIMIT, "container_full", box->def, c->actor, d->capacity / 100);
    if (i->slot != SLOT_NONE)
        TRY(unequip_item(s, c->actor, c->item));
    const str_id folded = str_find(&s->db->strings, SV("extradimensional"));
    i = item_get(&s->w, c->item);
    if (folded != 0 && db_has_tag(s->db, i->def, folded) && db_has_tag(s->db, item_get(&s->w, (item_id)c->a)->def, folded))
        return astral_rift(s, c->item, (item_id)c->a, E(s, c->actor)->pos);
    item_id part = c->item;
    if (qty < i->qty) {
        const def_id def = i->def;
        TRY(split_stack(s, c->item, qty, &part));
        link_item(s, E(s, c->actor), item_get(&s->w, part));
        EMIT(s, ITEM_LOST, item_lost, 0, .who = c->actor, .lost = c->item, .item_type = def, .quantity = qty);
        EMIT(s, ITEM_GAINED, item_gained, 0, .who = c->actor, .gained = part, .item_type = def, .quantity = qty);
    }
    put_inside(s, item_get(&s->w, part), (item_id)c->a);
    mark_dirty(s, E(s, c->actor));
    return DND_OK;
}

status take_up_item(session *s, ent_id who, item_id id)
{
    item *i = item_get(&s->w, id);
    ent *e = E(s, who);
    if (e == nullptr || i == nullptr || i->owner != 0)
        return DND_OK;
    i->container = 0;
    link_item(s, e, i);
    EMIT(s, ITEM_GAINED, item_gained, 0, .who = who, .gained = id, .item_type = i->def, .quantity = i->qty);
    TRY(sync_effect(s, id));
    return move_contents(s, id, who, E(s, who)->pos, 0);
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

status put_out(session *s, item_id id)
{
    item *i = item_get(&s->w, id);
    if (i == nullptr || !i->lit)
        return DND_OK;
    i->lit = false;
    note(s, i->owner, "light_put_out", i->def, 0);
    return sync_effect(s, id);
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
    if (on) {
        if (flame_goes_out(s, e, i->def))
            return refuse(s, DND_E_REQUIREMENT, "wind_or_rain_puts_it_out", i->def, c->actor, 0);
        if (d->fuel != 0 && i->burn_left <= 0) {
            const item_id oil = find_item(s, e, d->fuel);
            if (oil == 0)
                return refuse(s, DND_E_REQUIREMENT, "no_fuel", d->fuel, c->actor, 0);
            TRY(take_item(s, oil, 1));
            i->burn_left = d->burn_s;
        }
        const bool magic = db_has_tag(s->db, i->def, str_find(&s->db->strings, SV("lit_by_magic")));
        TRY(pay_cost(s, e, magic ? COST_ACTION : COST_BONUS, 1, magic, magic ? AF_MAGIC : 0, 0)); // or a Tinderbox
    }
    i->lit = on;
    note(s, c->actor, on ? "light_on" : "light_off", i->def, 0);
    return sync_effect(s, c->item);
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
        TRY(check_inscription(s, c->def, (def_id)c->d));
        TRY(give_item(s, c->target, c->def, c->def2, imax(c->a, 1), &id));
        inscribe(s, id, (def_id)c->d);
        i = item_get(&s->w, id);
        if (i != nullptr && c->c != 0)
            i->identified = false;
        return DND_OK;
    }
    case DND_CMD_TRANSFER: return transfer(s, c);
    case DND_CMD_PICK_UP: return pick_up(s, c);
    case DND_CMD_STOW: return stow_item(s, c);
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
