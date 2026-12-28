// Zones: persistent areas such as clouds, walls, auras, traps and light.
#include "rules/walker.h"

area_inst zone_area(session *s, const zone *z)
{
    area_inst a = {.shape = z->shape, .origin = z->pos, .dir_x = z->dir_x, .dir_y = z->dir_y,
                   .size = z->size, .width = z->width, .thick = z->thick, .host = z->host, .pool = z->pool};
    if (z->shape == AREA_CUBE && !db_zone(s->db, z->def)->area.from_self)
        a.dir_x = a.dir_y = 0; // it surrounds its point; the direction is for scripts, see `facing`
    const ent *h = E(s, z->host);
    if (h != nullptr)
        a.origin = h->pos;
    // Where a section of a wall has fallen one still passes through the wall: Wall of Ice leaves frigid air behind.
    if (db_zone(s->db, z->def)->section == 0)
        a.gaps = z;
    return a;
}

area_inst zone_barrier(session *s, const zone *z)
{
    area_inst a = zone_area(s, z);
    a.gaps = z;
    return a;
}

bool zone_covers(session *s, const zone *z, ent *e)
{
    const area_inst a = zone_area(s, z);
    return area_has_entity(s, &a, e);
}

// --- barriers --------------------------------------------------------------------------------------------------------
// The creature that has swallowed this one, 0 if it is out in the open.
static ent_id inside_of(session *s, ent *e)
{
    return e != nullptr && e->carrier != 0 && has_flag(s, e, FL_INSIDE) ? e->carrier : 0;
}

bool shielded_from(session *s, ent_id source, bool magic, i32 spell_level, ent *t)
{
    ent *src = E(s, source);
    if (source != t->h.id) {
        const ent_id around_t = inside_of(s, t), around_src = inside_of(s, src);
        if (around_t != around_src && around_t != source && around_src != t->h.id)
            return true;
        if (has_flag(s, t, FL_SEALED) || (src != nullptr && has_flag(s, src, FL_SEALED)) ||
            has_flag(s, t, FL_UNTARGETABLE))
            return true;
    }
    if (magic && t->null_magic > 0)
        return true;
    if (spell_level < 0)
        return false;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if ((d->wards.k <= 0 && d->wards.code.at == 0) || !zone_covers(s, z, t) ||
            (src != nullptr && zone_covers(s, z, src)))
            continue;
        rctx c = ctx_for_zone(s, z);
        i32 most = 0;
        if (num_eval(&c, d->wards, &most) == DND_OK && spell_level <= most)
            return true;
    }
    return false;
}

bool proof_against(session *s, const ent *t, def_id spell)
{
    const str_id tag = spell != 0 ? str_find(&s->db->strings, SV("proof_against_spell")) : 0;
    for (eff_id id = tag != 0 ? t->eff_first : 0; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        if (f->vars[0] == spell && db_has_tag(s->db, f->def, tag))
            return true;
        id = f->next;
    }
    return false;
}

status may_teleport(session *s, ent_id who, point to, bool *ok)
{
    *ok = false;
    ent *e = E(s, who);
    if (e == nullptr || e->dead || has_flag(s, e, FL_NO_TELEPORT) || has_flag(s, e, FL_CANT_BE_MOVED))
        return DND_OK;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        if (!d->bars_teleport || !zone_affects(s, z, e))
            continue;
        const area_inst a = zone_area(s, z);
        const bool inside = area_has_entity(s, &a, e), arrives = area_has_cell(s, &a, to);
        if (inside == arrives || (inside && !d->confines))
            continue;
        if (d->teleport_save != 0) {
            bool passed = false;
            const save_req r = {.who = who, .ability = d->teleport_save - 1u, .dc = z->dc, .source = z->source,
                                .cause = z->def, .magic = true, .spell = z->cast != 0};
            TRY(saving_throw(s, &r, &passed, nullptr));
            if (passed)
                continue;
        }
        note(s, who, "teleport_blocked", z->def, 0);
        return DND_OK;
    }
    *ok = true;
    return DND_OK;
}

