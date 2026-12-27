// Script functions: items and everything else.
#include "rules/api/api.h"

// --- items ---------------------------------------------------------------------------------------------------------------------------------------------
FN(give)
{
    item_id id = 0;
    TRY(give_item(c->s, (ent_id)a[0], (def_id)a[1], 0, (i32)a[2], &id));
    *ret = id;
    return DND_OK;
}
FN(consume_item) { return take_item(c->s, (item_id)a[0], (i32)a[1]); }
FN(pick_weapon_type) // a mundane weapon with these properties
{
    session *s = c->s;
    dnd_option o[64];
    u32 n = 0, pick = 0;
    for (u32 i = 0; i < s->db->by_kind[K_ITEM].len && n < countof(o); i++) {
        const def_id id = s->db->by_kind[K_ITEM].data[i];
        const item_def *d = db_item(s->db, id);
        if (d->cat == ITEM_WEAPON && d->rarity == RARITY_NONE && (d->wprops & (a[0] != 0 ? WP_MELEE : ~0u)))
            o[n++] = (dnd_option){.label = db_id(s->db, id), .def = id, .value = id};
    }
    if (n == 0)
        return DND_OK;
    TRY(ask_option(s, actor_of(c), "weapon_type", cause_of(c), o, n, &pick));
    *ret = o[pick].def;
    return DND_OK;
}
FN(equip)
{
    return equip_item(c->s, (ent_id)a[0], (item_id)a[1], SLOT_NONE);
}
FN(enchant)
{
    item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i != nullptr)
        i->bonus = (i8)a[1];
    const ent *e = i != nullptr ? E(c->s, i->owner) : nullptr;
    if (e != nullptr)
        mark_dirty(c->s, E(c->s, i->owner));
    return DND_OK;
}
FN(identify_) { return identify_now(c->s, actor_of(c), (item_id)a[0]); }
FN(break_curses)
{
    const ent *e = who(c, a[0]);
    for (item_id id = e != nullptr ? e->item_first : 0; id != 0;) {
        item *i = item_get(&c->s->w, id);
        if (i->attuned && db_item(c->s->db, i->def)->cursed) {
            i->curse_broken = true;
            *ret = true;
        }
        id = i->next;
    }
    return DND_OK;
}
FN(gain_charges)
{
    item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i != nullptr)
        i->charges = (i16)i64_min(i->charges + a[1], db_item(c->s->db, i->def)->charges);
    return DND_OK;
}
FN(use_charges)
{
    const item *i = item_get(&c->s->w, (item_id)a[0]);
    if (i == nullptr || i->charges < a[1])
        return DND_OK;
    *ret = true;
    return spend_charges(c->s, (item_id)a[0], (i32)a[1]);
}
// Acid and rust eat nonmagical gear: -1 at a time, until it falls apart.
FN(corrode_armor)
{
    session *s = c->s;
    const ent *e = who(c, a[0]);
    item *i = e != nullptr ? item_get(&s->w, equipped(s, e, SLOT_ARMOR)) : nullptr;
    if (i == nullptr || db_item(s->db, i->def)->rarity != RARITY_NONE || i->bonus > 0)
        return DND_OK;
    i->bonus--;
    def_id base = 0;
    note(s, (ent_id)a[0], "armor_corrodes", i->def, i->bonus);
    mark_dirty(s, who(c, a[0]));
    return weapon_of(s, i, &base)->ac + i->bonus <= 10 ? take_item(s, i->h.id, 1) : DND_OK;
}
FN(corrode_weapon)
{
    session *s = c->s;
    item *i = item_get(&s->w, (item_id)a[0]);
    if (i == nullptr || db_item(s->db, i->def)->rarity != RARITY_NONE || i->bonus > 0)
        return DND_OK;
    i->bonus--;
    note(s, i->owner, "weapon_corrodes", i->def, i->bonus);
    return i->bonus <= -5 ? take_item(s, i->h.id, 1) : DND_OK;
}
FN(retrieve) { return take_up_item(c->s, actor_of(c), (item_id)a[0]); }
FN(set_weather)
{
    const ent *e = who(c, actor_of(c));
    if (e != nullptr && e->pos.map != 0 && e->pos.map < MAX_MAPS) {
        map_rec *m = &c->s->w.hdr->maps[e->pos.map];
        m->strong_wind = a[0] != 0;
        m->heavy_rain = a[1] != 0;
    }
    return DND_OK;
}
FN(pay)
{
    ent *e = who(c, a[0]);
    if (e == nullptr || e->money < a[1])
        return DND_OK;
    *ret = true;
    return change_money(c->s, (ent_id)a[0], -a[1]);
}

