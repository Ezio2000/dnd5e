// Bytecode interpreter and the bridge from script names to live game state.
#include "engine/session.h"
#include "lang/arith.h"
#include "lang/compile.h"

// --- scratch lists ---------------------------------------------------------------------------------------------------
status list_new(session *s, const i64 *items, u32 n, i64 *handle)
{
    if (s->scratch_top + n + 1 > SCRATCH_SIZE)
        return DND_E_LIMIT;
    if (s->scratch_top == 0)
        s->scratch_top = 1; // handle 0 is the empty list
    const u32 at = s->scratch_top;
    s->scratch[at] = n;
    if (n > 0)
        memcpy(&s->scratch[at + 1], items, n * sizeof(i64));
    s->scratch_top += n + 1;
    *handle = at;
    return DND_OK;
}

u32 list_get(const session *s, i64 handle, const i64 **items)
{
    if (handle <= 0 || handle >= (i64)s->scratch_top) {
        *items = s->scratch;
        return 0;
    }
    *items = &s->scratch[handle + 1];
    return (u32)s->scratch[handle];
}

// --- packed points ---------------------------------------------------------------------------------------------------
i64 point_pack(point p)
{
    return (i64)((u64)(u16)p.x | (u64)(u16)p.y << 16 | (u64)(u16)p.z << 32 |
                 (u64)p.map << 48 | (u64)(p.corner & 3) << 56);
}

point point_unpack(i64 v)
{
    const u64 u = (u64)v;
    return (point){.x = (i16)(u16)u, .y = (i16)(u16)(u >> 16), .z = (i16)(u16)(u >> 32),
                   .map = (u8)(u >> 48), .corner = (u8)(u >> 56 & 3)};
}

// --- contexts --------------------------------------------------------------------------------------------------------
rctx ctx_for_entity(session *s, ent_id self) { return (rctx){.s = s, .self = self, .source = self}; }

rctx ctx_for_effect(session *s, const effect *f)
{
    return (rctx){.s = s, .self = f->owner, .source = f->source != 0 ? f->source : f->owner,
                  .eff = f->h.id, .item = f->item, .zone = f->zone};
}

rctx ctx_for_zone(session *s, const zone *z)
{
    return (rctx){.s = s, .self = z->source, .source = z->source, .zone = z->h.id};
}

static i64 *vars_of(rctx *c)
{
    effect *f = eff_get(&c->s->w, c->eff);
    if (f != nullptr)
        return f->vars;
    zone *z = zone_get(&c->s->w, c->zone);
    return z != nullptr ? z->vars : nullptr;
}

static bool own_use(const rctx *c) { return c->use != nullptr && !c->hook; }

static def_id spell_in(rctx *c)
{
    if (own_use(c) && c->use->spell != 0)
        return c->use->spell;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    const cast_rec *k = cast_get(&c->s->w, f != nullptr ? f->cast : z != nullptr ? z->cast : 0);
    if (k != nullptr)
        return k->spell;
    // Effects that outlive their cast record still know which spell defined them.
    const dnd_content *db = c->s->db;
    for (def_id d = f != nullptr ? f->def : z != nullptr ? z->def : 0; d != 0; d = db_def(db, d)->parent)
        if (db_def(db, d)->kind == K_SPELL)
            return d;
    return 0;
}

// Outside an action the numbers come from the effect or zone at work; traits of summoned creatures
// use those of the spell that brought them.
static i32 slot_in(rctx *c)
{
    if (own_use(c))
        return c->use->slot;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    if (f != nullptr && !(f->state & EFS_PERMANENT))
        return f->level;
    if (f == nullptr && z != nullptr)
        return z->level;
    const ent *e = E(c->s, c->self);
    return e != nullptr ? e->summon_level : 0;
}

i32 dc_in(rctx *c)
{
    if (own_use(c))
        return c->use->dc;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    if (f != nullptr && f->dc != 0)
        return f->dc;
    if (f == nullptr && z != nullptr)
        return z->dc;
    const ent *e = E(c->s, c->self);
    return e != nullptr ? e->dc_fixed : 0;
}

