// Spellcasting: access to spells, slots and components, casting, readying, preparing.
#include "engine/session.h"

// --- access ----------------------------------------------------------------------------------------------------------
static bool class_has_ritual_book(session *s, def_id cls)
{
    return db_def(s->db, cls)->kind == K_CLASS && DB_GET(s->db, class, cls)->caster.ritual_book;
}

// Spellcasting ability picked for a feature, or for the feature it is an option of.
static u8 chosen_ability(session *s, ent_id who, def_id effect_id)
{
    const ent *e = E(s, who);
    for (def_id d = effect_id; d != 0; d = db_def(s->db, d)->parent)
        for (u32 row = e->choice_first; row != 0;) {
            const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
            if (k->effect == d && k->kind == CH_ABILITY)
                return (u8)k->value;
            row = k->next;
        }
    return NO_INDEX;
}

bool grant_active(session *s, ent *e, const effect *f, const spell_grant *g)
{
    const defn *o = db_def(s->db, f->origin);
    const i32 level = o->kind == K_CLASS || o->kind == K_SUBCLASS ? class_level_of(s, e, f->origin) : e->level;
    if (level < g->min_level && e->monster == 0)
        return false;
    rctx c = ctx_for_effect(s, f);
    return vm_test(&c, g->when);
}

spell_access find_spell(session *s, ent *e, def_id spell)
{
    spell_access a = {.ability = NO_INDEX};
    const spell_def *sp = db_spell(s->db, spell);
    if (e->form == 0 || (e->form_keep & FORM_CAN_CAST)) {
        for (u32 row = e->spell_first; row != 0;) {
            const known_spell *k = row_at(&s->w, TB_KNOWN, row);
            row = k->next;
            if (k->spell != spell)
                continue;
            if (k->flags & (KN_PREPARED | KN_ALWAYS | KN_CANTRIP)) {
                a.ok = true;
                a.with_slots = sp->level > 0;
                a.at_will |= sp->level == 0 || (k->flags & KN_AT_WILL);
                a.ritual |= sp->ritual;
                a.cls = k->cls;
                a.ability = k->ability;
                if (k->free_per != PER_NONE) {
                    a.free_left = 1 - uses_spent(s, e->h.id, 0, spell);
                    a.grant_key = spell;
                }
            } else if ((k->flags & KN_BOOK) && sp->ritual && class_has_ritual_book(s, k->cls)) {
                a.ok = a.ritual = true;
                if (a.ability == NO_INDEX) {
                    a.cls = k->cls;
                    a.ability = k->ability;
                }
            }
        }
        effect *f;
        def_id def;
        const effect_def *d;
        for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
            for (u32 i = 0; i < d->spells.n; i++) {
                const spell_grant *g = &d->spells.p[i];
                if (g->spell != spell || !grant_active(s, e, f, g))
                    continue;
                a.self_only = g->self_only && !a.ok; // prepared some other way it is unrestricted
                a.ok = true;
                a.with_slots |= g->slots && sp->level > 0;
                a.at_will |= g->at_will || sp->level == 0;
                a.ritual |= sp->ritual && !g->at_will;
                if (a.ability == NO_INDEX) {
                    a.ability = g->ability != 0xFF ? g->ability : chosen_ability(s, e->h.id, def);
                    a.cls = f->origin;
                    if (a.ability == NO_INDEX)
                        a.ability = (u8)spell_ability_of(s, e, f->origin);
                }
                if (g->pool != 0 && resource_left(s, e, g->pool) > 0) {
                    a.free_left = resource_left(s, e, g->pool);
                    a.grant_key = g->pool;
                    a.free_level = g->cast_level;
                } else if (g->per != PER_NONE) {
                    a.free_left = num_now(s, e->h.id, f->h.id, g->uses) - uses_spent(s, e->h.id, 0, spell);
                    a.grant_key = spell;
                    a.free_level = g->cast_level;
                }
            }
    }
    const monster_def *m = stat_block(s, e);
    for (u32 i = 0; m != nullptr && !a.ok && i < m->actions.n; i++) {
        const action_def *q = db_action(s->db, m->actions.p[i]);
        for (u32 k = 0; k < q->spells.n; k++) {
            const monster_spell *ms = &q->spells.p[k];
            if (ms->spell != spell)
                continue;
            a = (spell_access){.ok = true, .ability = q->cast_ability, .ms = ms, .ms_action = m->actions.p[i],
                               .dc = q->dc.k > 0 ? q->dc.k : 0, .atk = q->cast_attack,
                               .self_only = ms->self_only, .free_level = ms->level, .at_will = ms->uses == 0,
                               .grant_key = spell};
            a.free_left = ms->uses == 0 ? 99 : ms->uses - uses_spent(s, e->h.id, 0, spell);
            break;
        }
    }
    return a;
}

u32 list_spells(session *s, ent *e, def_id *out, u32 cap)
{
    u32 n = 0;
    if (e->kind == ENT_OBJECT)
        return 0;
    for (u32 row = e->spell_first; row != 0;) {
        const known_spell *k = row_at(&s->w, TB_KNOWN, row);
        row = k->next;
        const bool castable = (k->flags & (KN_PREPARED | KN_ALWAYS | KN_CANTRIP)) ||
                              ((k->flags & KN_BOOK) && db_spell(s->db, k->spell)->ritual);
        bool dup = !castable;
        for (u32 i = 0; i < n && !dup; i++)
            dup = out[i] == k->spell;
        if (!dup && n < cap)
            out[n++] = k->spell;
    }
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->spells.n; i++) {
            bool dup = !grant_active(s, e, f, &d->spells.p[i]);
            for (u32 k = 0; k < n && !dup; k++)
                dup = out[k] == d->spells.p[i].spell;
            if (!dup && n < cap)
                out[n++] = d->spells.p[i].spell;
        }
    const monster_def *m = stat_block(s, e);
    for (u32 i = 0; m != nullptr && i < m->actions.n; i++) {
        const action_def *q = db_action(s->db, m->actions.p[i]);
        for (u32 k = 0; k < q->spells.n; k++)
            if (n < cap)
                out[n++] = q->spells.p[k].spell;
    }
    return n;
}