bool line_crosses(session *s, const zone *z, point a, point b)
{
    const area_inst area = zone_area(s, z);
    const enum grid_kind g = grid_of(&s->w, a.map);
    const i32 dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    const i32 steps = imax(cells_apart(g, a, b), iabs(dz));
    for (i32 i = 1; i < steps; i++) {
        point p = a;
        if (g == GRID_SQUARE) {
            p.x = (i16)(a.x + floor_div(2 * dx * i + steps, 2 * steps));
            p.y = (i16)(a.y + floor_div(2 * dy * i + steps, 2 * steps));
        } else {
            p = on_the_way(g, a, b, i, steps);
        }
        p.z = (i16)(a.z + floor_div(2 * dz * i + steps, 2 * steps));
        if (area_has_cell(s, &area, p))
            return true;
    }
    return false;
}

static bool spans_planes(session *s, const zone *z)
{
    return db_has_tag(s->db, z->def, str_find(&s->db->strings, SV("spans_planes")));
}

static bool shares_plane(session *s, const zone *z, ent *e)
{
    ent *host = E(s, z->host);
    return has_flag(s, e, FL_ETHEREAL) == (host != nullptr ? has_flag(s, host, FL_ETHEREAL) : z->ethereal) ||
           spans_planes(s, z);
}

// Whether the area reaches the creature at all, leaving aside its condition.
static bool zone_reaches(session *s, zone *z, ent *e)
{
    const zone_def *d = db_zone(s->db, z->def);
    const ent *src = E(s, z->source);
    if (!shares_plane(s, z, e) || e->section_of == z->h.id)
        return false;
    if (z->cast != 0 && !d->antimagic) {
        const cast_rec *k = cast_get(&s->w, z->cast);
        const i32 level = k != nullptr && k->spell != 0 ? db_spell(s->db, k->spell)->level : -1;
        if (shielded_from(s, z->source, true, level, e) || (k != nullptr && proof_against(s, e, k->spell)))
            return false;
    }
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
    return true;
}

bool zone_affects(session *s, zone *z, ent *e)
{
    const zone_def *d = db_zone(s->db, z->def);
    if (!zone_reaches(s, z, e))
        return false;
    if (d->filter.at == 0)
        return true;
    rctx c = ctx_for_zone(s, z);
    c.who = e->h.id;
    return vm_test(&c, d->filter);
}

// --- reactions of the zone to one creature ---------------------------------------------------------------------------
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

// Whoever leaves one of several overlapping zones of a kind stays under the influence of the others.
static status sync_inside(session *s, zone_id id, ent_id who, bool inside);
static status sync_others(session *s, def_id inside, ent_id who)
{
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        ent *e = E(s, who);
        if (e == nullptr || e->dead)
            return DND_OK;
        if (db_zone(s->db, z->def)->inside == inside && zone_covers(s, z, e))
            TRY(sync_inside(s, z->h.id, who, true));
    }
    return DND_OK;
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
    // from another zone of the same kind: only the most potent one applies, unless they say otherwise
    const effect *other = nullptr;
    for (eff_id f = e->eff_first; f != 0 && have == 0;) {
        const effect *x = eff_get(&s->w, f);
        if (x->def == d->inside && !(x->state & EFS_ENDING)) {
            if (x->zone == id)
                have = f;
            else if (x->state & EFS_ZONE)
                other = x;
        }
        f = x->next;
    }
    // What a changeable condition confers lies dormant while the condition doesn't hold.
    const bool want = inside && (d->fickle ? zone_reaches(s, z, e) : zone_affects(s, z, e));
    if (want && have == 0 && (other == nullptr || other->level < z->level || db_effect(s->db, d->inside)->multi)) {
        const apply_args a = {.def = d->inside, .source = z->source, .by_zone = z, .state = EFS_ZONE,
                              .no_cast = true};
        return eff_apply(s, who, &a, nullptr);
    }
    if (want || have == 0)
        return DND_OK;
    TRY(eff_remove(s, have));
    return sync_others(s, d->inside, who);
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

status zone_left(session *s, zone_id id, ent_id who) { return settle_pair(s, id, who, true, false, false); }

// --- movement of creatures and zones ---------------------------------------------------------------------------------
// Whether anything comes of somebody's stepping in or out.
static bool minds_visitors(const zone_def *d)
{
    const u32 hooks[] = {hook_id(EV_ENTER, 0), hook_id(EV_LEAVE, 0), hook_id(EV_STEP_IN, 0)};
    bool minds = d->inside != 0;
    for (u32 i = 0; i < countof(hooks); i++)
        minds |= (d->hook_mask[hooks[i] / 64] & bit64(hooks[i] % 64)) != 0;
    return minds;
}