static u32 spell_ability_in(rctx *c)
{
    session *s = c->s;
    if (own_use(c) && c->use->ability != NO_INDEX)
        return c->use->ability;
    const effect *f = eff_get(&s->w, c->eff);
    const zone *z = zone_get(&s->w, c->zone);
    const cast_rec *k = cast_get(&s->w, f != nullptr ? f->cast : z != nullptr ? z->cast : 0);
    if (k != nullptr)
        return k->ability;
    ent *e = E(s, c->self);
    return e != nullptr ? spell_ability_of(s, e, f != nullptr ? f->origin : 0) : NO_INDEX;
}

static i32 caster_level(session *s, ent_id id)
{
    ent *e = E(s, id);
    if (e == nullptr)
        return 1;
    if (e->monster == 0)
        return e->level;
    return imax(db_monster(s->db, e->monster)->cr8 / 8, 1);
}

static i32 spell_mod_in(rctx *c)
{
    session *s = c->s;
    if (own_use(c))
        return c->use->mod;
    const effect *f = eff_get(&s->w, c->eff);
    const zone *z = zone_get(&s->w, c->zone);
    const cast_rec *k = cast_get(&s->w, f != nullptr ? f->cast : z != nullptr ? z->cast : 0);
    if (k != nullptr)
        return k->mod;
    ent *e = E(s, c->self);
    if (e == nullptr || e->mod_fixed != 0)
        return e != nullptr ? e->mod_fixed : 0;
    const u32 a = spell_ability_of(s, e, f != nullptr ? f->origin : 0);
    return a == NO_INDEX ? 0 : ability_mod(s, e, a);
}

static ent_id target_in(const rctx *c)
{
    if (c->atk != nullptr)
        return c->atk->target;
    if (c->dmg != nullptr)
        return c->dmg->target;
    if (c->heal != nullptr)
        return c->heal->target;
    if (c->use != nullptr && c->use->n > 0)
        return c->use->targets[0];
    const effect *f = eff_get(&c->s->w, c->eff);
    return f != nullptr ? f->owner : 0;
}

static i64 dmg_amount(const dmg_ctx *d)
{
    if (d->amount != 0 || !d->rolled)
        return d->amount;
    i64 sum = 0;
    for (u32 i = 0; i < d->n; i++)
        sum += d->t[i].value;
    return sum;
}