// --- components and slots --------------------------------------------------------------------------------------------
static bool has_focus(session *s, ent *e, def_id cls)
{
    if (has_tagged_effect(s, e, "spellcasting_focus"))
        return true;
    const caster_spec *k = caster_spec_of(s, e, cls);
    const u8 kinds = k != nullptr ? k->focus : 0xFF; // species and feats leave it open
    const def_id instruments = db_find(s->db, K_ITEM, "musical_instrument");
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        const item_def *d = db_item(s->db, i->def);
        if (d->component_pouch || (d->focus_arcane && (kinds & 1)) || (d->focus_druid && (kinds & 2)) ||
            (d->focus_holy && (kinds & 4)) || ((kinds & 8) && d->group != 0 && d->group == instruments))
            return true;
        id = i->next;
    }
    return false;
}

static status check_components(session *s, ent *e, const use_ctx *u)
{
    const spell_def *sp = u->sp;
    const ent_id who = e->h.id;
    const item *worn = item_get(&s->w, equipped(s, e, SLOT_ARMOR));
    if (has_flag(s, e, FL_CANT_CAST) || e->null_magic > 0 ||
        (u->cost == COST_ACTION && has_flag(s, e, FL_NO_MAGIC_ACTION)))
        return refuse(s, DND_E_REQUIREMENT, "cannot_cast", u->spell, who, 0);
    if (worn != nullptr && e->monster == 0 && !has_flag(s, e, FL_ARMOR_CAST)) {
        def_id base = 0;
        const item_def *a = weapon_of(s, worn, &base);
        derive(s, e);
        if (!(e->d.armor_prof & (1u << a->armor)))
            return refuse(s, DND_E_REQUIREMENT, "untrained_armor", u->spell, who, 0);
    }
    if (u->no_components)
        return DND_OK;
    if ((sp->components & COMP_V) && !u->subtle && (has_flag(s, e, FL_CANT_SPEAK) || has_flag(s, e, FL_SILENCED)))
        return refuse(s, DND_E_COMPONENT, "cannot_speak", u->spell, who, 0);
    if (e->monster != 0)
        return DND_OK; // stat blocks come with what they need
    if (e->form != 0 && (sp->components & COMP_M) && (sp->material_cp > 0 || sp->consumed))
        return refuse(s, DND_E_COMPONENT, "not_in_this_form", u->spell, who, 0);
    if (!u->subtle && (sp->components & (COMP_S | COMP_M)) && option(s, "strict_hands") != 0 && free_hands(s, e) == 0 &&
        !has_flag(s, e, FL_WAR_CASTER) && !((sp->components & COMP_M) && has_focus(s, e, u->cls)))
        return refuse(s, DND_E_HANDS, "needs_free_hand", u->spell, who, 0);
    if (!(sp->components & COMP_M) || u->no_material)
        return DND_OK;
    if (sp->material_cp == 0)
        return u->subtle || has_focus(s, e, u->cls) || option(s, "strict_materials") == 0
                   ? DND_OK
                   : refuse(s, DND_E_COMPONENT, "needs_focus_or_pouch", u->spell, who, 0);
    // Costly components are bought from the caster's purse; durable ones only once.
    if (!sp->consumed && has_choice(s, who, CH_COMPONENT, u->spell))
        return DND_OK;
    return e->money >= sp->material_cp
               ? DND_OK
               : refuse(s, DND_E_MONEY, "cannot_afford_component", u->spell, who, sp->material_cp);
}

static status consume_components(session *s, const use_ctx *u)
{
    ent *e = E(s, u->actor);
    if (u->no_components || u->no_material || e->monster != 0 || !(u->sp->components & COMP_M) ||
        u->sp->material_cp == 0)
        return DND_OK;
    if (!u->sp->consumed) {
        if (has_choice(s, u->actor, CH_COMPONENT, u->spell))
            return DND_OK;
        TRY(record_choice(s, u->actor, u->spell, 0, CH_COMPONENT, u->spell));
    }
    return change_money(s, u->actor, -(i64)u->sp->material_cp);
}

status check_slot(session *s, ent *e, const use_ctx *u)
{
    if (s->w.hdr->combat.active && e->in_combat && e->slot_turn == s->w.hdr->turn_no &&
        option(s, "one_slot_per_turn") != 0)
        return refuse(s, DND_E_NO_SLOT, "one_spell_slot_per_turn", u->spell, e->h.id, 0);
    return DND_OK;
}

status take_slot(session *s, use_ctx *u)
{
    bool keep = false;
    fire_args a = {.role = {u->actor}, .ctx = {.s = s, .use = u, .cancel = &keep}};
    TRY(fire(s, EV_SPEND_SLOT, &a));
    ent *e = E(s, u->actor);
    if (keep) {
        e->slot_turn = s->w.hdr->turn_no;
        return DND_OK;
    }
    return spend_slot(s, e, u->slot_spent, u->pact);
}

typedef struct slot_choice {
    u8 level;
    bool pact, free;
} slot_choice;

static u32 slot_choices(session *s, ent *e, const spell_def *sp, const spell_access *a, slot_choice *out)
{
    u32 n = 0;
    if (a->at_will || a->free_left > 0)
        out[n++] = (slot_choice){.level = (u8)imax(sp->level, a->free_level), .free = true};
    if (!a->with_slots)
        return n;
    for (u32 lv = sp->level; lv <= 9; lv++)
        if (slots_left(s, e, lv) > 0)
            out[n++] = (slot_choice){.level = (u8)lv};
    const i32 pl = pact_level(s, e);
    if (pl >= sp->level && pact_max(s, e) > e->pact_used)
        out[n++] = (slot_choice){.level = (u8)pl, .pact = true};
    return n;
}

