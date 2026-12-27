// Zones: persistent areas such as clouds, walls, auras, traps and light.
#include "engine/session.h"

area_inst zone_area(session *s, const zone *z)
{
    area_inst a = {.shape = z->shape, .origin = z->pos, .dir_x = z->dir_x, .dir_y = z->dir_y,
                   .size = z->size, .width = z->width, .thick = z->thick, .host = z->host};
    const ent *h = E(s, z->host);
    if (h != nullptr)
        a.origin = h->pos;
    return a;
}

bool zone_covers(session *s, const zone *z, ent *e)
{
    const area_inst a = zone_area(s, z);
    return area_has_entity(s, &a, e);
}

bool zone_affects(session *s, zone *z, ent *e)
{
    const zone_def *d = db_zone(s->db, z->def);
    const ent *src = E(s, z->source);
    for (u32 i = 0; i < z->exempt_n; i++)
        if (z->exempt[i] == e->h.id)
            return false;
    switch (d->rel) {
    case REL_ALLY:
        if (src != nullptr && !is_ally(s, src, e))
            return false;
        break;
    case REL_ENEMY:
    case REL_CHOSEN: // the creator designates who is spared: by default its own side
        if (src != nullptr && is_ally(s, src, e))
            return false;
        break;
    case REL_OTHER:
        if (e->h.id == z->source)
            return false;
        break;
    default: break;
    }
    if (d->filter.at == 0)
        return true;
    rctx c = ctx_for_zone(s, z);
    c.who = e->h.id;
    return vm_test(&c, d->filter);
}

// --- reactions of the zone to one creature ------------------------------------------------------------------
static status trigger(session *s, zone_id id, event_id ev, ent_id who)
{
    zone *z = zone_get(&s->w, id);
    ent *e = E(s, who);
    if (z == nullptr || e == nullptr || e->dead)
        return DND_OK;
    const zone_def *d = db_zone(s->db, z->def);
    const u32 hid = hook_id(ev, 0);
    if (!(d->hook_mask[hid / 64] & bit64(hid % 64)) || !zone_affects(s, z, e))
        return DND_OK;
    if (d->once_per_turn && ev != EV_LEAVE) {
        if (z->hit_turn != s->w.hdr->turn_no) {
            z->hit_turn = s->w.hdr->turn_no;
            z->n_hit = 0;
        }
        for (u32 i = 0; i < z->n_hit; i++)
            if (z->hit[i] == who)
                return DND_OK;
        if (z->n_hit < ZONE_HITS)
            z->hit[z->n_hit++] = who;
    }
    rctx c = {.s = s, .who = who};
    return run_zone_hooks(s, id, hid, &c);
}

static status sync_inside(session *s, zone_id id, ent_id who, bool inside)
{
    zone *z = zone_get(&s->w, id);
    ent *e = E(s, who);
    if (z == nullptr || e == nullptr)
        return DND_OK;
    const zone_def *d = db_zone(s->db, z->def);
    if (d->inside == 0)
        return DND_OK;
    eff_id have = 0;
    for (eff_id f = e->eff_first; f != 0 && have == 0;) {
        const effect *x = eff_get(&s->w, f);
        if (x->zone == id && x->def == d->inside)
            have = f;
        f = x->next;
    }
    const bool want = inside && zone_affects(s, z, e);
    if (want && have == 0) {
        const apply_args a = {.def = d->inside, .source = z->source, .by_zone = z, .state = EFS_ZONE,
                              .no_cast = true};
        return eff_apply(s, who, &a, nullptr);
    }
    return !want && have != 0 ? eff_remove(s, have) : DND_OK;
}

static status settle_pair(session *s, zone_id id, ent_id who, bool was, bool now, bool moved)
{
    if (was != now)
        TRY(sync_inside(s, id, who, now));
    if (!was && now)
        TRY(trigger(s, id, EV_ENTER, who));
    if (was && !now)
        TRY(trigger(s, id, EV_LEAVE, who));
    if (now && moved)
        TRY(trigger(s, id, EV_STEP_IN, who));
    return DND_OK;
}

// --- movement of creatures and zones ----------------------------------------------------------------------------
status zones_after_move(session *s, ent_id who, point from)
{
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_id id = z->h.id;
        area_inst now_area = zone_area(s, z);
        if (z->host == who) { // an emanation travels with its origin
            area_inst was_area = now_area;
            was_area.origin = from;
            FOR_ROWS(&s->w, TB_ENT, ent, e) {
                const bool was = area_has_entity(s, &was_area, e), now = area_has_entity(s, &now_area, e);
                TRY(settle_pair(s, id, e->h.id, was, now, false));
            }
            continue;
        }
        ent *e = E(s, who);
        if (e == nullptr)
            return DND_OK;
        const point here = e->pos;
        const bool now = area_has_entity(s, &now_area, e);
        e->pos = from;
        const bool was = area_has_entity(s, &now_area, e);
        e->pos = here;
        TRY(settle_pair(s, id, who, was, now, true));
    }
    return DND_OK;
}

status zone_move(session *s, zone_id id, point to)
{
    zone *z = zone_get(&s->w, id);
    if (z == nullptr)
        return DND_OK;
    const area_inst before = zone_area(s, z);
    z->pos = to;
    const area_inst after = zone_area(s, z);
    EMIT(s, ZONE_MOVED, zone_moved, z->def, .zone = (i32)id, .at = {to.x, to.y, to.z, to.map, to.corner});
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        TRY(settle_pair(s, id, e->h.id, area_has_entity(s, &before, e), area_has_entity(s, &after, e),
                        false));
    return DND_OK;
}