static status field_get(rctx *c, enum field_id f, i64 *out)
{
    session *s = c->s;
    static const atk_ctx no_attack = {.weapon = false, .dmg_type = 0};
    static const test_ctx no_test = {.ability = NO_INDEX, .skill = NO_INDEX};
    const atk_ctx *a = c->atk != nullptr ? c->atk : &no_attack;
    const test_ctx *t = c->test != nullptr ? c->test : &no_test;
    ent *self = E(s, c->self);
    i64 v = 0;
    switch (f) {
    case F_SELF: v = c->self; break;
    case F_SOURCE: v = c->source != 0 ? c->source : c->self; break;
    case F_IT: v = c->it; break;
    case F_EFFECT: v = c->eff; break;
    case F_ZONE_SELF: v = c->zone; break;
    case F_ITEM: v = c->item; break;
    case F_THING: v = c->object; break;
    case F_SLOT: v = slot_in(c); break;
    case F_UP: {
        const def_id sp = spell_in(c);
        v = sp != 0 ? imax(slot_in(c) - db_spell(s->db, sp)->level, 0) : 0;
        break;
    }
    case F_TIER: {
        const i32 lv = caster_level(s, own_use(c)        ? c->use->actor
                                       : c->source != 0  ? c->source
                                                         : c->self);
        v = 1 + (lv >= 5) + (lv >= 11) + (lv >= 17);
        break;
    }
    case F_DC: v = dc_in(c); break;
    case F_SPELL_MOD: v = spell_mod_in(c); break;
    case F_PB: v = self != nullptr ? prof_bonus(s, self) : 0; break;
    case F_LEVEL: v = self != nullptr ? self->level : 0; break;
    case F_CLASS_LEVEL: {
        const effect *e = eff_get(&s->w, c->eff);
        v = self == nullptr ? 0
            : e != nullptr && e->origin != 0 ? class_level_of(s, self, e->origin)
                                             : self->level;
        break;
    }
    case F_ROUND: v = s->w.hdr->combat.round; break;
    case F_NOW: v = s->w.hdr->time; break;
    case F_IN_COMBAT: v = self != nullptr ? self->in_combat : s->w.hdr->combat.active; break;
    case F_MY_TURN: { // where nobody takes turns, everybody acts on their own
        const ent *me = E(s, c->self);
        v = is_turn_of(s, c->self) || !s->w.hdr->combat.active || (me != nullptr && !me->in_combat);
        break;
    }
    case F_IN_LAIR:
        v = self != nullptr && map_info(&s->w, self->pos.map)->lair;
        break;
    case F_FORCED: v = s->shoving > 0; break;
    case F_ACTOR: v = c->use != nullptr ? c->use->actor : 0; break;
    case F_TARGETS: {
        i64 ids[MAX_TARGETS];
        const u32 n = c->use != nullptr ? c->use->n : 0;
        for (u32 i = 0; i < n; i++)
            ids[i] = c->use->targets[i];
        return list_new(s, ids, n, out);
    }
    case F_TARGET: v = target_in(c); break;
    case F_POINT: {
        const zone *z = zone_get(&s->w, c->zone);
        point p = {};
        if (c->use != nullptr && c->use->has_point)
            p = c->use->point;
        else if (z != nullptr)
            p = z->pos;
        else if (self != nullptr)
            p = self->pos;
        v = point_pack(p);
        break;
    }
    case F_SPELL: v = spell_in(c); break;
    case F_ACTION: v = c->use != nullptr ? c->use->action : 0; break;
    case F_SPELL_ABILITY: v = spell_ability_in(c); break;
    case F_AS_CLASS: {
        const use_ctx *u = c->use != nullptr ? c->use : c->atk != nullptr ? c->atk->use : nullptr;
        const effect *from = u != nullptr ? eff_get(&s->w, u->via) : nullptr; // later uses of a spell cast before
        const def_id of = u == nullptr ? 0 : u->cls != 0 ? u->cls : from != nullptr ? from->origin : 0;
        const def_kind kind = db_def(s->db, of)->kind;
        v = kind == K_CLASS ? of : kind == K_SUBCLASS ? DB_GET(s->db, subclass, of)->cls : 0;
        break;
    }
    case F_SLOT_EXPENDED: v = c->use != nullptr ? c->use->slot_spent : 0; break;
    case F_WITH_ACTION: v = c->use != nullptr && c->use->cost == COST_ACTION; break;
    case F_WITH_MAGIC:
        v = c->use != nullptr && c->use->cost == COST_ACTION &&
        (c->use->spell != 0 || (c->use->act->flags & AF_MAGIC) != 0);
        break;
    case F_WITH_BONUS: v = c->use != nullptr && c->use->cost == COST_BONUS; break;
    case F_USE_RANGE: v = c->use != nullptr ? c->use->range : 0; break;
    case F_SPELL_SECONDS: v = c->use != nullptr ? c->use->seconds : 0; break;
    case F_CAST_BY:
    case F_CAST_SPELL:
    case F_CAST_SLOT:
    case F_ALONE_TARGETED:
    case F_BY_AREA:
    case F_WITH_COMPONENTS:
    case F_WITH_GESTURES:
    case F_DEALS_DAMAGE: {
        // For a response such as Counterspell this is the spell it responds to.
        const use_ctx *u = !c->hook && c->use != nullptr && c->use->trigger != nullptr &&
                                   c->use->trigger->use != nullptr
                               ? c->use->trigger->use
                               : c->use;
        if (u == nullptr)
            break;
        bool alone = u->n > 0 && u->act != nullptr && (u->act->tgt.kind == TGT_CREATURE || u->act->tgt.kind == TGT_ANY);
        for (u32 i = 0; i < u->n; i++) // however many darts there are
            alone &= u->targets[i] == c->self;
        const u8 parts = u->sp != nullptr && !u->subtle && !u->no_components ? u->sp->components : 0;
        v = f == F_CAST_BY           ? u->actor
            : f == F_CAST_SPELL      ? u->spell
            : f == F_CAST_SLOT       ? u->slot
            : f == F_ALONE_TARGETED  ? alone
            : f == F_BY_AREA         ? u->act != nullptr && u->act->tgt.kind == TGT_AREA
            : f == F_WITH_COMPONENTS ? parts != 0
            : f == F_WITH_GESTURES   ? (parts & COMP_S) != 0
                                     : (u->act->flags & (AF_DAMAGES | AF_STRIKES)) != 0;
        break;
    }
    case F_CHARGES_SPENT: v = c->use != nullptr ? c->use->charges : 0; break;
    case F_IS_RITUAL: v = c->use != nullptr && c->use->ritual; break;
    case F_ROLLER: v = t->roller; break;
    case F_OPPONENT: v = t->opponent; break;
    case F_ABILITY: v = t->ability; break;
    case F_SKILL: v = t->skill; break;
    case F_D20: v = t->d20; break;
    case F_TOTAL: v = t->total; break;
    case F_TARGET_NUMBER: v = t->dc; break;
    case F_SUCCESS: v = t->success; break;
    case F_HAS_ADV: v = test_edge(t) > 0; break;
    case F_HAS_DIS: v = test_edge(t) < 0; break;
    case F_VS_MAGIC: v = t->magic || t->spell; break;
    case F_VS_SPELL: v = t->spell; break;
    case F_VS_CONCENTRATION: v = t->concentration; break;
    case F_RELIES_ON_SIGHT: v = t->sight; break;
    case F_RELIES_ON_HEARING: v = t->hearing; break;
    case F_SOCIAL: v = t->social; break;
    case F_TASK: v = t->task; break;
    case F_PROFICIENT: v = t->proficient; break;
    case F_ATTACKER: v = a->attacker; break;
    case F_WEAPON: v = a->weapon ? a->item : 0; break;
    case F_AMMO: v = a->ammo; break;
    case F_IS_ATTACK: v = c->atk != nullptr; break;
    case F_MELEE: v = c->atk != nullptr && a->melee; break;
    case F_RANGED: v = c->atk != nullptr && !a->melee; break;
    case F_WITH_WEAPON: v = a->weapon; break;
    case F_WITH_SPELL: v = a->spell; break;
    case F_UNARMED: v = a->unarmed; break;
    case F_FINESSE: v = (a->wprops & WP_FINESSE) != 0; break;
    case F_HEAVY: v = (a->wprops & WP_HEAVY) != 0; break;
    case F_LIGHT: v = (a->wprops & WP_LIGHT) != 0; break;
    case F_TWO_HANDS: v = a->two_hands; break;
    case F_ONE_HAND: v = a->weapon && !a->two_hands; break;
    case F_THROWN: v = a->thrown; break;
    case F_OPPORTUNITY: v = a->opportunity; break;
    case F_BY_ATTACK_ACTION: v = a->by_action; break;
    case F_EXTRA_LIGHT: v = a->extra_light; break;
    case F_CRIT: v = a->crit || (c->dmg != nullptr && c->dmg->crit); break;
    case F_HIT: v = a->hit; break;
    case F_WEAPON_TYPE: v = a->dmg_type; break;
    case F_ATTACK_ABILITY: v = a->ability; break;
    case F_ATTACK_DIE: v = c->atk != nullptr ? c->atk->test.d20 : 0; break;
    case F_ATTACK_NO: {
        const ent *who = E(s, a->attacker);
        v = who != nullptr ? who->turn.attacks_made : 0;
        break;
    }
    case F_DEALER: v = c->dmg != nullptr ? c->dmg->dealer : 0; break;
    case F_AMOUNT:
        v = c->dmg != nullptr ? dmg_amount(c->dmg) : c->heal != nullptr ? c->heal->amount : 0;
        break;
    case F_FROM_SPELL: v = c->dmg != nullptr && c->dmg->spell; break;
    case F_FROM_MAGIC: v = c->dmg != nullptr && (c->dmg->magic || c->dmg->spell); break;
    case F_BY_SPELL: { // the spell behind this damage, attack or healing
        const def_id cause = c->dmg != nullptr    ? c->dmg->cause
                             : c->heal != nullptr ? c->heal->cause
                             : c->atk != nullptr  ? c->atk->test.cause
                                                  : 0;
        v = db_def(s->db, cause)->kind == K_SPELL ? cause : 0;
        break;
    }
    case F_FORCES_SAVE: v = c->use != nullptr && (c->use->act->flags & AF_SAVES) != 0; break;
    case F_ADDS_TARGETS: v = c->use != nullptr && c->use->act->tgt.count.code.at != 0; break;
    case F_FALLING: v = c->dmg != nullptr && c->dmg->falling; break;
    case F_OVERKILL: v = c->dmg != nullptr ? c->dmg->overkill : 0; break;
    case F_HEALER: v = c->heal != nullptr ? c->heal->healer : 0; break;
    case F_HEALING_SLOT: v = c->heal != nullptr ? c->heal->slot : 0; break;
    case F_FORM: v = c->form; break;
    case F_WHO: v = c->who; break;
    case F_THAT: v = c->that; break;
    case F_MOVER: v = c->mover; break;
    case F_DISTANCE_FALLEN: v = c->fallen; break;
    case F_DISTANCE_MOVED: v = c->walked; break;
    case F_COUNT: unreachable();
    }
    *out = v;
    return DND_OK;
}