static status choose_slot(session *s, use_ctx *u, const spell_access *a, i32 wanted)
{
    ent *e = E(s, u->actor);
    slot_choice c[12];
    const u32 n = slot_choices(s, e, u->sp, a, c);
    if (n == 0 && a->ritual && !a->with_slots && a->grant_key == 0)
        return refuse(s, DND_E_NOT_PREPARED, "only_as_a_ritual", u->spell, u->actor, 0);
    if (n == 0)
        return refuse(s, a->with_slots ? DND_E_NO_SLOT : DND_E_NO_USES, "no_spell_slot", u->spell, u->actor, 0);
    u32 pick = 0;
    if (wanted > 0) {
        while (pick < n && (c[pick].free || c[pick].level != wanted))
            pick++;
        if (pick == n)
            return refuse(s, DND_E_NO_SLOT, "no_slot_of_that_level", u->spell, u->actor, wanted);
    } else if (n > 1) {
        static const char *const labels[] = {"free", "slot_1", "slot_2", "slot_3", "slot_4", "slot_5",
                                             "slot_6", "slot_7", "slot_8", "slot_9"};
        dnd_option opts[12];
        for (u32 i = 0; i < n; i++)
            opts[i] = (dnd_option){.label = c[i].free ? "free" : c[i].pact ? "pact_slot" : labels[c[i].level],
                                   .value = c[i].level};
        TRY(ask_option(s, u->actor, "slot", u->spell, opts, n, &pick));
    }
    u->slot = c[pick].level;
    u->free = c[pick].free;
    u->pact = c[pick].pact;
    u->slot_spent = u->free ? 0 : u->slot;
    return DND_OK;
}

// --- spells kept for later (Ring of Spell Storing) -------------------------------------------------------------------
i32 stored_levels(session *s, item_id box)
{
    i32 sum = 0;
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->container == box && i->spell != 0)
            sum += i->spell_level;
    return sum;
}

// A creature casts one of its spells into an item, which keeps the level, DC and modifiers it was cast with.
status store_spell(session *s, item_id box, ent_id by, i32 most, bool *ok)
{
    *ok = false;
    ent *e = E(s, by);
    const def_id def = db_find(s->db, K_ITEM, "stored_spell");
    if (e == nullptr || item_get(&s->w, box) == nullptr || def == 0 || most < 1)
        return DND_OK;
    def_id known[256];
    const u32 n = list_spells(s, e, known, countof(known));
    dnd_option o[128];
    slot_choice c[12];
    u32 k = 0, pick = 0;
    for (u32 i = 0; i < n && k < countof(o); i++) {
        const spell_def *sp = db_spell(s->db, known[i]);
        const spell_access a = find_spell(s, e, known[i]);
        const u32 slots = sp->level > 0 && a.ok ? slot_choices(s, e, sp, &a, c) : 0;
        bool fits = false;
        for (u32 q = 0; q < slots; q++)
            fits |= c[q].level <= most;
        if (fits)
            o[k++] = (dnd_option){.label = db_id(s->db, known[i]), .def = known[i], .value = known[i]};
    }
    if (k == 0)
        return refuse(s, DND_E_NO_SLOT, "nothing_to_store", item_get(&s->w, box)->def, by, most);
    TRY(ask_option(s, by, "store_spell", item_get(&s->w, box)->def, o, k, &pick));
    e = E(s, by);
    const def_id spell = o[pick].def;
    const spell_access a = find_spell(s, e, spell);
    use_ctx u = {.actor = by, .spell = spell, .sp = db_spell(s->db, spell)};
    TRY(choose_slot(s, &u, &a, 0));
    e = E(s, by);
    if (u.slot > most)
        return refuse(s, DND_E_LIMIT, "no_room_for_that_level", spell, by, most);
    if (!u.free)
        TRY(spend_slot(s, e, u.slot, u.pact));
    else if (a.grant_key != 0 && !a.at_will)
        TRY(uses_add(s, by, 0, a.grant_key, 1));
    item_id id = 0;
    TRY(give_item(s, item_get(&s->w, box)->owner, def, 0, 1, &id));
    item *i = item_get(&s->w, id);
    e = E(s, by);
    if (i == nullptr || e == nullptr)
        return DND_OK;
    const u32 ability = a.ability != NO_INDEX ? a.ability : spell_ability_of(s, e, a.cls);
    put_inside(s, i, box);
    i->spell = spell;
    i->spell_level = u.slot;
    i->spell_ability = (u8)ability;
    i->spell_mod = (i8)(ability != NO_INDEX ? ability_mod(s, e, ability) : 0);
    i->spell_dc = (i16)(a.dc != 0 ? a.dc : ability != NO_INDEX ? spell_dc_of(s, e, ability) : 8 + prof_bonus(s, e));
    i->spell_atk = (i16)(a.atk != 0               ? a.atk
                         : ability != NO_INDEX ? spell_attack_of(s, e, ability)
                                                  : prof_bonus(s, e));
    *ok = true;
    return DND_OK;
}

// --- casting ---------------------------------------------------------------------------------------------------------
const item_cast *item_casts(const session *s, item_id id, def_id spell)
{
    const item *i = item_get(&s->w, id);
    const item_def *d = i != nullptr ? db_item(s->db, i->def) : nullptr;
    for (u32 k = 0; d != nullptr && k < d->casts.n; k++)
        if (d->casts.p[k].spell == spell)
            return &d->casts.p[k];
    return nullptr;
}