// --- miscellaneous -----------------------------------------------------------------------------------------------------------------------------------------
FN(narrate)
{
    EMIT(c->s, NARRATIVE, narrative, cause_of(c), .who = actor_of(c), .rule = cause_of(c),
         .text = db_str(c->s->db, (str_id)a[0]));
    return DND_OK;
}
FN(note_)
{
    note(c->s, a[2] != 0 ? (ent_id)a[2] : c->self, db_str(c->s->db, (str_id)a[0]), cause_of(c), (i32)a[1]);
    return DND_OK;
}
FN(roll_on)
{
    i32 r = 0;
    TRY(roll_table(c->s, actor_of(c), (def_id)a[0], c, &r, nullptr));
    *ret = r;
    return DND_OK;
}
FN(spend_hit_die) // rolls and loses one Hit Die; returns the roll, 0 when none are left
{
    ent *e = who(c, a[0]);
    if (e == nullptr)
        return DND_OK;
    i32 die = 0;
    u32 from = 0;
    for (u32 i = 0; i < e->n_cls; i++) {
        const i32 d = DB_GET(c->s->db, class, e->cls[i].cls)->hit_die;
        if (e->cls[i].hd_used < e->cls[i].level && d > die) {
            die = d;
            from = i;
        }
    }
    if (die == 0)
        return DND_OK;
    e->cls[from].hd_used++;
    i32 r = 0;
    TRY(roll_die(c->s, (ent_id)a[0], "hit_die", die, &r));
    *ret = r;
    return DND_OK;
}
FN(regain_hit_dice)
{
    ent *e = who(c, a[0]);
    i64 n = a[1];
    for (u32 i = 0; e != nullptr && i < e->n_cls; i++) {
        const i64 k = i64_min(n, e->cls[i].hd_used);
        e->cls[i].hd_used = (u8)(e->cls[i].hd_used - k);
        n -= k;
    }
    return DND_OK;
}
FN(raise_ability)
{
    ent *e = who(c, a[0]);
    if (e != nullptr && (u32)a[1] < MAX_ABILITIES) {
        e->ability[a[1]] = (u8)iclamp(e->ability[a[1]] + (i32)a[2], 1, (i32)a[3]);
        mark_dirty(c->s, e);
    }
    return DND_OK;
}
FN(pass_time_) { return c->s->w.hdr->combat.active ? DND_OK : pass_time(c->s, a[0]); }
FN(join_fight) { return join_combat(c->s, (ent_id)a[0]); }
FN(swap_initiative)
{
    combat_state *k = &c->s->w.hdr->combat;
    ent *x = who(c, a[0]), *y = who(c, a[1]);
    if (x == nullptr || y == nullptr || !k->active)
        return DND_OK;
    const i16 init = x->init, tie = x->init_tie;
    x->init = y->init;
    x->init_tie = y->init_tie;
    y->init = init;
    y->init_tie = tie;
    for (u32 i = 0; i < k->n; i++)
        k->order[i] = k->order[i] == x->h.id   ? y->h.id
                      : k->order[i] == y->h.id ? x->h.id
                                               : k->order[i];
    EMIT(c->s, INITIATIVE, initiative, cause_of(c), .who = x->h.id, .total = x->init);
    EMIT(c->s, INITIATIVE, initiative, cause_of(c), .who = y->h.id, .total = y->init);
    return DND_OK;
}

// --- table -------------------------------------------------------------------------------------
static const builtin TABLE[] = {
    // items
    {"give", 0, "t:ent, d:itemdef, n:int=1 -> item", give, "Puts items into a creature's possession."},
    {"consume", 0, "i:item, n:int=1", consume_item, "Uses up an item."},
    {"equip", 0, "t:ent, i:item", equip, "Takes an item in hand or puts it on."},
    {"pick_weapon_type", 0, "melee:bool=1 -> itemdef", pick_weapon_type, "Chooses a nonmagical kind of weapon."},
    {"enchant", 0, "i:item, n:int", enchant, "Sets a temporary magic bonus."},
    {"identify", 0, "i:item", identify_, "Reveals an item's properties."},
    {"break_curses", 0, "t:ent -> bool", break_curses, "Lets a creature part with cursed items."},
    {"gain_charges", 0, "i:item, n:int", gain_charges, "Restores charges."},
    {"use_charges", 0, "i:item, n:int=1 -> bool", use_charges, "Expends charges; false if too few."},
    {"corrode_armor", 0, "t:ent", corrode_armor, "Worn nonmagical armor loses 1 AC; at AC 10 it is destroyed."},
    {"corrode_weapon", 0, "i:item", corrode_weapon, "A nonmagical weapon takes -1 to attack rolls; at -5 it is destroyed."},
    {"retrieve", 0, "i:item", retrieve, "An item lying anywhere comes to the actor."},
    {"pay", 0, "t:ent, cp:int -> bool", pay, "Spends money; false if too poor."},
    // miscellaneous
    {"narrate", 0, "text:str", narrate, "Tells the game master about an effect to adjudicate."},
    {"note", 0, "key:str, value:int=0, of:ent=0", note_, "Informs the frontend."},
    {"roll_on", 0, "t:table -> int", roll_on, "Rolls on a random table."},
    {"spend_hit_die", 0, "t:ent -> int", spend_hit_die, "Expends a Hit Die and returns the roll."},
    {"regain_hit_dice", 0, "t:ent, n:int", regain_hit_dice, "Restores expended Hit Dice."},
    {"raise_ability", 0, "t:ent, a:ability, n:int, cap:int=20", raise_ability, "Permanently changes an ability score."},
    {"pass_time", 0, "seconds:int", pass_time_, "Advances the clock outside combat."},
    {"set_weather", 0, "wind:bool, rain:bool", set_weather, "Strong wind and heavy rain where the actor is."},
    {"join_combat", 0, "t:ent", join_fight, "Rolls Initiative for a newcomer."},
    {"swap_initiative", 0, "a:ent, b:ent", swap_initiative, "Two creatures trade places in the turn order."},
};
const builtin_table API_MISC = {TABLE, countof(TABLE)};