static i64 ent_prop(session *s, enum prop_id p, ent *e)
{
    const monster_def *m = stat_block(s, e);
    switch (p) {
    case P_E_HP: return e->hp;
    case P_E_MAX_HP: return max_hp(s, e);
    case P_E_TEMP_HP: return e->temp_hp;
    case P_E_AC: return armor_class(s, e, nullptr, nullptr);
    case P_E_LEVEL: return e->level;
    case P_E_CR: return e->monster != 0 ? db_monster(s->db, e->monster)->cr8 / 8 : e->level;
    case P_E_PB: return prof_bonus(s, e);
    case P_E_SPEED: return speed_of(s, e, MM_WALK);
    case P_E_SIZE: return size_of(s, e);
    case P_E_TYPE: return type_of(s, e);
    case P_E_STR: return ability_score(s, e, 0);
    case P_E_DEX: return ability_score(s, e, 1);
    case P_E_CON: return ability_score(s, e, 2);
    case P_E_INT: return ability_score(s, e, 3);
    case P_E_WIS: return ability_score(s, e, 4);
    case P_E_CHA: return ability_score(s, e, 5);
    case P_E_EXHAUSTION:
        derive(s, e);
        return e->d.exhaustion;
    case P_E_DEAD: return e->dead;
    case P_E_BLOODIED: return e->hp * 2 <= max_hp(s, e);
    case P_E_OBJECT: return e->kind == ENT_OBJECT;
    case P_E_PC: return e->pc;
    case P_E_POINT: return point_pack(e->pos);
    case P_E_CONCENTRATING: return e->concentration != 0;
    case P_E_CONCENTRATION: {
        const cast_rec *k = cast_get(&s->w, e->concentration);
        return k != nullptr ? k->spell : 0;
    }
    case P_E_INSPIRED: return e->inspired;
    case P_E_MOVED: return e->turn.moved;
    case P_E_HIT_DICE: {
        i32 n = e->level;
        for (u32 i = 0; i < e->n_cls; i++)
            n -= e->cls[i].hd_used;
        return e->monster != 0 ? dice_n(db_monster(s->db, e->monster)->hp) - e->monster_hd_used : n;
    }
    case P_E_SUMMONER: return e->summoner;
    case P_E_ARMOR: return armor_worn(s, e, false);
    case P_E_SHIELD: return armor_worn(s, e, true) != ARMOR_NONE;
    case P_E_FLYING: return e->flying;
    case P_E_IN_WATER: return in_water(s, e);
    case P_E_UNDERWATER: return is_underwater(s, e);
    case P_E_SPELL_MOD: {
        const u32 a = spell_ability_of(s, e, 0);
        return a == NO_INDEX ? 0 : ability_mod(s, e, a);
    }
    case P_E_SPELL_DC: {
        const u32 a = spell_ability_of(s, e, 0);
        return a == NO_INDEX ? 8 + prof_bonus(s, e) : spell_dc_of(s, e, a);
    }
    case P_E_SPELL_ATTACK: {
        const u32 a = spell_ability_of(s, e, 0);
        return a == NO_INDEX ? prof_bonus(s, e) : spell_attack_of(s, e, a);
    }
    case P_E_IN_COMBAT: return e->in_combat;
    case P_E_CR8: return e->monster != 0 ? db_monster(s->db, e->monster)->cr8 : e->level * 8;
    case P_E_LOAD: return carried_weight(s, e) / 100; // pounds
    case P_E_STAT_BLOCK: return e->monster;
    case P_E_MOUNT: return e->mount;
    case P_E_WEIGHT: return carried_weight(s, e) / 100;
    default: (void)m; return 0;
    }
}

