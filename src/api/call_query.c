// JSON queries: everything a frontend needs to draw maps, sheets, menus and tooltips.
#include "api/call.h"

static dnd_point pub(point p) { return (dnd_point){p.x, p.y, p.z, p.map, p.corner}; }

void ids_of_mask(jw *w, const session *s, const char *key, const def_id *table, u64 mask)
{
    if (mask == 0)
        return;
    jw_key(w, key);
    jw_open(w, '[');
    FOR_BITS(k, mask)
        if (table[k] != 0)
            jw_cstr(w, db_id(s->db, table[k]));
    jw_close(w, ']');
}

// --- summaries -------------------------------------------------------------------------------------------------------
static void entity_summary(jw *w, session *s, ent *e)
{
    derive(s, e);
    JW_INT(w, "id", e->h.id);
    JW_STR(w, "name", e->name);
    write_def(w, s, "monster", e->monster);
    write_def(w, s, "form", e->form);
    if (e->kind == ENT_OBJECT)
        JW_BOOL(w, "object", true);
    if (e->pc)
        JW_BOOL(w, "character", true);
    JW_INT(w, "team", e->team);
    JW_INT(w, "controller", controller_of(s, e));
    JW_INT(w, "hp", e->hp);
    JW_INT(w, "max_hp", max_hp(s, e));
    if (e->temp_hp > 0)
        JW_INT(w, "temp_hp", e->temp_hp);
    JW_INT(w, "ac", armor_class(s, e, nullptr, nullptr));
    JW_STR(w, "size", SIZES[size_of(s, e)]);
    if (e->dead)
        JW_BOOL(w, "dead", true);
    if (e->stable)
        JW_BOOL(w, "stable", true);
    if (e->hp == 0 && !e->dead && !e->stable && e->pc) {
        jw_key(w, "death_saves");
        jw_open(w, '{');
        JW_INT(w, "successes", e->death_ok);
        JW_INT(w, "failures", e->death_fail);
        jw_close(w, '}');
    }
    if (e->flying)
        JW_BOOL(w, "flying", true);
    if (e->mount != 0)
        JW_INT(w, "mount", e->mount);
    if (e->rider != 0)
        JW_INT(w, "rider", e->rider);
    if (e->summoner != 0)
        JW_INT(w, "summoner", e->summoner);
    write_point(w, "position", pub(e->pos));
    if (option(s, "sight_cones") != 0 && e->pos.map != 0)
        JW_INT(w, "facing", e->facing * 360 / FULL_TURN);
    ids_of_mask(w, s, "conditions", s->db->conditions, e->d.conditions);
    const cast_rec *k = cast_get(&s->w, e->concentration);
    if (k != nullptr)
        write_def(w, s, "concentration", k->spell != 0 ? k->spell : k->action);
}