static status cast_from_item(session *s, use_ctx *u, const dnd_command *cmd)
{
    const item *i = item_get(&s->w, cmd->item);
    ent *e = E(s, u->actor);
    if (i == nullptr || i->owner != u->actor)
        return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, u->actor, 0);
    u->item = cmd->item;
    u->from_item = u->free = u->no_components = true;
    if (i->spell == u->spell && i->spell != 0) { // Spell Scroll
        const u8 level = i->spell_level;
        const i16 dc = i->spell_dc, atk = i->spell_atk;
        const item *box = item_get(&s->w, i->container);
        if (box != nullptr && i->def == db_find(s->db, K_ITEM, "stored_spell")) { // with whoever's numbers cast it
            if (!item_works(s, box))
                return refuse(s, DND_E_REQUIREMENT, "item_not_ready", box->def, u->actor, 0);
            u->ability = i->spell_ability;
            u->mod = i->spell_mod;
            u->slot = level;
            u->dc = dc;
            u->atk = atk;
            return DND_OK;
        }
        const bool anybody = option(s, "open_scrolls") != 0;
        if (!anybody && !on_spell_list(s, e, u->spell)) {
            if (!has_tagged_effect(s, e, "use_magic_device"))
                return refuse(s, DND_E_REQUIREMENT, "not_on_your_spell_list", u->spell, u->actor, 0);
            u->ability = 3; // a Thief relies on Intelligence
        }
        // A scroll beyond the reader's own magic may fail and is lost then.
        i32 top = 0;
        for (u32 k = 0; k < e->n_cls; k++)
            top = imax(top, max_spell_level(s, e, e->cls[k].cls));
        const bool hard = u->ability == 3 && !on_spell_list(s, e, u->spell) ? level > 1 : level > top;
        if (hard && !anybody && e->monster == 0) {
            bool ok = false;
            const u32 arcana = db_index(s->db, s->db->wk.arcana);
            const u32 skill = u->ability == 3 ? arcana : NO_INDEX;
            const u32 ability = u->ability == 3 ? 3 : spell_ability_of(s, e, 0);
            TRY(ability_check(s, u->actor, ability, skill, 0, 10 + level, 0, i->def, 0, &ok, nullptr));
            if (!ok) {
                u->cancelled = true;
                EMIT(s, SPELL_FAILED, spell_failed, i->def, .who = u->actor, .spell = u->spell,
                     .reason = "scroll_failed");
                return take_item(s, u->item, 1);
            }
        }
        u->slot = level;
        u->dc = dc;
        u->atk = atk;
        return DND_OK;
    }
    if (!item_works(s, i))
        return refuse(s, DND_E_REQUIREMENT, "item_not_ready", i->def, u->actor, 0);
    const item_cast *q = item_casts(s, cmd->item, u->spell);
    if (q == nullptr)
        return refuse(s, DND_E_ARG, "item_does_not_cast_that", i->def, u->actor, 0);
    const i32 base = imax(q->level, u->sp->level);
    const i32 level = iclamp(cmd->a > 0 ? cmd->a : base, base, imax(q->max_level, base));
    const i32 charges = q->charges + (level - base) * q->charges_per_level;
    if (q->per != PER_NONE) {
        if (uses_spent(s, u->actor, cmd->item, u->spell) >= q->uses)
            return refuse(s, DND_E_NO_USES, "no_uses_left", i->def, u->actor, 0);
        TRY(uses_add(s, u->actor, cmd->item, u->spell, 1));
    }
    if (i->charges < charges)
        return refuse(s, DND_E_NO_USES, "not_enough_charges", i->def, u->actor, i->charges);
    if (charges > 0)
        TRY(spend_charges(s, cmd->item, charges));
    u->charges = charges;
    u->slot = (u8)level;
    u->dc = q->dc;
    u->atk = q->attack;
    u->self_only = q->self_only;
    u->how = q;
    return DND_OK;
}

// "If you cast a spell that has a casting time of 1 minute or longer, you must take the Magic action on each turn of
// that casting, and you must maintain Concentration while you do so. If your Concentration is broken, the spell fails,
// but you don't expend a spell slot." Every `cast` of the same spell is one turn's work.
// "Nor can you cast a level 1+ spell on this turn after modifying a spell in this way."
static bool after_quickening(const session *s, const ent *e, const spell_def *sp)
{
    return sp->level > 0 && s->w.hdr->combat.active && e->in_combat && e->quick_turn == s->w.hdr->turn_no;
}

static effect *begun_casting(session *s, const ent *e, def_id spell)
{
    effect *f = eff_get(&s->w, eff_find(s, e, s->db->wk.casting, 0));
    return f != nullptr && f->vars[0] == spell ? f : nullptr;
}