static const u16 RECEIVER[P_COUNT] = { // type of what a property belongs to
#define X(n, s, r, t) [P_##n] = r,
    PROP_LIST(X)
#undef X
};

static i64 prop_get(session *s, enum prop_id p, i64 ref)
{
    const world *w = &s->w;
    const dnd_content *db = s->db;
    if (RECEIVER[p] == VT_ENT) {
        ent *e = E(s, (ent_id)ref);
        return e != nullptr ? ent_prop(s, p, e) : 0;
    }
    const item *i = RECEIVER[p] == VT_ITEM ? item_get(w, (item_id)ref) : nullptr;
    const effect *f = RECEIVER[p] == VT_EFF ? eff_get(w, (eff_id)ref) : nullptr;
    const zone *z = RECEIVER[p] == VT_ZONEI ? zone_get(w, (zone_id)ref) : nullptr;
    switch (p) {
    case P_I_BONUS: return i != nullptr ? item_bonus(s, i) : 0;
    case P_I_DAMAGE_TYPE: {
        def_id base = 0;
        return i != nullptr ? (i64)dice_type(weapon_of(s, i, &base)->damage) : -1;
    }
    case P_I_CHARGES: return i != nullptr ? i->charges : 0;
    case P_I_DEF: return i != nullptr ? i->def : 0;
    case P_I_MAGIC:
        return i != nullptr && (db_item(db, i->def)->rarity != RARITY_NONE || i->bonus > 0);
    case P_I_HOLDER: return i != nullptr ? i->owner : 0;
    case P_I_EQUIPPED: return i != nullptr && i->slot != SLOT_NONE;
    case P_I_HOODED: return i != nullptr && i->hooded;
    case P_F_SOURCE: return f != nullptr ? f->source : 0;
    case P_F_TARGET: return f != nullptr ? f->owner : 0;
    case P_F_DEF: return f != nullptr ? f->def : 0;
    case P_F_LEVEL: return f != nullptr ? f->level : 0;
    case P_F_MAGICAL: return f != nullptr && (f->state & EFS_MAGICAL) != 0;
    case P_F_SPELL: {
        const cast_rec *k = f != nullptr ? cast_get(w, f->cast) : nullptr;
        return k != nullptr ? k->spell : 0;
    }
    case P_F_DC: return f != nullptr ? f->dc : 0;
    case P_F_STACKS: return f != nullptr ? f->stacks : 0;
    case P_Z_SOURCE: return z != nullptr ? z->source : 0;
    case P_Z_POINT: return z != nullptr ? point_pack(z->pos) : 0;
    case P_Z_HOST: return z != nullptr ? z->host : 0;
    case P_Z_SECRET: return z != nullptr && z->secret;
    case P_Z_SIZE: return z != nullptr ? z->size : 0;
    case P_Z_LEVEL: return z != nullptr ? z->level : 0;
    case P_S_LEVEL: return ref != 0 ? db_spell(db, (def_id)ref)->level : 0;
    case P_S_SCHOOL: return ref != 0 ? db_spell(db, (def_id)ref)->school : NO_INDEX;
    case P_S_CONCENTRATION: return ref != 0 && db_spell(db, (def_id)ref)->dur.concentration;
    case P_S_RITUAL: return ref != 0 && db_spell(db, (def_id)ref)->ritual;
    case P_S_COST: return ref != 0 ? db_spell(db, (def_id)ref)->material_cp : 0;
    case P_M_CR: return ref != 0 ? db_monster(db, (def_id)ref)->cr8 / 8 : 0;
    case P_M_CR8: return ref != 0 ? db_monster(db, (def_id)ref)->cr8 : 0;
    case P_M_SIZE: return ref != 0 ? db_monster(db, (def_id)ref)->size : 0;
    case P_M_TYPE: return ref != 0 ? db_monster(db, (def_id)ref)->ctype : NO_INDEX;
    case P_M_HP: return ref != 0 ? db_monster(db, (def_id)ref)->hp_avg : 0;
    case P_M_FLY: return ref != 0 ? db_monster(db, (def_id)ref)->speed[MM_FLY] : 0;
    case P_M_SWIM: return ref != 0 ? db_monster(db, (def_id)ref)->speed[MM_SWIM] : 0;
    default: return 0;
    }
}

