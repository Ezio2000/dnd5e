// Shared by the files that implement functions for content scripts.
//
// Each file ends with a table; together they are the single source of truth: the compiler
// type-checks calls against them and tools/grimdoc prints them as the language reference.
#pragma once

#include "engine/session.h"
#include "lang/compile.h"

// Potions mixed with others may work half, twice as well, or for good.
[[nodiscard]] static inline i64 potent(const use_ctx *u, i64 v)
{
    return u == nullptr || u->potency == 0 || u->potency == POTENCY_LASTING ? v : v * u->potency / 2;
}

#define FN(name) static status name([[maybe_unused]] rctx *c, [[maybe_unused]] const i64 *a, \
                                    [[maybe_unused]] i64 *ret)

static inline ent *who(rctx *c, i64 id) { return E(c->s, (ent_id)id); }
static inline ent_id actor_of(const rctx *c) { return c->use != nullptr && !c->hook ? c->use->actor : c->self; }
static inline use_ctx *own_use(const rctx *c) { return c->hook ? nullptr : c->use; }

static inline def_id cause_of(const rctx *c)
{
    const use_ctx *u = own_use(c);
    if (u != nullptr)
        return u->spell != 0 ? u->spell : u->action;
    const effect *f = eff_get(&c->s->w, c->eff);
    if (f != nullptr)
        return f->def;
    const zone *z = zone_get(&c->s->w, c->zone);
    return z != nullptr ? z->def : 0;
}

static inline bool magic_now(const rctx *c)
{
    const use_ctx *u = own_use(c);
    if (u != nullptr)
        return u->spell != 0 || (u->act != nullptr && (u->act->flags & AF_MAGIC)) || u->from_item;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    return (f != nullptr && (f->state & EFS_MAGICAL)) || (z != nullptr && z->cast != 0);
}

static inline bool spell_now(const rctx *c)
{
    const use_ctx *u = own_use(c);
    if (u != nullptr)
        return u->spell != 0;
    const effect *f = eff_get(&c->s->w, c->eff);
    const zone *z = zone_get(&c->s->w, c->zone);
    const cast_rec *k = cast_get(&c->s->w, f != nullptr ? f->cast : z != nullptr ? z->cast : 0);
    return k != nullptr && k->spell != 0;
}

static inline ent_id dealer_of(const rctx *c)
{
    const use_ctx *u = own_use(c);
    return u != nullptr ? u->actor : c->source != 0 ? c->source : c->self;
}

static inline u32 ids_of(rctx *c, i64 list, ent_id *out, u32 cap)
{
    const i64 *items;
    const u32 n = umin(list_get(c->s, list, &items), cap);
    for (u32 i = 0; i < n; i++)
        out[i] = (ent_id)items[i];
    return n;
}

static inline status give_ids(rctx *c, const ent_id *ids, u32 n, i64 *ret)
{
    i64 v[256];
    n = umin(n, countof(v));
    for (u32 i = 0; i < n; i++)
        v[i] = ids[i];
    return list_new(c->s, v, n, ret);
}

// Potent Cantrip: cantrips deal half damage, and nothing else, to creatures that avoid them.
static inline bool potent_cantrip(rctx *c)
{
    use_ctx *u = own_use(c);
    ent *e = u != nullptr ? E(c->s, u->actor) : nullptr;
    return e != nullptr && u->sp != nullptr && u->sp->level == 0 && !c->hook &&
           has_tagged_effect(c->s, e, "potent_cantrip");
}
static inline bool glances_off(rctx *c, i64 target)
{
    const use_ctx *u = own_use(c);
    return u != nullptr && u->glancing != 0 && u->glancing == (ent_id)target;
}

// An attack may have been turned against somebody else since it was aimed.
static inline ent_id aim(const rctx *c, i64 target)
{
    const use_ctx *u = own_use(c);
    return u != nullptr && u->diverted_to != 0 && u->diverted_from == (ent_id)target ? u->diverted_to
                                                                                     : (ent_id)target;
}

// Antimagic, wards and sealed spheres keep the action at work away from this creature.
static inline bool kept_out(rctx *c, i64 target)
{
    const use_ctx *u = own_use(c);
    ent *t = who(c, target);
    return u != nullptr && t != nullptr &&
           (shielded_from(c->s, u->actor, magic_now(c), u->sp != nullptr ? u->sp->level : -1, t) ||
            proof_against(c->s, t, u->spell));
}