// Every 5 feet that somebody moves within an area count, and so does the first step into it. On free maps, where steps
// are smaller than that, they have to be added up.
static bool goes_far_enough(session *s, ent *e, point from)
{
    if (e == nullptr || e->pos.map != from.map || grid_of(&s->w, from.map) != GRID_FREE)
        return true;
    const i32 far = e->turn.paces + stretch_to(from, e->pos, false).length;
    e->turn.paces = (u16)(far % (5 * FINE));
    return far >= 5 * FINE;
}

status zones_after_move(session *s, ent_id who, point from)
{
    const bool far = goes_far_enough(s, E(s, who), from);
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_id id = z->h.id;
        if (!minds_visitors(db_zone(s->db, z->def)))
            continue;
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
        if (now && !was)
            e->turn.paces = 0;
        TRY(settle_pair(s, id, who, was, now, far || !was));
    }
    return DND_OK;
}

status zones_after_crossing(session *s, ent_id who)
{
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_id id = z->h.id;
        if (spans_planes(s, z))
            continue;
        FOR_ROWS(&s->w, TB_ENT, ent, e) {
            if ((e->h.id == who) == (z->host == who) || !zone_covers(s, z, e))
                continue; // either it has crossed or the origin of the area has
            const bool now = shares_plane(s, z, e);
            TRY(settle_pair(s, id, e->h.id, !now, now, false));
        }
    }
    return DND_OK;
}

status zone_move(session *s, zone_id id, point to)
{
    zone *z = zone_get(&s->w, id);
    if (z == nullptr || z->pool != 0) // what lies on the ground stays there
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

status zone_turn(session *s, zone_id id, i32 dir_x, i32 dir_y)
{
    zone *z = zone_get(&s->w, id);
    if (z == nullptr || (dir_x == 0 && dir_y == 0))
        return DND_OK;
    const area_inst before = zone_area(s, z);
    z->dir_x = (i16)dir_x;
    z->dir_y = (i16)dir_y;
    const area_inst after = zone_area(s, z);
    EMIT(s, ZONE_MOVED, zone_moved, z->def, .zone = (i32)id,
         .at = {z->pos.x, z->pos.y, z->pos.z, z->pos.map, z->pos.corner}, .dir_x = dir_x, .dir_y = dir_y);
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        TRY(settle_pair(s, id, e->h.id, area_has_entity(s, &before, e), area_has_entity(s, &after, e),
                        false));
    return DND_OK;
}

// A search or study with this result notices hidden zones (traps) close by.
status discover_zones(session *s, ent_id who, u32 skill, i32 total, i32 feet, u32 *found)
{
    *found = 0;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        ent *e = E(s, who);
        if (!z->secret || d->detect_dc == 0 || d->detect_skill != skill || total < d->detect_dc || e == nullptr ||
            (!zone_covers(s, z, e) && (z->pos.map != e->pos.map || distance_point(s, e, z->pos) > feet)))
            continue;
        z->secret = false;
        ++*found;
        EMIT(s, DISCOVERED, discovered, 0, .who = who, .zone = (i32)z->h.id, .zone_type = z->def);
    }
    return DND_OK;
}

status zone_exempt(session *s, zone_id id, ent_id who)
{
    zone *z = zone_get(&s->w, id);
    if (z == nullptr || z->exempt_n >= countof(z->exempt))
        return DND_OK;
    z->exempt[z->exempt_n++] = who;
    return sync_inside(s, id, who, false);
}

// --- walls that can be breached --------------------------------------------------------------------------------------
// Sections are counted along the wall, from where it begins. On squares they are square as well.
static i32 section_width(session *s, const zone *z) // in cells
{
    return db_zone(s->db, z->def)->section_cells * 5 / cell_ft(grid_of(&s->w, z->pos.map));
}

static opening section_around(session *s, const zone *z, point p)
{
    const i32 n = section_width(s, z);
    if (grid_of(&s->w, z->pos.map) != GRID_SQUARE)
        return (opening){.x = p.x, .y = p.y, .cells = (u16)n}; // any of its cells will do
    const i32 x = z->pos.x - (z->dir_x < 0 ? n - 1 : 0), y = z->pos.y - (z->dir_y < 0 ? n - 1 : 0);
    return (opening){.x = (i16)(x + floor_div(p.x - x, n) * n), .y = (i16)(y + floor_div(p.y - y, n) * n),
                     .cells = (u16)n};
}