// --- interpreter -----------------------------------------------------------------------------------------------------
static status script_error(session *s, u32 ip, const char *key)
{
    if (s->broken)
        return DND_E_SCRIPT; // the first mistake is the one worth reporting
    s->broken = true;
    const u32 where = ip < s->db->code_line.len ? s->db->code_line.data[ip] : 0;
    s->err_file = where >> 20;
    s->err_line = where & 0xF'FFFF;
    s->err_key = key;
    return DND_E_SCRIPT;
}

// Functions called from several events may ask for things the current one doesn't have.
static bool has_context(const rctx *c, u32 cx)
{
    return !((cx & CX_USE) && c->use == nullptr) && !((cx & CX_TEST) && c->test == nullptr) &&
           !((cx & CX_ATK) && c->atk == nullptr && c->dmg == nullptr) && !((cx & CX_DMG) && c->dmg == nullptr) &&
           !((cx & CX_HEAL) && c->heal == nullptr);
}

static status run_code(rctx *c, code_ref code, const i64 *args, u32 n_args, i64 *result)
{
    session *s = c->s;
    const u32 *const text = s->db->code.data;
    i64 st[VM_STACK];
    i64 loc[VM_LOCALS] = {};
    if (n_args > 0)
        memcpy(loc, args, n_args * sizeof(i64));
    u32 sp = 0;
    u32 ip = code.at;
    for (;;) {
        if (s->fuel == 0)
            return script_error(s, ip, "script_ran_too_long");
        s->fuel--;
        const u32 at = ip;
        const u32 ins = text[ip++];
        const enum opcode op = ins_op(ins);
        const i32 arg = ins_arg(ins);
        switch (op) {
        case OP_RET:
            *result = sp > 0 ? st[sp - 1] : 0;
            return DND_OK;
        case OP_PUSH: st[sp++] = arg; break;
        case OP_PUSH32: st[sp++] = (i32)text[ip++]; break;
        case OP_PUSH64:
            st[sp++] = (i64)((u64)text[ip] | (u64)text[ip + 1] << 32);
            ip += 2;
            break;
        case OP_POP: sp--; break;
        case OP_DUP:
            st[sp] = st[sp - 1];
            sp++;
            break;
        case OP_LDL: st[sp++] = loc[arg]; break;
        case OP_STL: loc[arg] = st[--sp]; break;
        case OP_LDV: {
            const i64 *v = vars_of(c);
            st[sp++] = v != nullptr ? v[arg] : 0;
            break;
        }
        case OP_STV: {
            i64 *v = vars_of(c);
            sp--;
            if (v != nullptr)
                v[arg] = st[sp];
            break;
        }
        case OP_FIELD: TRY(field_get(c, (enum field_id)arg, &st[sp++])); break;
        case OP_PROP: st[sp - 1] = prop_get(s, (enum prop_id)arg, st[sp - 1]); break;
        case OP_NEG:
        case OP_NOT:
        case OP_BOOL:
        case OP_DICE:
        case OP_DNEG: st[sp - 1] = arith_unary(op, st[sp - 1], arg); break;
        case OP_ADD:
        case OP_SUB:
        case OP_MUL:
        case OP_DIV:
        case OP_MOD:
        case OP_EQ:
        case OP_NE:
        case OP_LT:
        case OP_LE:
        case OP_GT:
        case OP_GE:
        case OP_TYPE:
            sp--;
            st[sp - 1] = arith_binary(op, st[sp - 1], st[sp]);
            break;
        case OP_DADD:
            sp--;
            if (!arith_dice_add(st[sp - 1], st[sp], arg, &st[sp - 1]))
                return script_error(s, at, "dice_of_different_sizes");
            break;
        case OP_JMP: ip = (u32)((i32)ip + arg); break;
        case OP_JZ:
            if (st[--sp] == 0)
                ip = (u32)((i32)ip + arg);
            break;
        case OP_JNZ:
            if (st[--sp] != 0)
                ip = (u32)((i32)ip + arg);
            break;
        case OP_AND:
            if (st[sp - 1] == 0)
                ip = (u32)((i32)ip + arg);
            else
                sp--;
            break;
        case OP_OR:
            if (st[sp - 1] != 0)
                ip = (u32)((i32)ip + arg);
            else
                sp--;
            break;
        case OP_LIST:
            sp -= (u32)arg;
            TRY(list_new(s, &st[sp], (u32)arg, &st[sp]));
            sp++;
            break;
        case OP_LEN: {
            const i64 *items;
            st[sp - 1] = list_get(s, st[sp - 1], &items);
            break;
        }
        case OP_AT: {
            const i64 *items;
            const u32 n = list_get(s, st[sp - 2], &items);
            const i64 i = st[sp - 1];
            sp--;
            st[sp - 1] = i >= 0 && i < n ? items[i] : 0;
            break;
        }
        case OP_HAS: {
            const i64 *items;
            const u32 n = list_get(s, st[sp - 1], &items);
            sp--;
            bool found = false;
            for (u32 i = 0; i < n; i++)
                found |= items[i] == st[sp - 1];
            st[sp - 1] = found;
            break;
        }
        case OP_CALL: {
            const builtin *b = builtin_get((u32)arg >> 8);
            sp -= (u32)arg & 0xFF;
            i64 ret = 0;
            const status r = has_context(c, b->cx) ? b->fn(c, &st[sp], &ret) : DND_OK;
            if (r != DND_OK) {
                if (r == DND_E_SCRIPT && s->err_line == 0)
                    return script_error(s, at, s->err_key != nullptr ? s->err_key : b->name);
                return r;
            }
            st[sp++] = ret;
            break;
        }
        case OP_HOST: {
            const host_fn *h = &s->db->host_fns.data[(u32)arg >> 8];
            const u32 n = (u32)arg & 0xFF;
            sp -= n;
            i64 ret = 0;
            TRY(h->fn(h->user, &st[sp], n, &ret));
            st[sp++] = ret;
            break;
        }
        case OP_FN: {
            const fn_def *f = db_def(s->db, (def_id)arg)->data;
            sp -= f->n_params;
            if (++s->depth > MAX_DEPTH)
                return script_error(s, at, "scripts_nested_too_deeply");
            const status r = run_code(c, f->code, &st[sp], f->n_params, &st[sp]);
            s->depth--;
            if (r != DND_OK)
                return r;
            sp++;
            break;
        }
        case OP_LNEW: { // room for every element, filled by OP_LADD
            const i64 *items;
            const u32 n = list_get(s, st[sp - 1], &items);
            TRY(list_new(s, items, n, &st[sp - 1]));
            s->scratch[st[sp - 1]] = 0;
            break;
        }
        case OP_LADD:
            sp--;
            s->scratch[st[sp - 1] + ++s->scratch[st[sp - 1]]] = st[sp];
            break;
        case OP_VS: {
            const u32 n = text[code.at - 1]; // header: effect ids, then their number
            c->against = 0;
            for (u32 i = (u32)arg >> 12; i < ((u32)arg & 0xFFF) && i < n; i++)
                c->against |= conditions_of(s->db, text[code.at - 1 - n + i]);
            break;
        }
        case OP_COUNT_: unreachable();
        }
    }
}