static void combat_summary(jw *w, session *s)
{
    const combat_state *c = &s->w.hdr->combat;
    jw_key(w, "combat");
    jw_open(w, '{');
    JW_BOOL(w, "active", c->active);
    if (c->active) {
        JW_INT(w, "round", c->round);
        if (dnd_current_turn(s) != 0)
            JW_INT(w, "turn", dnd_current_turn(s));
        bool shared = false;
        FOR_ROWS(&s->w, TB_ENT, ent, o)
            shared |= o->turn.shares && !o->dead;
        if (shared) { // all who may act now, in any order
            jw_key(w, "sharing");
            jw_open(w, '[');
            FOR_ROWS(&s->w, TB_ENT, ent, o)
                if (o->turn.shares && !o->dead)
                    jw_int(w, o->h.id);
            jw_close(w, ']');
        }
        jw_key(w, "order");
        jw_open(w, '[');
        for (u32 i = 0; i < c->n; i++) {
            const ent *e = E(s, c->order[i]);
            if (e == nullptr)
                continue;
            jw_open(w, '{');
            JW_INT(w, "entity", e->h.id);
            JW_INT(w, "initiative", e->init);
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
    jw_close(w, '}');
}

static void write_gap(jw *w, point at, i32 feet)
{
    jw_open(w, '{');
    write_point(w, "position", pub(at));
    JW_INT(w, "size", feet);
    jw_close(w, '}');
}

static void zone_summary(jw *w, session *s, const zone *z)
{
    static const char *const shapes[] = {AREA_NAMES};
    const area_inst a = zone_area(s, z);
    jw_open(w, '{');
    JW_INT(w, "id", z->h.id);
    write_def(w, s, "zone", z->def);
    JW_INT(w, "source", z->source);
    if (z->host != 0)
        JW_INT(w, "host", z->host);
    if (z->secret)
        JW_BOOL(w, "secret", true);
    write_point(w, "position", pub(a.origin));
    JW_STR(w, "shape", shapes[z->shape]);
    JW_INT(w, "size", z->size);
    if (z->width > 0)
        JW_INT(w, "width", z->width);
    if (z->dir_x != 0 || z->dir_y != 0) {
        jw_key(w, "direction");
        jw_open(w, '[');
        jw_int(w, z->dir_x);
        jw_int(w, z->dir_y);
        jw_close(w, ']');
    }
    if (z->n_gaps > 0) {
        jw_key(w, "gaps");
        jw_open(w, '[');
        for (u32 i = 0; i < z->n_gaps; i++) {
            const opening g = z->gaps[i];
            if (!is_hex(grid_of(&s->w, z->pos.map))) {
                write_gap(w, (point){.x = g.x, .y = g.y, .z = z->pos.z, .map = z->pos.map},
                          g.cells * cell_ft(grid_of(&s->w, z->pos.map)));
                continue;
            }
            point p;
            for (u32 k = 0; next_in_gap(s, z, g, &k, &p);)
                write_gap(w, p, 5);
        }
        jw_close(w, ']');
    }
    if (z->pool != 0) {
        const u32 n = surface_runs(s, z, nullptr, 0);
        dnd_run *runs = arena_array(&s->tmp, dnd_run, n + 1);
        if (runs != nullptr)
            write_cells(w, runs, surface_runs(s, z, runs, n));
    }
    if (z->expires != NEVER)
        JW_INT(w, "seconds_left", z->expires - s->w.hdr->time);
    jw_close(w, '}');
}

static status query_state(session *s, jw *w)
{
    JW_INT(w, "time", s->w.hdr->time);
    combat_summary(w, s);
    jw_key(w, "entities");
    jw_open(w, '[');
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        jw_open(w, '{');
        entity_summary(w, s, e);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    jw_key(w, "zones");
    jw_open(w, '[');
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        zone_summary(w, s, z);
    jw_close(w, ']');
    jw_key(w, "ground_items");
    jw_open(w, '[');
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->owner == 0 && !i->spent) {
            jw_open(w, '{');
            JW_INT(w, "id", i->h.id);
            write_def(w, s, "item", i->def);
            JW_INT(w, "quantity", i->qty);
            write_point(w, "position", pub(i->pos));
            jw_close(w, '}');
        }
    jw_close(w, ']');
    return DND_OK;
}

// --- the character sheet ---------------------------------------------------------------------------------------------
static void write_items(jw *w, session *s, const ent *e)
{
    jw_key(w, "items");
    jw_open(w, '[');
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        id = i->next;
        const item_def *d = db_item(s->db, i->def);
        jw_open(w, '{');
        JW_INT(w, "id", i->h.id);
        write_def(w, s, "item", i->def);
        write_def(w, s, "base", i->base);
        JW_INT(w, "quantity", i->qty);
        if (i->slot != SLOT_NONE)
            JW_STR(w, "slot", SLOT_NAMES[i->slot]);
        if (i->container != 0)
            JW_INT(w, "container", i->container);
        if (d->attune)
            JW_BOOL(w, "attuned", is_attuned(i));
        if (!i->identified)
            JW_BOOL(w, "unidentified", true);
        if (d->charges > 0) {
            JW_INT(w, "charges", i->charges);
            if (d->charges_dice == 0)
                JW_INT(w, "charges_maximum", d->charges);
        }
        if (i->lit)
            JW_BOOL(w, "lit", true);
        write_def(w, s, "spell", i->spell);
        if (i->spell != 0)
            JW_INT(w, "spell_level", i->spell_level);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_effects(jw *w, session *s, const ent *e)
{
    jw_key(w, "effects");
    jw_open(w, '[');
    for (eff_id id = e->eff_first; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        id = f->next;
        const effect_def *d = db_effect(s->db, f->def);
        if (d->secret || ((f->state & EFS_ZONE) && !zone_still_affects(s, eff_get(&s->w, f->h.id))))
            continue;
        jw_open(w, '{');
        JW_INT(w, "id", f->h.id);
        write_def(w, s, "effect", f->def);
        JW_STR(w, "name", db_name(s->db, f->def));
        const cast_rec *k = cast_get(&s->w, f->cast);
        if (k != nullptr)
            write_def(w, s, "spell", k->spell); // what Dispel Magic and lost Concentration end
        if (f->state & EFS_PERMANENT)
            write_def(w, s, "origin", f->origin);
        if (f->source != e->h.id && f->source != 0)
            JW_INT(w, "source", f->source);
        if (f->stacks > 1)
            JW_INT(w, "stacks", f->stacks);
        if (f->expires != NEVER)
            JW_INT(w, "seconds_left", f->expires - s->w.hdr->time);
        if (f->state & EFS_OUTDONE)
            JW_BOOL(w, "outdone", true); // another casting of the same spell applies
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_magic(jw *w, session *s, ent *e)
{
    bool any = false;
    for (u32 lv = 1; lv <= 9; lv++)
        any |= slots_max(s, e, lv) > 0 || slots_left(s, e, lv) > 0; // magic may lend one a slot
    if (any) {
        jw_key(w, "spell_slots");
        jw_open(w, '[');
        for (u32 lv = 1; lv <= 9; lv++) {
            if (slots_max(s, e, lv) == 0 && slots_left(s, e, lv) <= 0)
                continue;
            jw_open(w, '{');
            JW_INT(w, "level", lv);
            JW_INT(w, "left", slots_left(s, e, lv));
            JW_INT(w, "maximum", slots_max(s, e, lv));
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
    if (pact_max(s, e) > 0) {
        jw_key(w, "pact_slots");
        jw_open(w, '{');
        JW_INT(w, "level", pact_level(s, e));
        JW_INT(w, "left", pact_max(s, e) - e->pact_used);
        JW_INT(w, "maximum", pact_max(s, e));
        jw_close(w, '}');
    }
    const u32 a = spell_ability_of(s, e, 0);
    if (a != NO_INDEX) {
        JW_INT(w, "spell_dc", e->dc_fixed != 0 ? e->dc_fixed : spell_dc_of(s, e, a));
        JW_INT(w, "spell_attack", e->atk_fixed != 0 ? e->atk_fixed : spell_attack_of(s, e, a));
    }
    jw_key(w, "spells");
    jw_open(w, '[');
    for (u32 row = e->spell_first; row != 0;) {
        const known_spell *k = row_at(&s->w, TB_KNOWN, row);
        row = k->next;
        jw_open(w, '{');
        write_def(w, s, "spell", k->spell);
        write_def(w, s, "class", k->cls);
        JW_INT(w, "level", db_spell(s->db, k->spell)->level);
        if (k->flags & (KN_PREPARED | KN_ALWAYS | KN_CANTRIP))
            JW_BOOL(w, "prepared", true);
        if (k->flags & KN_ALWAYS)
            JW_BOOL(w, "always", true);
        if (k->flags & KN_AT_WILL)
            JW_BOOL(w, "at_will", true);
        if (k->flags & KN_BOOK)
            JW_BOOL(w, "in_spellbook", true);
        if (k->ability != NO_INDEX)
            write_def(w, s, "ability", s->db->enum_def[K_ABILITY][k->ability]);
        jw_close(w, '}');
    }
    // Spells that features and items keep prepared
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->spells.n; i++) {
            const spell_grant *g = &d->spells.p[i];
            if (!grant_active(s, e, f, g))
                continue;
            const spell_access k = find_spell(s, e, g->spell);
            jw_open(w, '{');
            write_def(w, s, "spell", g->spell);
            write_def(w, s, "class", def);
            JW_INT(w, "level", db_spell(s->db, g->spell)->level);
            JW_BOOL(w, "prepared", true);
            JW_BOOL(w, "always", true);
            if (g->at_will)
                JW_BOOL(w, "at_will", true);
            if (g->pool != 0 || g->per != PER_NONE)
                JW_INT(w, "free_castings", imax(k.free_left, 0));
            if (k.ability != NO_INDEX)
                write_def(w, s, "ability", s->db->enum_def[K_ABILITY][k.ability]);
            jw_close(w, '}');
        }
    jw_close(w, ']');
}

// The numbers a player rolls with, including whatever effects add to them.
static status write_test(jw *w, session *s, test_ctx *t, const char *bonus, const char *edge, const char *dice)
{
    TRY(preview_test(s, t));
    JW_INT(w, bonus, t->bonus);
    if (test_edge(t) != 0)
        JW_INT(w, edge, test_edge(t));
    u32 n = 0;
    for (u32 i = 0; i < t->n_terms; i++)
        n += t->terms[i].dice != 0;
    if (n == 0)
        return DND_OK;
    jw_key(w, dice); // Bless and the like
    jw_open(w, '[');
    for (u32 i = 0; i < t->n_terms; i++) {
        if (t->terms[i].dice == 0)
            continue;
        jw_open(w, '{');
        write_def(w, s, "from", t->terms[i].def);
        JW_INT(w, "dice", t->terms[i].dice);
        JW_INT(w, "sides", t->terms[i].sides);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    return DND_OK;
}

static status write_tests(jw *w, session *s, ent *e)
{
    const dnd_content *db = s->db;
    jw_key(w, "abilities");
    jw_open(w, '{');
    for (u32 a = 0; a < db->by_kind[K_ABILITY].len; a++) {
        test_ctx t = {.kind = TEST_SAVE, .roller = e->h.id, .ability = (u8)a, .skill = NO_INDEX};
        (void)save_bonus(s, e, a, &t);
        jw_key(w, db_id(db, db->enum_def[K_ABILITY][a]));
        jw_open(w, '{');
        JW_INT(w, "score", ability_score(s, e, a));
        JW_INT(w, "modifier", ability_mod(s, e, a));
        TRY(write_test(w, s, &t, "save", "save_advantage", "save_dice"));
        jw_close(w, '}');
    }
    jw_close(w, '}');
    jw_key(w, "skills");
    jw_open(w, '{');
    for (u32 k = 0; k < db->by_kind[K_SKILL].len; k++) {
        const def_id d = db->enum_def[K_SKILL][k];
        const u8 ability = DB_GET(db, skill, d)->ability;
        test_ctx t = {.kind = TEST_CHECK, .roller = e->h.id, .ability = ability, .skill = (u8)k};
        (void)check_bonus(s, e, ability, k, 0, &t);
        jw_key(w, db_id(db, d));
        jw_open(w, '{');
        TRY(write_test(w, s, &t, "bonus", "advantage", "dice"));
        if (e->d.skill_prof & bit64(k))
            JW_BOOL(w, "proficient", true);
        if (e->d.skill_expert & bit64(k))
            JW_BOOL(w, "expertise", true);
        jw_close(w, '}');
    }
    jw_close(w, '}');
    jw_key(w, "initiative");
    jw_open(w, '{');
    test_ctx t = initiative_test(s, e);
    TRY(write_test(w, s, &t, "bonus", "advantage", "dice"));
    jw_close(w, '}');
    return DND_OK;
}

static status query_sheet(session *s, ent *e, jw *w)
{
    const dnd_content *db = s->db;
    jw_key(w, "sheet");
    jw_open(w, '{');
    entity_summary(w, s, e);
    write_def(w, s, "species", e->species);
    write_def(w, s, "background", e->background);
    static const char *const alignments[] = {"unaligned", "lawful_good", "neutral_good", "chaotic_good",
                                             "lawful_neutral", "neutral", "chaotic_neutral", "lawful_evil",
                                             "neutral_evil", "chaotic_evil"};
    if (e->alignment > 0 && e->alignment < countof(alignments))
        JW_STR(w, "alignment", alignments[e->alignment]);
    write_def(w, s, "creature_type", db->enum_def[K_CTYPE][type_of(s, e)]);
    JW_INT(w, "level", e->level);
    JW_INT(w, "proficiency_bonus", prof_bonus(s, e));
    JW_INT(w, "xp", e->xp);
    if (e->pc && next_level_xp(s, e) > 0)
        JW_INT(w, "xp_for_next_level", next_level_xp(s, e));
    JW_INT(w, "money_cp", e->money);
    JW_BOOL(w, "inspired", e->inspired);
    if (e->d.exhaustion > 0)
        JW_INT(w, "exhaustion", e->d.exhaustion);
    jw_key(w, "classes");
    jw_open(w, '[');
    for (u32 i = 0; i < e->n_cls; i++) {
        jw_open(w, '{');
        write_def(w, s, "class", e->cls[i].cls);
        write_def(w, s, "subclass", e->cls[i].sub);
        JW_INT(w, "level", e->cls[i].level);
        JW_INT(w, "hit_die", DB_GET(db, class, e->cls[i].cls)->hit_die);
        JW_INT(w, "hit_dice_left", e->cls[i].level - e->cls[i].hd_used);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    dnd_term terms[MAX_TERMS];
    u32 n = 0;
    (void)armor_class(s, e, terms, &n);
    jw_key(w, "ac_terms");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        jw_open(w, '{');
        JW_STR(w, "from", terms[i].def != 0 ? db_id(db, terms[i].def) : terms[i].label);
        JW_INT(w, "value", terms[i].value);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    TRY(write_tests(w, s, e));
    JW_INT(w, "passive_perception", passive_score(s, e, db_index(db, db->wk.perception)));
    jw_key(w, "speeds");
    jw_open(w, '{');
    for (u32 m = 0; m < MM_COUNT; m++) {
        const i32 v = speed_of(s, e, (enum move_mode)m);
        if (v > 0 || m == MM_WALK)
            JW_INT(w, MODES[m], v);
    }
    jw_close(w, '}');
    static const struct {
        stat_id stat;
        const char *name;
    } senses[] = {{ST_DARKVISION, "darkvision"}, {ST_BLINDSIGHT, "blindsight"},
                  {ST_TREMORSENSE, "tremorsense"}, {ST_TRUESIGHT, "truesight"}, {ST_TELEPATHY, "telepathy"}};
    jw_key(w, "senses");
    jw_open(w, '{');
    for (u32 i = 0; i < countof(senses); i++) {
        const i32 v = sense_range(s, e, senses[i].stat);
        if (v > 0)
            JW_INT(w, senses[i].name, v);
    }
    jw_close(w, '}');
    ids_of_mask(w, s, "languages", db->enum_def[K_LANGUAGE], e->d.languages);
    ids_of_mask(w, s, "resistances", db->enum_def[K_DAMAGE], damage_mask(s, e, ST_RESIST, nullptr));
    ids_of_mask(w, s, "immunities", db->enum_def[K_DAMAGE], damage_mask(s, e, ST_IMMUNE, nullptr));
    ids_of_mask(w, s, "vulnerabilities", db->enum_def[K_DAMAGE], damage_mask(s, e, ST_VULNERABLE, nullptr));
    if (e->kind == ENT_CREATURE)
        ids_of_mask(w, s, "condition_immunities", db->conditions, e->d.cond_immune);
    jw_key(w, "resources");
    jw_open(w, '[');
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        for (u32 i = 0; i < d->resources.n; i++) {
            jw_open(w, '{');
            write_def(w, s, "resource", d->resources.p[i]);
            JW_INT(w, "left", resource_left(s, e, d->resources.p[i]));
            JW_INT(w, "maximum", resource_max(s, e, d->resources.p[i]));
            jw_close(w, '}');
        }
    jw_close(w, ']');
    write_magic(w, s, e);
    write_effects(w, s, e);
    write_items(w, s, e);
    if (spent_ammunition(s, e->h.id) > 0)
        JW_INT(w, "spent_ammunition", spent_ammunition(s, e->h.id));
    JW_INT(w, "carried_lb", carried_weight(s, e) / 100);
    JW_INT(w, "capacity_lb", carry_capacity(s, e));
    jw_close(w, '}');
    return DND_OK;
}

// --- what can this creature do? --------------------------------------------------------------------------------------
// Spells that items at hand cast: scrolls, wands, stored spells.
static void write_item_spells(jw *w, session *s, ent *e)
{
    jw_key(w, "item_spells");
    jw_open(w, '[');
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&s->w, id);
        const item_def *d = db_item(s->db, i->def);
        id = i->next;
        if (i->spell != 0) {
            jw_open(w, '{');
            JW_INT(w, "item", i->h.id);
            write_def(w, s, "spell", i->spell);
            JW_INT(w, "level", i->spell_level);
            jw_close(w, '}');
        }
        for (u32 k = 0; k < d->casts.n && item_works(s, i); k++) {
            const item_cast *q = &d->casts.p[k];
            const i32 base = imax(q->level, db_spell(s->db, q->spell)->level);
            jw_open(w, '{');
            JW_INT(w, "item", i->h.id);
            write_def(w, s, "spell", q->spell);
            JW_INT(w, "level", base);
            if (q->max_level > base)
                JW_INT(w, "level_maximum", q->max_level);
            if (q->charges > 0)
                JW_INT(w, "charges", q->charges);
            if (q->per != PER_NONE)
                JW_INT(w, "uses_left", imax(q->uses - uses_spent(s, 0, i->h.id, q->spell), 0));
            jw_close(w, '}');
        }
    }
    jw_close(w, ']');
}

static void write_missing_target(jw *w, session *s, ent *e, const action_src *src, def_id spell)
{
    const action_def *a = spell != 0 ? &db_spell(s->db, spell)->act : aimed_as(s, db_action(s->db, src->action));
    ent_id one;
    if (a->triggers.n == 0 && aims_at_creatures(a) && !a->tgt.optional &&
        possible_targets(s, e, src, spell, &one, 1) == 0)
        JW_BOOL(w, "no_target", true); // nobody around it could be aimed at
}

// {"op": "targets", "actor": 1, "action": "knight.greatsword"} or "spell": "hold_person"
static status query_targets(session *s, ent *e, const json *req, jw *w)
{
    const strpool *names = &s->db->strings;
    const def_id spell = db_lookup(s->db, K_SPELL, str_find(names, json_str(req, "spell")));
    const def_id action = db_lookup(s->db, K_ACTION, str_find(names, json_str(req, "action")));
    const item_id thing = (item_id)json_int(req, "item", 0);
    action_src src[256] = {{.item = thing}}, *found = src;
    if (spell == 0) {
        found = nullptr;
        const u32 n = list_actions(s, e, src, countof(src));
        for (u32 i = 0; i < n && action != 0; i++)
            if (src[i].action == action && (thing == 0 || src[i].item == thing))
                found = &src[i];
        if (found == nullptr)
            return refuse(s, DND_E_REQUIREMENT, "action_not_available", action, e->h.id, 0);
    }
    ent_id list[256];
    const u32 n = umin(possible_targets(s, e, found, spell, list, countof(list)), countof(list));
    jw_key(w, "targets");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++)
        jw_int(w, list[i]);
    jw_close(w, ']');
    return DND_OK;
}

static status query_actions(session *s, ent *e, jw *w)
{
    action_src src[128];
    const u32 n = list_actions(s, e, src, countof(src));
    jw_key(w, "actions");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        const action_def *a = db_action(s->db, src[i].action);
        if (a->flags & (AF_HIDDEN | AF_MULTI))
            continue;
        jw_open(w, '{');
        write_def(w, s, "action", src[i].action);
        JW_STR(w, "name", db_name(s->db, src[i].action));
        JW_STR(w, "cost", COSTS[a->cost]);
        if (a->triggers.n > 0)
            JW_BOOL(w, "triggered", true);
        if (src[i].item != 0)
            JW_INT(w, "item", src[i].item);
        if (src[i].object != 0)
            JW_INT(w, "object", src[i].object);
        const status st = action_ready(s, e, &src[i]);
        JW_BOOL(w, "available", st == DND_OK && a->triggers.n == 0);
        if (st != DND_OK)
            JW_STR(w, "reason", s->err_key);
        const def_id key = usage_key(s, src[i].action);
        const enum usage_per per = db_action(s->db, key)->per;
        const item_id counter = usage_item(s, src[i].action, src[i].item);
        const ent_id holder = src[i].object != 0 ? src[i].object : e->h.id;
        if (per == PER_COOLDOWN) {
            const i64 wait = ready_at(s, holder, counter, key) - s->w.hdr->time;
            if (wait > 0)
                JW_INT(w, "ready_in", wait);
        } else if (per != PER_NONE && per != PER_TURN) {
            const i32 max = action_uses_max(s, e, src[i].action, src[i].via);
            JW_INT(w, "uses_left", imax(max - uses_spent(s, holder, counter, key), 0));
            JW_INT(w, "uses_maximum", max);
        }
        const action_def *aim = aimed_as(s, a);
        write_target_spec(w, aim);
        if (aim->range.code.at != 0) // as far as this very creature can jump
            JW_INT(w, "range", num_now(s, e->h.id, src[i].via, aim->range));
        write_missing_target(w, s, e, &src[i], 0);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    write_item_spells(w, s, e);
    def_id spells[256];
    const u32 k = list_spells(s, e, spells, countof(spells));
    jw_key(w, "spells");
    jw_open(w, '[');
    for (u32 i = 0; i < k; i++) {
        const spell_def *sp = db_spell(s->db, spells[i]);
        const spell_access a = find_spell(s, e, spells[i]);
        jw_open(w, '{');
        write_def(w, s, "spell", spells[i]);
        JW_STR(w, "name", db_name(s->db, spells[i]));
        JW_INT(w, "level", sp->level);
        JW_STR(w, "cost", COSTS[sp->act.cost]);
        if (sp->act.triggers.n > 0)
            JW_BOOL(w, "triggered", true);
        if (a.ritual)
            JW_BOOL(w, "ritual", true);
        if (sp->dur.concentration)
            JW_BOOL(w, "concentration", true);
        JW_BOOL(w, "available", sp->act.triggers.n == 0 && spell_available(s, e, spells[i]));
        write_target_spec(w, &sp->act);
        write_missing_target(w, s, e, nullptr, spells[i]);
        jw_close(w, '}');
    }
    jw_close(w, ']');
    const turn_state *t = &e->turn;
    jw_key(w, "economy");
    jw_open(w, '{');
    JW_BOOL(w, "my_turn", is_turn_of(s, e->h.id));
    JW_BOOL(w, "action", !t->action_used || t->extra_any > 0 || t->extra_surge > 0 || t->extra_haste);
    JW_BOOL(w, "bonus_action", !t->bonus_used);
    JW_BOOL(w, "reaction", !t->reaction_used);
    JW_INT(w, "attacks_left", t->attack_open ? t->attacks_left : 0);
    JW_INT(w, "movement_left", movement_left(s, e, e->flying ? MM_FLY : MM_WALK));
    if (e->monster != 0 && db_monster(s->db, e->monster)->legendary > 0)
        JW_INT(w, "legendary_actions", e->legendary_left);
    jw_close(w, '}');
    return DND_OK;
}

// Preview of a weapon attack: total bonus and damage dice, for menus.
static status query_attacks(session *s, ent *e, jw *w)
{
    jw_key(w, "attacks");
    jw_open(w, '[');
    for (item_id id = e->item_first;; id = item_get(&s->w, id)->next) {
        const item *i = item_get(&s->w, id);
        def_id def = 0;
        const item_def *d = i != nullptr ? weapon_of(s, i, &def) : nullptr;
        if (d == nullptr || d->cat == ITEM_WEAPON || i->slot == SLOT_MAIN) {
            ent *dummy = e; // measured against the attacker itself: only the static numbers matter
            atk_ctx *a = arena_new(&s->tmp, atk_ctx);
            const attack_req r = {.attacker = e->h.id, .target = dummy->h.id, .item = id};
            if (a == nullptr)
                return DND_E_NOMEM;
            if (attack_prepare(s, &r, a) == DND_OK) {
                jw_open(w, '{');
                if (id != 0) {
                    JW_INT(w, "item", id);
                    write_def(w, s, "weapon", i->def);
                    JW_BOOL(w, "wielded", i->slot != SLOT_NONE);
                } else {
                    JW_STR(w, "weapon", "unarmed_strike");
                }
                JW_INT(w, "bonus", a->test.bonus);
                i32 n = 0, sides = 0, flat = 0;
                for (u32 k = 0; k < a->dmg.n; k++) {
                    n += dice_n(a->dmg.t[k].dice);
                    sides = imax(sides, dice_sides(a->dmg.t[k].dice));
                    flat += dice_bonus(a->dmg.t[k].dice);
                }
                JW_INT(w, "dice", n);
                JW_INT(w, "sides", sides);
                JW_INT(w, "flat", flat);
                write_def(w, s, "damage_type", s->db->enum_def[K_DAMAGE][a->dmg_type & 63]);
                JW_INT(w, "reach", a->reach);
                if (a->range > 0) {
                    JW_INT(w, "range", a->range);
                    JW_INT(w, "long_range", a->range_long);
                    if (d != nullptr && (d->wprops & WP_THROWN))
                        JW_BOOL(w, "thrown", true); // it is out of one's hands afterwards
                }
                jw_close(w, '}');
            }
        }
        if (id == 0 || i == nullptr)
            break;
        if (i->next == 0) { // finish with the Unarmed Strike everybody has
            id = 0;
            atk_ctx *a = arena_new(&s->tmp, atk_ctx);
            const attack_req r = {.attacker = e->h.id, .target = e->h.id};
            if (a != nullptr && attack_prepare(s, &r, a) == DND_OK) {
                jw_open(w, '{');
                JW_STR(w, "weapon", "unarmed_strike");
                JW_INT(w, "bonus", a->test.bonus);
                JW_INT(w, "flat", dice_bonus(a->dmg.t[0].dice) + a->ability_mod);
                JW_INT(w, "reach", a->reach);
                jw_close(w, '}');
            }
            break;
        }
    }
    jw_close(w, ']');
    return DND_OK;
}

// --- movement previews -----------------------------------------------------------------------------------------------
static enum move_mode mode_param(const json *req)
{
    const sv m = json_str(req, "mode");
    for (u32 i = 0; i < MM_COUNT; i++)
        if (sv_is(m, MODES[i]))
            return (enum move_mode)i;
    return MM_ANY;
}

static status query_path(session *s, ent *e, const json *req, jw *w)
{
    dnd_point to;
    goal g = {.within = (i32)json_int(req, "within", 0)};
    if (json_get(req, "target") != nullptr) {
        ent *t = E(s, (ent_id)json_int(req, "target", 0));
        if (t == nullptr)
            return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, 0, 0);
        g = (goal){.at = t->pos, .within = imax(g.within, 5), .n = space_of(s, t)};
    } else {
        const json *place = json_get(req, "to");
        if (place == nullptr || !point_param(place, &to))
            return refuse(s, DND_E_ARG, "bad_point", 0, 0, 0);
        fill_level(s, e, true, &to);
        g.at = (point){.x = to.x, .y = to.y, .z = to.z, .map = to.map != 0 ? to.map : e->pos.map};
    }
    point path[256];
    u32 n = 0;
    i32 cost = 0;
    enum move_mode m = mode_param(req);
    TRY(find_path(s, e, g, &m, -1, path, countof(path), &n, &cost));
    JW_BOOL(w, "found", n > 0);
    JW_STR(w, "mode", MODES[m]);
    JW_INT(w, "cost", cost);
    JW_INT(w, "movement_left", movement_left(s, e, m));
    jw_key(w, "path");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        jw_open(w, '[');
        jw_int(w, path[i].x);
        jw_int(w, path[i].y);
        jw_int(w, path[i].z);
        jw_close(w, ']');
    }
    jw_close(w, ']');
    return DND_OK;
}

static i32 reach_cost(const reach_map *r, i32 x, i32 y)
{
    const bool inside = r->cost != nullptr && x >= r->x0 && x < r->x0 + r->wide && y >= r->y0 && y < r->y0 + r->deep;
    return inside ? r->cost[(y - r->y0) * r->wide + (x - r->x0)] : -1;
}

static status query_reachable(session *s, ent *e, const json *req, jw *w)
{
    // Every cell the creature can end its move in, with the movement it costs.
    if (e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE)
        return refuse(s, DND_E_STATE, "not_on_a_map", 0, e->h.id, 0);
    const enum move_mode wish = mode_param(req), first = way_to(s, e, e->pos, wish);
    const bool counts = s->w.hdr->combat.active && e->in_combat;
    reach_map by[2] = {}; // on foot and, for those who may choose and can, by air
    status st = DND_OK;
    for (u32 i = 0; i < 2 && st == DND_OK; i++) {
        const enum move_mode m = i == 0 ? first : MM_FLY;
        const enum move_mode pays = m == MM_SWIM && speed_of(s, e, m) == 0 ? MM_WALK : m;
        if (i == 0 || (wish == MM_ANY && first == MM_WALK && speed_of(s, e, MM_FLY) > 0))
            st = survey_reach(s, e, m,
                              (i32)json_int(req, "budget", counts ? movement_left(s, e, pays) : speed_of(s, e, pays)),
                              &by[i]);
    }
    jw_key(w, "cells");
    jw_open(w, '[');
    const map_rec *map = map_info(&s->w, e->pos.map);
    for (i32 y = 0; y < map->h && st == DND_OK; y++)
        for (i32 x = 0; x < map->w; x++) {
            const i32 a = reach_cost(&by[0], x, y), b = reach_cost(&by[1], x, y);
            const i32 cost = a < 0 ? b : b < 0 ? a : imin(a, b);
            if (cost < 0 || (x == e->pos.x && y == e->pos.y))
                continue;
            jw_open(w, '[');
            jw_int(w, x);
            jw_int(w, y);
            jw_int(w, cost);
            jw_close(w, ']');
        }
    jw_close(w, ']');
    reach_free(s, &by[0]);
    reach_free(s, &by[1]);
    return st;
}

static status query_map(session *s, const json *req, jw *w)
{
    const u8 id = (u8)json_int(req, "map", 1);
    if (id == 0 || id >= MAX_MAPS || !s->w.hdr->maps[id].used)
        return refuse(s, DND_E_NOT_FOUND, "no_such_map", 0, 0, id);
    static const char *const grids[GRID_COUNT] = {"square", "hex", "hex_flat", "free"};
    const map_rec *m = &s->w.hdr->maps[id];
    JW_STR(w, "grid", grids[m->grid]);
    JW_INT(w, "width", m->w);
    JW_INT(w, "height", m->h);
    jw_key(w, "terrain_names");
    jw_open(w, '[');
    for (u32 i = 0; i < s->db->by_kind[K_TERRAIN].len; i++)
        jw_cstr(w, db_id(s->db, s->db->enum_def[K_TERRAIN][i]));
    jw_close(w, ']');
    static const char *const keys[] = {"terrain", "elevation", "light"};
    for (u32 k = 0; k < countof(keys); k++) {
        if (k == 2 && json_int(req, "light", 0) == 0)
            break; // computing light for every cell is comparatively slow
        jw_key(w, keys[k]);
        jw_open(w, '[');
        for (i32 y = 0; y < m->h; y++)
            for (i32 x = 0; x < m->w; x++) {
                const cell *c = map_cell(&s->w, id, x, y);
                const point p = {.x = (i16)x, .y = (i16)y, .z = c->height, .map = id};
                jw_int(w, k == 0 ? c->terrain : k == 1 ? c->height : light_at(s, p));
            }
        jw_close(w, ']');
    }
    return DND_OK;
}

// --- encounters ------------------------------------------------------------------------------------------------------
static status query_encounter(session *s, const json *req, jw *w)
{
    // XP Budget per Character: low, moderate, high by level.
    static const i32 budget[21][3] = {
        {0, 0, 0}, {50, 75, 100}, {100, 150, 200}, {150, 225, 400}, {250, 375, 500}, {500, 750, 1'100},
        {600, 1'000, 1'400}, {750, 1'300, 1'700}, {1'000, 1'700, 2'100}, {1'300, 2'000, 2'600},
        {1'600, 2'300, 3'100}, {1'900, 2'900, 4'100}, {2'200, 3'700, 4'700}, {2'600, 4'200, 5'400},
        {2'900, 4'900, 6'200}, {3'300, 5'400, 7'800}, {3'800, 6'100, 9'800}, {4'500, 7'200, 11'700},
        {5'000, 8'700, 14'200}, {5'500, 10'700, 17'200}, {6'400, 13'200, 22'000}};
    i32 total[3] = {}, xp = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (e->pc && !e->dead && e->monster == 0)
            for (u32 i = 0; i < 3; i++)
                total[i] += budget[iclamp(e->level, 1, 20)][i];
        else if (e->monster != 0 && !e->dead && e->summoner == 0 && e->kind == ENT_CREATURE) {
            const monster_def *m = db_monster(s->db, e->monster);
            const bool lair = map_info(&s->w, e->pos.map)->lair;
            xp += lair && m->xp_lair > 0 ? m->xp_lair : m->xp;
        }
    }
    (void)req;
    JW_INT(w, "xp", xp);
    JW_INT(w, "low", total[0]);
    JW_INT(w, "moderate", total[1]);
    JW_INT(w, "high", total[2]);
    // The rules stop at "high"; what exceeds even that budget gets a name of its own.
    JW_STR(w, "difficulty", xp <= total[0]   ? "low"
                            : xp <= total[1] ? "moderate"
                            : xp <= total[2] ? "high"
                                             : "beyond_high");
    return DND_OK;
}

// --- saved games as text ---------------------------------------------------------------------------------------------
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static status query_save(session *s, jw *w)
{
    size_t n = 0;
    TRY(dnd_save(s, nullptr, 0, &n));
    u8 *buf = mem_realloc(&s->alloc, nullptr, 0, n);
    char *text = mem_realloc(&s->alloc, nullptr, 0, (n + 2) / 3 * 4);
    status st = buf == nullptr || text == nullptr ? DND_E_NOMEM : dnd_save(s, buf, n, &n);
    if (st == DND_OK) {
        u32 k = 0;
        for (size_t i = 0; i < n; i += 3) {
            const u32 v = (u32)buf[i] << 16 | (i + 1 < n ? (u32)buf[i + 1] << 8 : 0) | (i + 2 < n ? buf[i + 2] : 0);
            text[k++] = B64[v >> 18];
            text[k++] = B64[v >> 12 & 63];
            text[k++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
            text[k++] = i + 2 < n ? B64[v & 63] : '=';
        }
        jw_key(w, "data");
        jw_str(w, (sv){text, k});
    }
    mem_free(&s->alloc, buf, n);
    mem_free(&s->alloc, text, (n + 2) / 3 * 4);
    return st;
}

static status query_load(session *s, const json *req)
{
    const sv t = json_str(req, "data");
    u8 *buf = t.n > 0 ? mem_realloc(&s->alloc, nullptr, 0, t.n) : nullptr;
    if (buf == nullptr)
        return refuse(s, DND_E_ARG, "missing_data", 0, 0, 0);
    usize n = 0;
    u32 acc = 0, bits = 0;
    for (u32 i = 0; i < t.n && t.p[i] != '='; i++) {
        u32 v = 0;
        while (v < 64 && B64[v] != t.p[i])
            v++;
        if (v == 64)
            break;
        acc = acc << 6 | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            buf[n++] = (u8)(acc >> bits);
        }
    }
    const status st = dnd_load(s, buf, n);
    mem_free(&s->alloc, buf, t.n);
    return st == DND_OK ? st
        : refuse(s, st, st == DND_E_VERSION ? "saved_with_other_content" : "not_a_saved_game", 0, 0, 0);
}

// --- dispatch --------------------------------------------------------------------------------------------------------
static status answer_query(session *s, const json *req, sv op, jw *w)
{
    if (sv_is(op, "state"))
        return query_state(s, w);
    if (sv_is(op, "map_info"))
        return query_map(s, req, w);
    if (sv_is(op, "definition"))
        return query_definition(s, req, w);
    if (sv_is(op, "definitions"))
        return query_definitions(s, req, w);
    if (sv_is(op, "schema"))
        return query_schema(s, w);
    if (sv_is(op, "encounter"))
        return query_encounter(s, req, w);
    if (sv_is(op, "save_game"))
        return query_save(s, w);
    if (sv_is(op, "version")) {
        JW_STR(w, "version", dnd_version());
        return DND_OK;
    }
    if (sv_is(op, "hash")) {
        const u64 h = dnd_state_hash(s);
        char hex[16];
        for (u32 i = 0; i < 16; i++)
            hex[i] = "0123456789abcdef"[h >> (60 - 4 * i) & 15];
        jw_key(w, "hash");
        jw_str(w, (sv){hex, 16});
        return DND_OK;
    }
    ent *e = E(s, (ent_id)json_int(req, "actor", 0));
    static const char *const per_creature[] = {"sheet", "actions", "attacks", "path", "reachable", "targets",
                                               "distance", "can_see"};
    bool known = false;
    for (u32 i = 0; i < countof(per_creature); i++)
        known |= sv_is(op, per_creature[i]);
    if (!known)
        return refuse(s, DND_E_ARG, "unknown_op", 0, 0, 0);
    if (e == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, (ent_id)json_int(req, "actor", 0), 0);
    if (sv_is(op, "sheet"))
        return query_sheet(s, e, w);
    if (sv_is(op, "actions"))
        return query_actions(s, e, w);
    if (sv_is(op, "attacks"))
        return query_attacks(s, e, w);
    if (sv_is(op, "path"))
        return query_path(s, e, req, w);
    if (sv_is(op, "reachable"))
        return query_reachable(s, e, req, w);
    if (sv_is(op, "targets"))
        return query_targets(s, e, req, w);
    ent *t = E(s, (ent_id)json_int(req, "target", 0));
    if (t == nullptr)
        return refuse(s, DND_E_NOT_FOUND, "no_such_creature", 0, (ent_id)json_int(req, "target", 0), 0);
    if (sv_is(op, "distance"))
        JW_INT(w, "feet", distance_ft(s, e, t));
    else
        JW_BOOL(w, "visible", can_see(s, e, t));
    return DND_OK;
}

// Questions change nothing, not even the dice: some numbers in content are rolled when they are worked out.
status run_query(session *s, const json *req, sv op, jw *w)
{
    if (sv_is(op, "load_game"))
        return query_load(s, req);
    const world_hdr *h = s->w.hdr;
    const rng dice = h->dice;
    const u32 forced_n = h->forced_n;
    u8 forced[MAX_FORCED];
    memcpy(forced, h->forced, sizeof forced);
    refuel(s);
    s->err_key = nullptr;
    s->err_line = 0;
    status st = answer_query(s, req, op, w);
    if (st == DND_OK && s->broken)
        st = DND_E_SCRIPT;
    s->broken = false;
    s->w.hdr->dice = dice;
    s->w.hdr->forced_n = forced_n;
    memcpy(s->w.hdr->forced, forced, sizeof forced);
    return st;
}