// Not for squares: the number of the section, `n` cells long, that a cell of a wall belongs to. That of a round one is
// counted around its middle.
static i32 section_no(session *s, const zone *z, point p, i32 n)
{
    const enum grid_kind g = grid_of(&s->w, p.map);
    if (z->shape == AREA_WALL) {
        const spot v = from_to(spot_of(g, z->pos), spot_of(g, p)), d = bearing(g, z->dir_x, z->dir_y);
        const i64 along = i64_max(dot(g, v, d), 0);
        return (i32)isqrt((u32)(along * along / i64_max((i64)4 * n * n * unit2(g) * dot(g, d, d), 1)));
    }
    if (g == GRID_FREE) { // the circle is 2 pi times as long as its radius
        const i64 around = (i64)angle_of(p.x - z->pos.x, p.y - z->pos.y) * z->size * 6'434 / 1'024;
        return (i32)(around / ((i64)n * FULL_TURN));
    }
    const i32 away = cells_apart(g, z->pos, p);
    return away == 0 ? 0 : place_on_ring(g, z->pos, p) * (z->size / 5) / (away * n);
}

bool gap_has_cell(session *s, const zone *z, opening g, point p)
{
    const enum grid_kind grid = grid_of(&s->w, p.map);
    if (grid == GRID_SQUARE)
        return p.x >= g.x && p.x < g.x + g.cells && p.y >= g.y && p.y < g.y + g.cells;
    const point at = {.x = g.x, .y = g.y, .z = p.z, .map = p.map};
    const zone_def *d = db_zone(s->db, z->def);
    return d->section != 0 && g.cells == section_width(s, z)
               ? section_no(s, z, at, g.cells) == section_no(s, z, p, g.cells)
               : block_has(grid, at, g.cells, p);
}

bool next_in_gap(session *s, const zone *z, opening g, u32 *i, point *p)
{
    area_inst whole = zone_area(s, z);
    whole.gaps = nullptr;
    const map_rec *m = map_info(&s->w, whole.origin.map);
    const i32 r = 2 * g.cells + z->thick / cell_ft(grid_of(&s->w, whole.origin.map)); // no cell of it is further away
    const i32 x = imax(g.x - r, 0), y = imax(g.y - r, 0);
    const i32 wide = imin(g.x + r, m->w - 1) - x + 1, high = imin(g.y + r, m->h - 1) - y + 1;
    while (wide > 0 && high > 0 && *i < (u32)(wide * high)) {
        const i32 k = (i32)(*i)++;
        *p = (point){.x = (i16)(x + k % wide), .y = (i16)(y + k / wide), .z = whole.origin.z, .map = whole.origin.map};
        if (gap_has_cell(s, z, g, *p) && area_has_cell(s, &whole, *p))
            return true;
    }
    return false;
}

status wall_section(session *s, point at, ent_id *out)
{
    *out = 0;
    FOR_ROWS(&s->w, TB_ZONE, zone, z) {
        const zone_def *d = db_zone(s->db, z->def);
        const zone_id id = z->h.id;
        const area_inst wall = zone_barrier(s, z);
        if (d->section == 0 || *out != 0 || !area_has_cell(s, &wall, at))
            continue;
        const opening g = section_around(s, z, at);
        FOR_ROWS(&s->w, TB_ENT, ent, e) {
            if (e->section_of != id || !gap_has_cell(s, z, g, e->pos))
                continue;
            *out = e->h.id;
            const point was = e->pos;
            e->pos = at; // the same damaged section, struck elsewhere
            if (was.x != at.x || was.y != at.y || was.z != at.z)
                EMIT(s, MOVED, moved, z->def, .who = e->h.id, .from = {was.x, was.y, was.z, was.map, 0},
                     .to = {at.x, at.y, at.z, at.map, 0}, .mode = "placed");
        }
        if (*out == 0) {
            TRY(spawn(s, &(spawn_args){.monster = d->section, .at = at, .level = z->level, .average_hp = true,
                                       .exact = true, .section_of = id}, out));
        }
    }
    const terrain_def *t = terrain_at(s, at);
    if (*out != 0 || t == nullptr || t->breaks == 0)
        return DND_OK;
    // On free maps a door is more than a cell wide: wherever it is struck, it is the same one.
    const i32 wide = grid_of(&s->w, at.map) == GRID_FREE ? 5 : 0;
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (e->section_of == OF_THE_GROUND && e->pos.map == at.map && e->monster == t->breaks &&
            imax(iabs(e->pos.x - at.x), iabs(e->pos.y - at.y)) <= wide) {
            *out = e->h.id;
            e->pos = at;
        }
    return *out != 0 ? DND_OK
                     : spawn(s, &(spawn_args){.monster = t->breaks, .at = at, .exact = true,
                                              .section_of = OF_THE_GROUND}, out);
}