static i32 ritual_minutes(session *s) { return iclamp(option(s, "ritual_minutes"), 0, 1'440); }

static status keep_casting(session *s, ent *e, use_ctx *u, bool *done)
{
    const ent_id who = e->h.id;
    const i32 turns = (u->sp->act.minutes + (u->ritual ? ritual_minutes(s) : 0)) * 10;
    eff_id id = eff_find(s, e, s->db->wk.casting, 0);
    effect *f = begun_casting(s, e, u->spell);
    const bool goes_on = f != nullptr && f->vars[3] == u->ritual;
    if (!goes_on) {
        TRY(check_components(s, e, u));
        if (!u->free)
            TRY(check_slot(s, e, u));
    }
    TRY(pay_cost(s, e, COST_ACTION, 1, true, 0, 0));
    if (!goes_on) {
        TRY(eff_remove(s, id));
        use_ctx held = *u;
        held.concentration = true;
        held.seconds = turns * 6 + 60;
        const apply_args a = {.def = s->db->wk.casting, .source = who, .use = &held,
                              .vars = {u->spell, u->slot, turns, u->ritual, 1}, .n_vars = 5};
        TRY(eff_apply(s, who, &a, &id));
        f = eff_get(&s->w, id);
        if (f == nullptr)
            return DND_OK;
    }
    f->vars[4] = 1;
    u->slot = (u8)f->vars[1];
    if (--f->vars[2] > 0) {
        note(s, who, "casting_continues", u->spell, (i32)f->vars[2]);
        return DND_OK;
    }
    *done = true;
    return eff_remove(s, id);
}

status cast_spell(session *s, ent_id actor, def_id spell, const dnd_command *cmd)
{
    ent *e = E(s, actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, actor, 0);
    if (db_def(s->db, spell)->kind != K_SPELL)
        return refuse(s, DND_E_ARG, "not_a_spell", spell, actor, 0);
    if (e->dead)
        return refuse(s, DND_E_DEAD, "dead", 0, actor, 0);
    if (has_flag(s, e, FL_CANT_ACT))
        return refuse(s, DND_E_INCAPACITATED, "incapacitated", spell, actor, 0);
    const spell_def *sp = db_spell(s->db, spell);
    use_ctx u = {.actor = actor, .spell = spell, .sp = sp, .act = &sp->act, .ability = NO_INDEX,
                 .cost = sp->act.cost, .slot = sp->level};
    if (sp->act.triggers.n > 0 && cmd->c == 0)
        return refuse(s, DND_E_REQUIREMENT, "needs_its_trigger", spell, actor, 0);
    if (sp->act.triggers.n == 0 && s->w.hdr->combat.active && e->in_combat && !is_turn_of(s, actor))
        return refuse(s, DND_E_NOT_TURN, "not_your_turn", spell, actor, 0); // before anything is asked
    if (after_quickening(s, e, sp))
        return refuse(s, DND_E_REQUIREMENT, "quickened_a_spell_this_turn", spell, actor, 0);
    const spell_access *a = nullptr;
    spell_access found;
    if (cmd->item != 0) {
        TRY(cast_from_item(s, &u, cmd));
        if (u.cancelled)
            return pay_cost(s, E(s, actor), u.cost, 1, u.cost == COST_ACTION, 0, 0);
    } else {
        found = find_spell(s, e, spell);
        a = &found;
        if (!a->ok)
            return refuse(s, DND_E_NOT_PREPARED, "spell_not_prepared", spell, actor, 0);
        u.cls = a->cls;
        u.ability = a->ability;
        u.dc = a->dc;
        u.atk = a->atk;
        u.no_components = a->ms != nullptr && (db_action(s->db, a->ms_action)->flags & AF_BARE) != 0;
        if (cmd->b != 0) {
            if (!a->ritual)
                return refuse(s, DND_E_REQUIREMENT, "not_a_ritual", spell, actor, 0);
            u.ritual = u.free = true;
            u.cost = COST_TIME;
            if (sp->act.minutes == 0 && ritual_minutes(s) == 0) { // as quickly as any other spell, but not in a fight
                if (s->w.hdr->combat.active && e->in_combat)
                    return refuse(s, DND_E_STATE, "takes_too_long_in_combat", spell, actor, 0);
                u.cost = COST_FREE;
            }
        } else if (sp->level > 0 || a->ms != nullptr) {
            const effect *begun = begun_casting(s, e, spell);
            TRY(choose_slot(s, &u, a, begun != nullptr ? (i32)begun->vars[1] : cmd->a));
        } else {
            u.free = true;
        }
    }
    if (u.cost == COST_TIME && e->in_combat && cmd->item == 0) {
        bool done = false;
        TRY(keep_casting(s, e, &u, &done));
        if (!done)
            return DND_OK;
        u.cost = COST_FREE; // paid for with all those turns
    }
    // Metamagic and the like may change cost, range or components before anything is checked.
    TRY(declare_use(s, &u));
    e = E(s, actor);
    if (sp->act.requires.at != 0) {
        rctx c = ctx_for_entity(s, actor);
        c.use = &u;
        if (!vm_test(&c, sp->act.requires))
            return refuse(s, DND_E_REQUIREMENT,
                          sp->act.requires_text != 0 ? db_str(s->db, sp->act.requires_text) : "requirement_not_met",
                          spell, actor, 0);
    }
    TRY(check_components(s, e, &u));
    if (!u.free)
        TRY(check_slot(s, e, &u));
    // Monsters may cast as one of the options of an open Multiattack.
    if (a != nullptr && a->ms != nullptr && u.cost == COST_ACTION) {
        TRY(monster_cast_cost(s, e, a->ms_action));
        u.readied = true;
    } else {
        TRY(check_cost(s, e, u.cost, 1, u.cost == COST_ACTION, 0, 0));
    }
    if (u.cost == COST_TIME) {
        i64 seconds = (i64)(sp->act.minutes + (u.ritual ? ritual_minutes(s) : 0)) * 60;
        const effect *begun = begun_casting(s, e, spell);
        if (begun != nullptr) { // the fight is over, the rest goes undisturbed
            seconds = begun->vars[2] * 6;
            TRY(eff_remove(s, begun->h.id));
        }
        TRY(pass_time(s, seconds));
        if (E(s, actor) == nullptr || E(s, actor)->dead)
            return DND_OK;
    }
    if (a != nullptr && u.free && a->grant_key != 0 && !a->at_will && !u.ritual)
        TRY(uses_add(s, actor, 0, a->grant_key, 1));
    TRY(consume_components(s, &u));
    if ((a != nullptr && a->self_only) || u.self_only) {
        u.targets[0] = actor;
        u.n = 1;
    }
    return perform(s, &u, cmd);
}

status may_cast(session *s, ent_id who, def_id spell, bool bare)
{
    const spell_def *sp = db_spell(s->db, spell);
    const use_ctx u = {.actor = who, .spell = spell, .sp = sp, .act = &sp->act, .ability = NO_INDEX,
                       .cost = COST_FREE, .no_components = bare, .no_material = true};
    return check_components(s, E(s, who), &u);
}

bool needs_no_components(const use_ctx *u) { return u == nullptr || u->item != 0 || (u->act->flags & AF_BARE) != 0; }

status cast_free(session *s, use_ctx *parent, ent_id actor, def_id spell, i32 level, const ent_id *targets,
                 u32 n, point at, bool has_point, rctx *trigger, const dnd_command *cmd, bool bare)
{
    if (E(s, actor) == nullptr || spell == 0)
        return DND_OK;
    const spell_def *sp = db_spell(s->db, spell);
    use_ctx u = {.actor = actor, .spell = spell, .sp = sp, .act = &sp->act, .ability = NO_INDEX,
                 .cost = COST_FREE, .slot = (u8)imax(level, sp->level), .free = true,
                 .no_components = bare, .no_material = true, .readied = true, .trigger = trigger};
    if (parent != nullptr) {
        u.ability = parent->ability;
        u.dc = parent->dc;
        u.atk = parent->atk;
        u.mod = parent->mod;
        u.item = parent->item;
    }
    const enum target_kind k = sp->act.tgt.kind;
    if (n > 0 && (k == TGT_CREATURE || k == TGT_ANY || k == TGT_OBJECT || k == TGT_CORPSE)) {
        u.n = umin(n, MAX_TARGETS);
        memcpy(u.targets, targets, u.n * sizeof(ent_id));
    }
    if (has_point) {
        u.point = at;
        u.has_point = true;
    }
    return perform(s, &u, cmd);
}

bool spell_available(session *s, ent *e, def_id spell)
{
    const spell_def *sp = db_spell(s->db, spell);
    const spell_access a = find_spell(s, e, spell);
    slot_choice c[12];
    use_ctx u = {.actor = e->h.id, .spell = spell, .sp = sp, .act = &sp->act, .cls = a.cls};
    if (!a.ok || has_flag(s, e, FL_CANT_ACT) || after_quickening(s, e, sp) || slot_choices(s, e, sp, &a, c) == 0 ||
        check_cost(s, e, sp->act.cost == COST_TIME && e->in_combat ? COST_ACTION : sp->act.cost, 1, false, 0, 0) !=
            DND_OK ||
        check_components(s, e, &u) != DND_OK)
        return false;
    return a.at_will || a.free_left > 0 || check_slot(s, e, &u) == DND_OK;
}

ent_id trigger_subject(ent_id who, const rctx *t)
{
    if (t->mover != 0)
        return t->mover;
    if (t->atk != nullptr)
        return t->atk->attacker == who ? t->atk->target : t->atk->attacker;
    if (t->dmg != nullptr)
        return t->dmg->dealer == who ? t->dmg->target : t->dmg->dealer;
    if (t->use != nullptr)
        return t->use->actor;
    return t->test != nullptr ? t->test->roller : t->who;
}

status trigger_use(session *s, ent_id who, action_src src, def_id spell, rctx *trigger)
{
    ent *e = E(s, who);
    use_ctx u = {.actor = who, .ability = NO_INDEX, .trigger = trigger};
    if (spell != 0) {
        const spell_access a = find_spell(s, e, spell);
        u.spell = spell;
        u.sp = db_spell(s->db, spell);
        u.act = &u.sp->act;
        u.cls = a.cls;
        u.ability = a.ability;
        u.dc = a.dc;
        u.atk = a.atk;
        u.slot = u.sp->level;
        TRY(choose_slot(s, &u, &a, 0));
        if (u.free && a.grant_key != 0 && !a.at_will)
            TRY(uses_add(s, who, 0, a.grant_key, 1));
        TRY(consume_components(s, &u));
    } else {
        u.action = src.action;
        u.act = db_action(s->db, src.action);
        u.via = src.via;
        u.item = src.item;
        u.via_zone = src.zone;
        u.from_item = src.item != 0 && src.via == 0;
        inherit_numbers(s, e, &u);
    }
    u.cost = u.act->cost;
    // The creature that caused the event is the natural target of the response.
    const ent_id subject = trigger_subject(who, trigger);
    const enum target_kind k = u.act->tgt.kind;
    if ((k == TGT_CREATURE || k == TGT_ANY) && u.act->tgt.count.code.at == 0 && u.act->tgt.count.k == 1 &&
        subject != 0) {
        u.targets[0] = subject;
        u.n = 1;
    }
    return perform(s, &u, nullptr);
}

// --- Ready -----------------------------------------------------------------------------------------------------------
// Variables of the `readied` effect: what is held, spell slot, trigger kind, watched creature, range.
enum ready_kind : u8 { READY_MANUAL, READY_APPROACH, READY_ATTACK, READY_CAST, READY_MOVE };

status ready_command(session *s, const dnd_command *c)
{
    ent *e = E(s, c->actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, c->actor, 0);
    if (!s->w.hdr->combat.active)
        return refuse(s, DND_E_STATE, "not_in_combat", 0, c->actor, 0);
    const def_kind kind = db_def(s->db, c->def)->kind;
    use_ctx u = {.actor = c->actor, .ability = NO_INDEX, .cost = COST_ACTION,
                 .act = db_action(s->db, s->db->wk.ready), .action = s->db->wk.ready};
    if (kind == K_SPELL) {
        // The spell is cast now and its energy held with Concentration.
        const spell_access a = find_spell(s, e, c->def);
        u.spell = c->def;
        u.sp = db_spell(s->db, c->def);
        if (!a.ok || u.sp->act.cost != COST_ACTION)
            return refuse(s, DND_E_NOT_PREPARED, "cannot_ready_that_spell", c->def, c->actor, 0);
        u.cls = a.cls;
        u.ability = a.ability;
        u.slot = u.sp->level;
        u.act = &u.sp->act;
        TRY(choose_slot(s, &u, &a, c->a));
        TRY(check_components(s, e, &u));
        if (!u.free)
            TRY(check_slot(s, e, &u));
        TRY(consume_components(s, &u));
        u.concentration = true;
        u.seconds = 6;
    } else if (c->def == s->db->wk.attack) {
        const item *w = item_get(&s->w, c->item);
        if (c->item != 0 && (w == nullptr || w->owner != c->actor))
            return refuse(s, DND_E_NOT_FOUND, "no_such_item", 0, c->actor, 0);
    } else if (c->def != 0) {
        const action_src src = find_action(s, e, c->def);
        if (src.action == 0)
            return refuse(s, DND_E_REQUIREMENT, "action_not_available", c->def, c->actor, 0);
    }
    TRY(pay_cost(s, e, COST_ACTION, 1, kind == K_SPELL, 0, 0));
    if (kind == K_SPELL && !u.free)
        TRY(take_slot(s, &u));
    const apply_args a = {.def = s->db->wk.readied, .source = c->actor, .use = kind == K_SPELL ? &u : nullptr,
                          .until = until_pack(UNTIL_TURN_START, c->actor),
                          .vars = {c->def, u.slot, c->b, c->target, c->c != 0 ? c->c : 5, c->item}, .n_vars = 6};
    TRY(eff_apply(s, c->actor, &a, nullptr));
    EMIT(s, READIED, readied, s->db->wk.ready, .who = c->actor, .action = c->def,
         .trigger = c->text != nullptr ? c->text : "");
    return DND_OK;
}

// The readied attack, if the target is where the weapon can strike it; otherwise the creature goes on waiting.
static status ready_attack(session *s, ent_id who, eff_id held, item_id weapon, ent_id target)
{
    ent *e = E(s, who);
    if (weapon == 0) // whatever is in hand by now, or a fist
        weapon = equipped(s, e, SLOT_MAIN) != 0 ? equipped(s, e, SLOT_MAIN) : equipped(s, e, SLOT_BOTH);
    const item *w = item_get(&s->w, weapon);
    if (w != nullptr && w->slot != SLOT_MAIN && w->slot != SLOT_OFF && w->slot != SLOT_BOTH)
        TRY(equip_item(s, who, weapon, SLOT_NONE));
    const attack_req r = {.attacker = who, .target = target, .item = weapon, .as_reaction = true};
    atk_ctx *a = arena_new(&s->tmp, atk_ctx);
    if (a == nullptr)
        return DND_E_NOMEM;
    TRY(attack_prepare(s, &r, a));
    TRY(pay_cost(s, E(s, who), COST_REACTION, 1, false, 0, 0));
    TRY(eff_remove(s, held));
    return attack_resolve(s, a);
}

// Releases whatever the creature holds ready, using its Reaction.
status release_ready(session *s, ent_id who, const dnd_command *cmd, rctx *trigger)
{
    ent *e = E(s, who);
    const eff_id id = e != nullptr ? eff_find(s, e, s->db->wk.readied, 0) : 0;
    const effect *f = eff_get(&s->w, id);
    if (f == nullptr)
        return refuse(s, DND_E_STATE, "nothing_readied", 0, who, 0);
    const def_id what = (def_id)f->vars[0];
    const u8 slot = (u8)f->vars[1];
    if (what == s->db->wk.attack)
        return ready_attack(s, who, id, (item_id)f->vars[5],
                            cmd != nullptr ? cmd->target : trigger != nullptr ? trigger_subject(who, trigger) : 0);
    TRY(pay_cost(s, e, COST_REACTION, 1, false, 0, 0));
    if (db_def(s->db, what)->kind == K_SPELL) {
        const cast_rec *k = cast_get(&s->w, f->cast);
        use_ctx parent = {.ability = k != nullptr ? k->ability : NO_INDEX, .dc = f->dc, .atk = f->atk,
                          .mod = k != nullptr ? k->mod : 0};
        TRY(eff_remove(s, id));
        const ent_id one = cmd == nullptr && trigger != nullptr ? trigger_subject(who, trigger) : 0;
        return cast_free(s, &parent, who, what, slot, &one, one != 0, (point){}, false, nullptr, cmd, true);
    }
    TRY(eff_remove(s, id));
    e = E(s, who);
    if (what == 0) { // readied movement
        if (cmd == nullptr || !cmd->has_point)
            return DND_OK;
        const i16 used = e->turn.moved;
        e->turn.moved = 0;
        TRY(move_to(s, who, (point){.x = cmd->point.x, .y = cmd->point.y, .z = cmd->point.z, .map = e->pos.map},
                    MM_ANY));
        e = E(s, who);
        if (e != nullptr)
            e->turn.moved = used;
        return DND_OK;
    }
    const action_src src = find_action(s, e, what);
    if (src.action == 0)
        return DND_OK;
    use_ctx u = {.actor = who, .action = what, .act = db_action(s->db, what), .via = src.via,
                 .via_zone = src.zone, .item = src.item, .ability = NO_INDEX, .cost = COST_REACTION,
                 .readied = true};
    inherit_numbers(s, e, &u);
    if (trigger != nullptr && u.act->tgt.kind != TGT_SELF && u.act->tgt.kind != TGT_NONE) {
        u.targets[0] = trigger_subject(who, trigger);
        u.n = u.targets[0] != 0;
    }
    return perform(s, &u, cmd);
}

// --- learning and preparing ------------------------------------------------------------------------------------------
bool on_class_list(session *s, def_id spell, def_id cls)
{
    const spell_def *sp = db_spell(s->db, spell);
    for (u32 i = 0; i < sp->classes.n; i++)
        if (cls == 0 || sp->classes.p[i] == cls)
            return true;
    return false;
}

bool class_offers(session *s, ent *e, def_id spell, def_id list, def_id cls)
{
    if (on_class_list(s, spell, list))
        return true;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->lists.n; i++)
            if (f->origin == cls && on_class_list(s, spell, d->lists.p[i]))
                return true;
    return false;
}

bool on_spell_list(session *s, ent *e, def_id spell)
{
    if (find_spell(s, e, spell).ok)
        return true;
    for (u32 i = 0; i < e->n_cls; i++)
        if (on_class_list(s, spell, e->cls[i].cls))
            return true;
    return e->monster != 0;
}

status learn_spell(session *s, ent_id who, def_id spell, def_id cls, u8 flags, u8 ability, u8 free_per)
{
    ent *e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    for (u32 row = e->spell_first; row != 0;) {
        known_spell *k = row_at(&s->w, TB_KNOWN, row);
        if (k->spell == spell && k->cls == cls) {
            k->flags |= flags;
            if (free_per != PER_NONE)
                k->free_per = free_per;
            mark_dirty(s, e);
            return DND_OK;
        }
        row = k->next;
    }
    NEW_ROW(s, TB_KNOWN, known_spell, k);
    k->owner = who;
    k->spell = spell;
    k->cls = cls;
    k->flags = flags;
    k->ability = ability;
    k->free_per = free_per;
    k->next = e->spell_first;
    e->spell_first = id_index(k->h.id);
    mark_dirty(s, e);
    return DND_OK;
}

// Clears flags of the spells a class provides (spell 0 = all); what no flag keeps is forgotten.
void forget_spells(session *s, ent *e, def_id cls, def_id spell, u8 flags)
{
    for (u32 *at = &e->spell_first; *at != 0;) {
        known_spell *k = row_at(&s->w, TB_KNOWN, *at);
        if (k->cls == cls && (spell == 0 || k->spell == spell)) {
            k->flags &= (u8)~flags;
            if (flags & KN_ALWAYS)
                k->free_per = PER_NONE;
        }
        if (k->flags != 0) {
            at = &k->next;
            continue;
        }
        const u32 next = k->next;
        row_free(&s->w, TB_KNOWN, k->h.id);
        *at = next;
    }
    mark_dirty(s, e);
}

static const class_level *level_in(const ent *e, def_id cls)
{
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == cls)
            return &e->cls[i];
    return nullptr;
}