status vm_run(rctx *c, code_ref code, i64 *result)
{
    session *s = c->s;
    i64 ignored = 0;
    if (result == nullptr)
        result = &ignored;
    *result = 0;
    if (code.at == 0)
        return DND_OK;
    if (++s->depth > MAX_DEPTH) {
        s->depth--;
        return script_error(s, code.at, "rules_nested_too_deeply");
    }
    const u32 mark = s->scratch_top;
    const status r = run_code(c, code, nullptr, 0, result);
    s->depth--;
    s->scratch_top = mark;
    return r;
}

status num_eval(rctx *c, num n, i32 *out)
{
    if (n.code.at == 0) {
        *out = n.k;
        return DND_OK;
    }
    i64 v = 0;
    TRY(vm_run(c, n.code, &v));
    *out = sat_i32(v);
    return DND_OK;
}

i32 num_now(session *s, ent_id self, eff_id eff, num n)
{
    if (n.code.at == 0)
        return n.k;
    const effect *f = eff_get(&s->w, eff);
    rctx c = f != nullptr ? ctx_for_effect(s, f) : ctx_for_entity(s, self);
    i32 v = 0;
    return num_eval(&c, n, &v) == DND_OK ? v : 0;
}

bool vm_test(rctx *c, code_ref code)
{
    if (code.at == 0)
        return true;
    i64 v = 0;
    return vm_run(c, code, &v) == DND_OK && v != 0;
}