// On free maps a door, a tree or a window takes up several cells, which change together: this is the square around all
// of it if it reaches no further than twice `n` feet, otherwise that of `n` feet around the point.
static i32 square_around(session *s, point *p, i32 n)
{
    constexpr i32 FAR = 30;
    const cell *k = map_cell(&s->w, p->map, p->x, p->y);
    const i32 far = 2 * n, low = (n - 1) / 2;
    point corner = *p;
    corner.x = (i16)(p->x - low);
    corner.y = (i16)(p->y - low);
    if (k == nullptr || far > FAR) {
        *p = corner;
        return n;
    }
    static_assert((2 * FAR + 1) * (2 * FAR + 1) <= UINT16_MAX);
    u8 seen[(2 * FAR + 1) * (2 * FAR + 1)] = {};
    u16 list[(2 * FAR + 1) * (2 * FAR + 1)];
    const i32 wide = 2 * FAR + 1;
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    u32 len = 0;
    list[len++] = (u16)(FAR * wide + FAR);
    seen[FAR * wide + FAR] = 1;
    for (u32 i = 0; i < len; i++) {
        const i32 x = list[i] % wide - FAR, y = list[i] / wide - FAR;
        if (iabs(x) >= far || iabs(y) >= far) { // the ground itself, or a wall
            *p = corner;
            return n;
        }
        x0 = imin(x0, x);
        y0 = imin(y0, y);
        x1 = imax(x1, x);
        y1 = imax(y1, y);
        for (i32 d = 0; d < 8; d += 2) {
            const i32 u = x + COMPASS[d][0], v = y + COMPASS[d][1], at = (v + FAR) * wide + u + FAR;
            const cell *q = map_cell(&s->w, p->map, p->x + u, p->y + v);
            if (q == nullptr || q->terrain != k->terrain || seen[at])
                continue;
            seen[at] = 1;
            list[len++] = (u16)at;
        }
    }
    p->x = (i16)(p->x + x0);
    p->y = (i16)(p->y + y0);
    return imax(x1 - x0, y1 - y0) + 1;
}

// Free maps: only what is of the same kind as the middle turns into something else, not a wall that stands beside it.
static void change_square(session *s, point p, i32 n, i32 terrain, i32 depth)
{
    const cell *middle = map_cell(&s->w, p.map, p.x, p.y);
    const i32 was = middle != nullptr ? middle->terrain : -1;
    point low = {.x = (i16)(p.x - (n - 1) / 2), .y = (i16)(p.y - (n - 1) / 2), .z = p.z, .map = p.map};
    if (terrain >= 0) {
        low = p;
        low.corner = 0;
        n = square_around(s, &low, n);
    }
    for (i32 y = low.y; y < low.y + n; y++)
        for (i32 x = low.x; x < low.x + n; x++) {
            const cell *k = map_cell(&s->w, p.map, x, y);
            if (k == nullptr || (terrain >= 0 && k->terrain != was))
                continue;
            cell *c = edit_cell(&s->w, p.map, x, y);
            c->terrain = terrain >= 0 ? (u8)terrain : c->terrain;
            c->height = (i8)iclamp(c->height - depth, -128, 127);
        }
    EMIT(s, TERRAIN_CHANGED, terrain_changed, 0, .at = {low.x, low.y, low.z, low.map, 0}, .size = n,
         .was = terrain >= 0 && was >= 0 ? s->db->enum_def[K_TERRAIN][was] : 0,
         .terrain = terrain >= 0 ? s->db->enum_def[K_TERRAIN][terrain & 63] : 0, .depth = depth);
}