const caster_spec *caster_spec_of(session *s, const ent *e, def_id cls)
{
    const class_level *k = level_in(e, cls);
    if (k == nullptr)
        return nullptr;
    if (k->sub != 0 && DB_GET(s->db, subclass, k->sub)->caster.kind != CASTER_NONE)
        return &DB_GET(s->db, subclass, k->sub)->caster;
    const caster_spec *c = &DB_GET(s->db, class, cls)->caster;
    return c->kind != CASTER_NONE ? c : nullptr;
}

i32 class_bonus(session *s, ent *e, stat_id st, def_id cls)
{
    i32 n = 0;
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;) {
        const defn *o = db_def(s->db, f->origin);
        const def_id from = o->kind == K_SUBCLASS ? ((const subclass_def *)o->data)->cls : f->origin;
        for (u32 i = 0; i < d->mods.n; i++)
            if (d->mods.p[i].stat == st && (from == cls || o->kind != K_CLASS))
                n += num_now(s, e->h.id, f->h.id, (num){.k = d->mods.p[i].a, .code = d->mods.p[i].value});
    }
    return n;
}

i32 prepared_limit(session *s, ent *e, def_id cls)
{
    const caster_spec *c = caster_spec_of(s, e, cls);
    const class_level *k = level_in(e, cls);
    if (c == nullptr)
        return 0;
    const i32 base = db_column(s->db, k->sub != 0 ? k->sub : cls, c->prepared, k->level);
    return base + class_bonus(s, e, ST_PREPARED, cls);
}