// --- lifecycle ------------------------------------------------------------------------------------------------------
status zone_create(session *s, const zone_args *a, zone_id *out)
{
    static const char *const shapes[] = {"none", "sphere", "cube", "cone", "line",
                                         "cylinder", "emanation", "wall"};
    const zone_def *d = db_zone(s->db, a->def);
    const ent_id source = a->source != 0         ? a->source
                          : a->use != nullptr    ? a->use->actor
                          : a->by != nullptr     ? a->by->source
                                                 : 0;
    cast_id cast = 0;
    if (a->use != nullptr && (a->use->seconds != 0 || a->use->concentration))
        TRY(cast_open(s, a->use, &cast));
    else if (a->by != nullptr)
        cast = a->by->cast;
    NEW_ROW(s, TB_ZONE, zone, z);
    const zone_id id = z->h.id;
    z->def = a->def;
    z->source = source;
    z->host = a->host != 0 ? a->host : d->attached ? source : 0;
    z->parent = a->by != nullptr && cast == 0 ? a->by->h.id : 0;
    z->pos = a->at;
    z->dir_x = (i16)a->dir_x;
    z->dir_y = (i16)a->dir_y;
    z->shape = d->area.shape;
    z->thick = d->area.thick;
    z->level = a->use != nullptr ? a->use->slot : a->by != nullptr ? a->by->level : 0;
    z->dc = (i16)(a->use != nullptr ? a->use->dc : a->by != nullptr ? a->by->dc : 0);
    z->atk = (i16)(a->use != nullptr ? a->use->atk : a->by != nullptr ? a->by->atk : 0);
    if (cast != 0) {
        cast_rec *k = cast_get(&s->w, cast);
        if (k != nullptr) {
            z->cast = cast;
            k->refs++;
        }
    }
    const i64 seconds = a->seconds > 0 ? a->seconds
                        : a->until != 0 ? 0
                        : a->use != nullptr ? a->use->seconds
                                            : 0;
    z->expires = seconds > 0 ? s->w.hdr->time + seconds : NEVER;
    z->until = (u8)((u64)a->until >> 56);
    z->until_ent = (ent_id)(u64)a->until;
    z->until_skip = z->until == UNTIL_TURN_END && is_turn_of(s, z->until_ent);
    z->anchor = current_turn(s) != 0 ? current_turn(s) : source;
    rctx c = ctx_for_zone(s, z);
    c.use = a->use;
    i32 size = a->size, width = 0, hp = 0;
    if (size == 0)
        TRY(num_eval(&c, d->area.size, &size));
    TRY(num_eval(&c, d->area.width, &width));
    TRY(num_eval(&c, d->hp, &hp));
    z->size = (i16)size;
    z->width = (i16)width;
    z->hp = hp;
    for (u32 i = 0; i < d->n_vars; i++)
        TRY(vm_run(&c, d->var_init[i], &z->vars[i]));
    const ent *h = E(s, z->host);
    if (h != nullptr)
        z->pos = h->pos;
    EMIT(s, ZONE_ADDED, zone_added, a->use != nullptr ? a->use->spell : 0, .zone = (i32)id,
         .zone_type = a->def, .source = source,
         .at = {z->pos.x, z->pos.y, z->pos.z, z->pos.map, z->pos.corner}, .shape = shapes[z->shape],
         .size = size, .width = width, .dir_x = z->dir_x, .dir_y = z->dir_y);
    if (out != nullptr)
        *out = id;
    TRY(run_zone_hooks(s, id, hook_id(EV_BEGIN, 0), &c));
    const area_inst area = zone_area(s, z);
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (zone_get(&s->w, id) == nullptr)
            return DND_OK;
        if (!e->dead && area_has_entity(s, &area, e)) {
            TRY(sync_inside(s, id, e->h.id, true));
            TRY(trigger(s, id, EV_APPEAR, e->h.id));
        }
    }
    return DND_OK;
}

status zone_remove(session *s, zone_id id)
{
    zone *z = zone_get(&s->w, id);
    if (z == nullptr)
        return DND_OK;
    TRY(run_zone_hooks(s, id, hook_id(EV_END, 0), nullptr));
    z = zone_get(&s->w, id);
    if (z == nullptr)
        return DND_OK;
    const cast_id cast = z->cast;
    const def_id def = z->def;
    row_free(&s->w, TB_ZONE, id);
    EMIT(s, ZONE_REMOVED, zone_removed, def, .zone = (i32)id);
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->zone == id && (f->state & EFS_ZONE))
            TRY(eff_remove(s, f->h.id));
    return cast_release(s, cast);
}

status zones_turn(session *s, ent_id who, bool start)
{
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_id id = z->h.id;
        rctx c = {.s = s, .who = who};
        if (z->source == who)
            TRY(run_zone_hooks(s, id, hook_id(start ? EV_TURN_START : EV_TURN_END, 1), &c));
        z = zone_get(&s->w, id);
        ent *e = E(s, who);
        if (z != nullptr && e != nullptr && zone_covers(s, z, e))
            TRY(trigger(s, id, start ? EV_START_IN : EV_END_IN, who));
        if (zone_get(&s->w, id) == nullptr)
            break;
    }
    return DND_OK;
}