static void change_cells(session *s, point p, i32 n, i32 terrain, i32 depth)
{
    const enum grid_kind g = grid_of(&s->w, p.map);
    const map_rec *m = map_info(&s->w, p.map);
    const bool square = g == GRID_SQUARE; // otherwise every cell is reported by itself
    const def_id becomes = terrain >= 0 ? s->db->enum_def[K_TERRAIN][terrain & 63] : 0;
    p.corner = square ? 0 : p.corner;
    for (i32 y = imax(p.y - n, 0); y <= p.y + n && y < m->h; y++)
        for (i32 x = imax(p.x - n, 0); x <= p.x + n && x < m->w; x++) {
            const point q = {.x = (i16)x, .y = (i16)y, .z = p.z, .map = p.map};
            cell *k = block_has(g, p, n, q) ? edit_cell(&s->w, p.map, x, y) : nullptr;
            if (k == nullptr)
                continue;
            if (terrain >= 0)
                k->terrain = (u8)terrain;
            k->height = (i8)iclamp(k->height - depth / 5, -128, 127);
            if (!square)
                EMIT(s, TERRAIN_CHANGED, terrain_changed, 0, .at = {q.x, q.y, q.z, q.map, 0}, .size = 5,
                     .terrain = becomes, .depth = depth);
        }
    if (square)
        EMIT(s, TERRAIN_CHANGED, terrain_changed, 0,
             .at = {(i16)(p.x - (n - 1) / 2), (i16)(p.y - (n - 1) / 2), p.z, p.map, 0}, .size = n * 5,
             .terrain = becomes, .depth = depth);
}

status change_ground(session *s, point p, i32 feet, i32 terrain, i32 depth)
{
    const enum grid_kind g = grid_of(&s->w, p.map);
    if (g == GRID_FREE)
        change_square(s, p, imax(feet, 1), terrain, depth);
    else
        change_cells(s, p, imax(feet / 5, 1), terrain, depth);
    TRY(tidy_ground(s));
    TRY(bare_walls(s, p.map));
    if (depth <= 0)
        return DND_OK;
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (e->pos.map == p.map && !e->flying && in_the_air(s, e->pos))
            TRY(settle(s, e->h.id));
    return DND_OK;
}

// A damaged door is of no interest once there is no such door any more.
status tidy_ground(session *s)
{
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        const terrain_def *t = e->section_of == OF_THE_GROUND ? terrain_at(s, e->pos) : nullptr;
        if (t != nullptr && t->breaks != e->monster)
            TRY(remove_entity(s, e->h.id));
    }
    return DND_OK;
}

status open_gap(session *s, zone_id id, point at, i32 feet, bool *done)
{
    *done = false;
    zone *z = zone_get(&s->w, id);
    if (z == nullptr || z->n_gaps == ZONE_GAPS)
        return DND_OK;
    const area_inst left = zone_barrier(s, z);
    if (!area_has_cell(s, &left, at))
        return DND_OK;
    *done = true;
    ent_id inside[128];
    const area_inst area = zone_area(s, z);
    const u32 n = area_entities(s, &area, inside, countof(inside));
    const enum grid_kind grid = grid_of(&s->w, z->pos.map);
    const opening g = feet > 0 ? (opening){.x = at.x, .y = at.y,
                                           .cells = (u16)iclamp(feet / cell_ft(grid), 1, UINT8_MAX)}
                               : section_around(s, z, at);
    z->gaps[z->n_gaps++] = g;
    const bool square = !is_hex(grid); // otherwise every cell is reported by itself
    if (grid == GRID_FREE)
        EMIT(s, ZONE_BREACHED, zone_breached, z->def, .zone = (i32)id, .at = {g.x, g.y, z->pos.z, z->pos.map, 0},
             .size = g.cells);
    else if (square)
        EMIT(s, ZONE_BREACHED, zone_breached, z->def, .zone = (i32)id, .at = {g.x, g.y, z->pos.z, z->pos.map, 0},
             .size = g.cells * 5);
    point p;
    for (u32 i = 0; !square && next_in_gap(s, z, g, &i, &p);)
        EMIT(s, ZONE_BREACHED, zone_breached, z->def, .zone = (i32)id, .at = {p.x, p.y, p.z, p.map, 0}, .size = 5);
    for (u32 i = 0; i < n && (z = zone_get(&s->w, id)) != nullptr; i++) {
        ent *e = E(s, inside[i]);
        if (e != nullptr && !zone_covers(s, z, e))
            TRY(settle_pair(s, id, inside[i], true, false, false));
    }
    return DND_OK;
}