status prepare_spells(session *s, const dnd_command *c)
{
    ent *e = E(s, c->actor);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, c->actor, 0);
    const caster_spec *k = caster_spec_of(s, e, c->def);
    if (k == nullptr)
        return refuse(s, DND_E_REQUIREMENT, "class_prepares_no_spells", c->def, c->actor, 0);
    if (s->w.hdr->combat.active && e->in_combat)
        return refuse(s, DND_E_STATE, "not_during_combat", c->def, c->actor, 0);
    // "Whenever you finish a Short Rest, you can study your spellbook and replace one of the spells you have prepared."
    const bool strict = option(s, "strict_preparation") != 0;
    const bool rested = k->prepare_when == RENEW_LONG_REST && s->w.hdr->time - e->last_long_rest <= 3'600;
    const bool memorizes = !rested && e->last_short_rest > 0 && s->w.hdr->time - e->last_short_rest <= 3'600 &&
                           has_tagged_effect(s, e, "memorize_spell");
    if (strict && !rested && !memorizes)
        return refuse(s, DND_E_STATE, "only_after_a_long_rest", c->def, c->actor, 0);
    const i32 limit = prepared_limit(s, e, c->def), top = max_spell_level(s, e, c->def);
    i32 changed = 0, cantrips = 0, new_cantrips = 0, had = 0;
    for (u32 row = e->spell_first; row != 0;) {
        const known_spell *q = row_at(&s->w, TB_KNOWN, row);
        had += q->cls == c->def && (q->flags & KN_CANTRIP);
        row = q->next;
    }
    for (u32 i = 0; i < c->target_count; i++) {
        const def_id sp = c->targets[i];
        if (db_def(s->db, sp)->kind != K_SPELL)
            return refuse(s, DND_E_ARG, "not_a_spell", sp, c->actor, 0);
        const i32 lv = db_spell(s->db, sp)->level;
        bool in_book = false, already = false;
        for (u32 row = e->spell_first; row != 0;) {
            const known_spell *q = row_at(&s->w, TB_KNOWN, row);
            row = q->next;
            if (q->spell == sp && q->cls == c->def) {
                in_book |= (q->flags & KN_BOOK) != 0;
                already |= (q->flags & (KN_PREPARED | KN_CANTRIP)) != 0;
            }
        }
        if (lv == 0) { // some classes may exchange a cantrip at the same time
            if (k->cantrip_when != RENEW_LONG_REST || !on_class_list(s, sp, k->list))
                return refuse(s, DND_E_REQUIREMENT, "cannot_prepare_spell", sp, c->actor, lv);
            cantrips++;
            new_cantrips += !already;
            continue;
        }
        if (lv > top || !class_offers(s, e, sp, k->list, c->def) || (k->spellbook && !in_book))
            return refuse(s, DND_E_REQUIREMENT, "cannot_prepare_spell", sp, c->actor, lv);
        changed += !already;
    }
    if ((i32)c->target_count - cantrips > limit)
        return refuse(s, DND_E_LIMIT, "too_many_spells", c->def, c->actor, limit);
    if (cantrips > 0 && cantrips != had)
        return refuse(s, DND_E_LIMIT, "wrong_number_of_cantrips", c->def, c->actor, had);
    class_level *cl = nullptr;
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == c->def)
            cl = &e->cls[i];
    const bool once = (k->prepare_one || memorizes) && (changed > 1 || (changed > 0 && cl != nullptr && cl->exchanged));
    if (strict && (once || new_cantrips > 1))
        return refuse(s, DND_E_LIMIT, "only_one_spell_may_change", c->def, c->actor, changed);
    if (cl != nullptr)
        cl->exchanged |= changed > 0 && (k->prepare_one || memorizes);
    forget_spells(s, e, c->def, 0, (u8)(KN_PREPARED | (cantrips > 0 ? KN_CANTRIP : 0)));
    for (u32 i = 0; i < c->target_count; i++)
        TRY(learn_spell(s, c->actor, c->targets[i], c->def,
                        db_spell(s->db, c->targets[i])->level == 0 ? KN_CANTRIP : KN_PREPARED, k->ability,
                        PER_NONE));
    mark_dirty(s, E(s, c->actor));
    note(s, c->actor, "spells_prepared", c->def, (i32)c->target_count);
    return DND_OK;
}