// The object that stood for a section of a wall has been destroyed.
status section_falls(session *s, ent_id who)
{
    const ent *e = E(s, who);
    const zone_id wall = e->section_of;
    const point at = e->pos;
    TRY(remove_entity(s, who));
    if (wall == OF_THE_GROUND)
        return change_ground(s, at, 5, terrain_at(s, at)->leaves, 0);
    bool done;
    return open_gap(s, wall, at, 0, &done);
}

// --- lifecycle -------------------------------------------------------------------------------------------------------
static u32 cells_inside(session *s, const area_inst *a, ent *e, point at)
{
    const enum grid_kind g = grid_of(&s->w, at.map);
    const i32 n = space_of(s, e);
    u32 k = 0;
    for (u32 i = 0; i < space_size(g, n); i++)
        k += area_has_cell(s, a, space_cell(g, at, n, i));
    return k;
}

// "Creatures only partially inside the area, or those too large to fit inside it, are pushed away from the center of
// the area until they are completely outside."
static status expel(session *s, zone_id id)
{
    zone *z = zone_get(&s->w, id);
    const area_inst area = zone_area(s, z);
    const point here = z->pos;
    const enum grid_kind g = grid_of(&s->w, area.origin.map);
    z->pos.map = 0; // no obstacle yet
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        const u32 in = e->dead || e->pos.map != area.origin.map ? 0 : cells_inside(s, &area, e, e->pos);
        if (in == 0 || in == space_size(g, space_of(s, e)))
            continue;
        const point from = e->pos;
        point best = from;
        i64 way = INT64_MAX;
        const i32 far = g == GRID_FREE ? 30 : 12, wide = 2 * far + 1;
        for (i32 i = 0; i < wide * wide; i++) {
            point to = {.x = (i16)(from.x - far + i % wide), .y = (i16)(from.y - far + i / wide), .z = from.z,
                        .map = from.map};
            const spot v = from_to(spot_of(g, from), spot_of(g, to));
            const i64 d = dot(g, v, v);
            if (d >= way || map_cell(&s->w, to.map, to.x, to.y) == nullptr)
                continue;
            to.z = (i16)imax(to.z, height_at(s, to));
            if (cells_inside(s, &area, e, to) == 0 && can_stand(s, e, to, false)) {
                best = to;
                way = d;
            }
        }
        if (way == INT64_MAX)
            continue;
        EMIT(s, PUSHED, pushed, z->def, .who = e->h.id, .from = {from.x, from.y, from.z, from.map, 0},
             .to = {best.x, best.y, best.z, best.map, 0});
        TRY(relocate(s, e->h.id, best, true));
        if ((z = zone_get(&s->w, id)) == nullptr)
            return DND_OK;
    }
    z->pos = here;
    return DND_OK;
}

status zone_create(session *s, const zone_args *a, zone_id *out)
{
    static const char *const shapes[] = {AREA_NAMES};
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
    else if (a->by_zone != nullptr)
        cast = a->by_zone->cast;
    if ((a->use != nullptr && a->use->lapsed) || (a->use == nullptr && cast != 0 && cast_over(s, cast))) {
        *out = 0;
        return DND_OK;
    }
    NEW_ROW(s, TB_ZONE, zone, z);
    const zone_id id = z->h.id;
    z->def = a->def;
    z->source = source;
    z->host = a->host != 0 ? a->host : d->attached ? source : 0;
    z->ethereal = E(s, source) != nullptr && has_flag(s, E(s, source), FL_ETHEREAL);
    z->parent = a->by != nullptr && cast == 0 ? a->by->h.id : 0;
    z->pos = a->at;
    z->dir_x = (i16)a->dir_x;
    z->dir_y = (i16)a->dir_y;
    z->shape = d->area.shape;
    if ((z->shape == AREA_WALL || z->shape == AREA_LINE || z->shape == AREA_CONE) && a->dir_x == 0 && a->dir_y == 0)
        z->dir_x = 1;
    z->thick = d->area.thick;
    z->secret = d->secret;
    if (a->use != nullptr) {
        z->level = a->use->slot;
        z->dc = (i16)a->use->dc;
        z->atk = (i16)a->use->atk;
    } else if (a->by != nullptr) {
        z->level = a->by->level;
        z->dc = a->by->dc;
        z->atk = a->by->atk;
    } else if (a->by_zone != nullptr) {
        z->level = a->by_zone->level;
        z->dc = a->by_zone->dc;
        z->atk = a->by_zone->atk;
    } else {
        z->dc = (i16)a->dc;
    }
    if (cast != 0) {
        cast_rec *k = cast_get(&s->w, cast);
        if (k != nullptr) {
            z->cast = cast;
            k->refs++;
        }
    }
    const i64 meant = a->seconds > 0 ? a->seconds
                      : a->until != 0 ? 0
                      : a->use != nullptr ? a->use->seconds
                                          : 0;
    const i64 seconds = meant == 0 && a->until == 0 && z->cast == 0 ? d->lasts : meant;
    z->expires = seconds > 0                      ? s->w.hdr->time + seconds
                 : z->cast != 0 && a->until == 0 ? cast_get(&s->w, z->cast)->ends
                                                 : NEVER;
    z->until = (u8)((u64)a->until >> 56);
    z->until_ent = (ent_id)(u64)a->until;
    z->until_skip = z->until == UNTIL_TURN_END && is_turn_of(s, z->until_ent);
    z->anchor = current_turn(s) != 0 ? current_turn(s) : source;
    rctx c = ctx_for_zone(s, z);
    c.use = a->use;
    i32 size = a->size, width = 0;
    if (size == 0 && a->use != nullptr && a->use->how != nullptr)
        size = a->use->how->area;
    if (size == 0)
        TRY(num_eval(&c, d->area.size, &size));
    TRY(num_eval(&c, d->area.width, &width));
    z->size = (i16)size;
    z->width = (i16)width;
    for (u32 i = 0; i < d->n_vars; i++)
        TRY(vm_run(&c, d->var_init[i], &z->vars[i]));
    if (a->var != 0)
        z->vars[0] = a->var;
    const ent *h = E(s, z->host);
    if (h != nullptr)
        z->pos = h->pos;
    if (d->surface) {
        TRY(surface_lay(s, id, a->cells));
        z = zone_get(&s->w, id);
        if (z->pool == 0) { // nothing is left of it: whatever it met has reacted instead
            cast = z->cast;
            row_free(&s->w, TB_ZONE, id);
            if (out != nullptr)
                *out = 0;
            TRY(cast_release(s, cast));
            return react_now(s);
        }
    }
    EMIT(s, ZONE_ADDED, zone_added, a->use != nullptr ? a->use->spell : 0, .zone = (i32)id,
         .zone_type = a->def, .source = source,
         .at = {z->pos.x, z->pos.y, z->pos.z, z->pos.map, z->pos.corner}, .shape = shapes[z->shape],
         .size = size, .width = width, .dir_x = z->dir_x, .dir_y = z->dir_y);
    TRY(surface_told(s, id));
    if (out != nullptr)
        *out = id;
    if (d->expels)
        TRY(expel(s, id));
    TRY(run_zone_hooks(s, id, hook_id(EV_BEGIN, 0), &c));
    z = zone_get(&s->w, id);
    if (z == nullptr)
        return DND_OK;
    const area_inst area = zone_area(s, z);
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (zone_get(&s->w, id) == nullptr)
            return DND_OK;
        if (!e->dead && area_has_entity(s, &area, e)) {
            TRY(sync_inside(s, id, e->h.id, true));
            TRY(trigger(s, id, EV_APPEAR, e->h.id));
        }
    }
    if (!d->surface && d->element != 0)
        TRY(expose_area(s, &area, d->element, source));
    return react_now(s);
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
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        if (e->section_of == id)
            TRY(remove_entity(s, e->h.id));
    surface_dries(s, z = zone_get(&s->w, id));
    row_free(&s->w, TB_ZONE, id);
    EMIT(s, ZONE_REMOVED, zone_removed, def, .zone = (i32)id);
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->zone == id && (f->state & EFS_ZONE)) {
            const ent_id who = f->owner;
            TRY(eff_remove(s, f->h.id));
            TRY(sync_others(s, db_zone(s->db, def)->inside, who));
        }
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
    }
    return DND_OK;
}
