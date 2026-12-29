// Plays random games: any class against any monster, random legal (and illegal) commands, random
// answers, on squares, on hexagons and without a grid. Looks for crashes, broken invariants, refused
// commands that changed something, saves that don't round-trip and replays that don't repeat themselves.
//
//   soak [--games N] [--seed S] [--steps N] [--log] [--stats] [--monster ID] [--class ID] [--item ID]
//        [--grid 0|1|2|3] [--bg3_house]
#include "engine/session.h"

// The engine's point and the public one have the same layout.
static dnd_point pub(point p) { return (dnd_point){p.x, p.y, p.z, p.map, p.corner}; }

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    u64 seed;
    int games, steps, grid;
    bool log, stats, bg3_house;
    const char *monster, *class, *item;
} opt = {.seed = 1, .games = 20, .steps = 400, .grid = -1};

typedef struct player {
    u64 rng;
    session *s;
    bool defer;       // answer through dnd_answer() instead of inline
    u32 decisions;
    i32 scale;        // cells to where a square of 5 feet would be
} player;

static u32 rnd(player *p, u32 n) // 0 .. n-1, independent of the engine's dice
{
    p->rng ^= p->rng << 13;
    p->rng ^= p->rng >> 7;
    p->rng ^= p->rng << 17;
    return n > 0 ? (u32)((p->rng >> 11) % n) : 0;
}
static bool chance(player *p, u32 percent) { return rnd(p, 100) < percent; }

[[noreturn]] static void broken(const char *what, const char *detail)
{
    fprintf(stderr, "BROKEN: %s: %s\n", what, detail);
    abort();
}

// What became of the commands, for --stats.
static struct {
    char key[96];
    u64 n;
} tally[4096];
static void count(const char *kind, const char *key)
{
    char k[96];
    snprintf(k, sizeof k, "%s %s", kind, key);
    for (u32 i = 0; i < countof(tally); i++) {
        if (tally[i].n == 0)
            memcpy(tally[i].key, k, sizeof k);
        if (strcmp(tally[i].key, k) == 0) {
            tally[i].n++;
            return;
        }
    }
}

// --- answers ---------------------------------------------------------------------------------------------------------
static u32 answer(player *p, const dnd_decision *d, i64 *v, u32 cap)
{
    u32 n = 0;
    p->decisions++;
    switch (d->kind) {
    case DND_DECIDE_CONFIRM: v[n++] = rnd(p, 2); break;
    case DND_DECIDE_NUMBER: v[n++] = d->min + (i64)rnd(p, (u32)(d->max - d->min + 1)); break;
    case DND_DECIDE_DICE:
        for (i32 i = 0; i < d->min && n < cap; i++)
            v[n++] = 1 + rnd(p, (u32)d->max);
        break;
    case DND_DECIDE_DIRECTION:
        v[n++] = (i64)rnd(p, 3) - 1;
        v[n++] = v[0] == 0 ? (chance(p, 50) ? 1 : -1) : (i64)rnd(p, 3) - 1;
        break;
    case DND_DECIDE_POINT: {
        const i32 r = imin(d->range, 60) / 5;
        for (u32 tries = 0; tries < 24; tries++) {
            // Aim at somebody most of the time.
            const ent *near = nullptr;
            FOR_ROWS(&p->s->w, TB_ENT, ent, e)
                if (e->pos.map == d->origin.map && (near == nullptr || chance(p, 40)))
                    near = e;
            const bool aim = near != nullptr && chance(p, 60);
            v[0] = aim ? near->pos.x + (i64)rnd(p, 3) - 1 : d->origin.x + (i64)rnd(p, (u32)(2 * r + 1)) - r;
            v[1] = aim ? near->pos.y + (i64)rnd(p, 3) - 1 : d->origin.y + (i64)rnd(p, (u32)(2 * r + 1)) - r;
            v[2] = aim ? near->pos.z : d->origin.z + (chance(p, 10) ? (i64)rnd(p, 4) : 0);
            n = chance(p, 20) ? 2 : 3;
            if (answer_fits(p->s, d, v, n))
                return n;
        }
        v[0] = d->origin.x;
        v[1] = d->origin.y;
        v[2] = d->origin.z;
        return 3;
    }
    case DND_DECIDE_OPTION:
    case DND_DECIDE_ENTITIES: {
        const u32 have = d->option_count;
        const u32 lo = (u32)imax(d->min, 0), hi = d->repeat ? (u32)d->max : umin((u32)d->max, have);
        const u32 want = umin(lo + rnd(p, (hi > lo ? hi - lo : 0) + 1), cap);
        u32 idx[256];
        for (u32 i = 0; i < have && i < 256; i++)
            idx[i] = i;
        for (u32 i = 0; i < want && have > 0; i++) {
            u32 k = rnd(p, have);
            if (!d->repeat) {
                k = i + rnd(p, umin(have, 256) - i);
                const u32 t = idx[i];
                idx[i] = idx[k];
                idx[k] = t;
                k = idx[i];
            }
            v[n++] = d->kind == DND_DECIDE_OPTION ? (i64)k : (i64)d->options[k].entity;
        }
        break;
    }
    default: broken("unknown decision", d->prompt);
    }
    return n;
}

static dnd_status decide(void *user, const dnd_decision *d, i64 *values, u32 cap, u32 *count)
{
    player *p = user;
    if (p->defer)
        return DND_PENDING;
    *count = answer(p, d, values, cap);
    return DND_OK;
}

// --- invariants ------------------------------------------------------------------------------------------------------
static void check_world(session *s, const char *after)
{
    const world *w = &s->w;
    if (world_fault(w, s->db) != nullptr)
        broken(world_fault(w, s->db), after);
    u32 owned = 0, attached = 0;
    FOR_ROWS(w, TB_ENT, ent, e) {
        if (e->hp < 0 || e->temp_hp < 0)
            broken("negative hit points", after);
        if (e->hp > max_hp(s, e) && !e->dead)
            broken("more hit points than the maximum", after);
        if (e->dead && e->hp != 0)
            broken("dead with hit points", after);
        if (e->kind == ENT_CREATURE && !e->dead && e->hp == 0 && !e->pc && e->monster != 0 &&
            eff_find(s, e, s->db->wk.dying, 0) != 0)
            broken("monster makes death saves", after);
        eff_id prev = 0;
        for (eff_id id = e->eff_first; id != 0;) {
            const effect *f = eff_get(w, id);
            if (f == nullptr || f->owner != e->h.id || f->prev != prev)
                broken("effect list", after);
            if (f->state & EFS_ENDING)
                broken("effect left half ended", after);
            prev = id;
            id = f->next;
            owned++;
        }
        if (prev != e->eff_last)
            broken("effect list tail", after);
        for (item_id id = e->item_first; id != 0;) {
            const item *i = item_get(w, id);
            if (i == nullptr || i->owner != e->h.id || i->qty <= 0)
                broken("item list", after);
            id = i->next;
        }
        if (e->concentration != 0 && cast_get(w, e->concentration) == nullptr)
            broken("concentrating on nothing", after);
        if (e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE && map_cell(w, e->pos.map, e->pos.x, e->pos.y) == nullptr)
            broken("off the map", after);
        if ((e->carrier != 0 && ent_get(w, e->carrier) == nullptr) ||
            (e->rider != 0 && ent_get(w, e->rider) == nullptr) ||
            (e->mount != 0 && ent_get(w, e->mount) == nullptr))
            broken("stale companion", after);
    }
    FOR_ROWS(w, TB_EFFECT, effect, f) {
        attached++;
        if (ent_get(w, f->owner) == nullptr)
            broken("orphaned effect", after);
        if (f->cast != 0 && cast_get(w, f->cast) == nullptr)
            broken("effect of a finished spell", db_id(s->db, f->def));
    }
    if (owned != attached)
        broken("effects outside of lists", after);
    FOR_ROWS(w, TB_CAST, cast_rec, k) {
        u32 refs = 0;
        FOR_ROWS(w, TB_EFFECT, effect, f)
            refs += f->cast == k->h.id;
        FOR_ROWS(w, TB_ZONE, zone, z)
            refs += z->cast == k->h.id;
        FOR_ROWS(w, TB_ENT, ent, e)
            refs += e->summon_cast == k->h.id;
        if (refs != k->refs)
            broken("spell reference count", db_id(s->db, k->spell != 0 ? k->spell : k->action));
    }
    const combat_state *c = &w->hdr->combat;
    if (c->active && c->n > 0 && c->current >= c->n)
        broken("nobody's turn", after);
    for (u32 i = 0; c->active && i < c->n; i++)
        for (u32 k = i + 1; k < c->n; k++)
            if (c->order[i] == c->order[k] && !c->extra[i] && !c->extra[k])
                broken("two places in the turn order", after);
}

// --- commands --------------------------------------------------------------------------------------------------------
static void say(const session *s, const dnd_command *c, const char *result)
{
    if (!opt.log)
        return;
    static const char *const names[] = {"",
#define X(n, t) t,
        DND_COMMAND_LIST(X)
#undef X
    };
    fprintf(stderr, "%s actor=%u target=%u def=%s item=%u a=%d at=%d,%d,%d -> %s\n", names[c->type],
            c->actor & ID_INDEX_MASK, c->target & ID_INDEX_MASK, c->def != 0 ? db_id(s->db, c->def) : "-",
            c->item & ID_INDEX_MASK, c->a, c->point.x, c->point.y, c->point.z, result);
}

static dnd_status run(player *p, const dnd_command *c)
{
    session *s = p->s;
    char what[128];
    snprintf(what, sizeof what, "%u %s", c->type, c->def != 0 ? db_id(s->db, c->def) : "");
    say(s, c, "...");
    const u64 before = dnd_state_hash(s);
    p->defer = chance(p, 15);
    dnd_status st = dnd_submit(s, c);
    for (u32 i = 0; st == DND_PENDING; i++) {
        if (i > 2'000)
            broken("endless questions", dnd_pending(s)->prompt);
        if (i > 0 && chance(p, 1)) {
            st = dnd_cancel(s);
            if (dnd_state_hash(s) != before)
                broken("cancelling changed something", what);
            say(s, c, "cancelled");
            return st;
        }
        i64 v[256];
        const u32 n = answer(p, dnd_pending(s), v, countof(v));
        p->defer = chance(p, 50);
        st = dnd_answer(s, v, n);
        if (st < 0 && dnd_pending(s) != nullptr) // the answer didn't fit: ask again
            st = DND_PENDING;
    }
    p->defer = false;
    if (st < 0 && dnd_state_hash(s) != before)
        broken("a refused command changed something", what);
    if (st == DND_E_SCRIPT) {
        const dnd_error e = dnd_last_error(s);
        fprintf(stderr, "SCRIPT %s: %s (%s:%u) after %s\n", dnd_status_name(st), e.reason, e.file != nullptr ? e.file
                : "?",
                e.line, what);
        exit(3);
    }
    say(s, c, st < 0 ? dnd_last_error(s).reason : "ok");
    if (opt.stats) {
        count(st < 0 ? "refused" : "done", dnd_status_name(st));
        if (st < 0)
            count("reason", dnd_last_error(s).reason);
        else if (c->def != 0)
            count(dnd_def_kind(s->db, c->def), db_id(s->db, c->def));
    }
    dnd_event ev;
    while (dnd_next_event(s, &ev)) {}
    check_world(s, what);
    return st;
}

static ent_id random_ent(player *p, bool alive)
{
    ent_id found = 0;
    u32 n = 0;
    FOR_ROWS(&p->s->w, TB_ENT, ent, e)
        if ((!alive || !e->dead) && rnd(p, ++n) == 0)
            found = e->h.id;
    return found;
}

static ent_id random_foe(player *p, const ent *of)
{
    ent_id found = 0;
    i32 best = INT32_MAX;
    FOR_ROWS(&p->s->w, TB_ENT, ent, e) {
        const i32 d = distance_ft(p->s, e, E(p->s, of->h.id));
        if (!e->dead && is_enemy(p->s, of, e) && (d < best || chance(p, 20))) {
            best = d;
            found = e->h.id;
        }
    }
    return found;
}

static item_id random_item(player *p, const ent *e, bool weapon)
{
    item_id found = 0;
    u32 n = 0;
    for (item_id id = e->item_first; id != 0;) {
        const item *i = item_get(&p->s->w, id);
        if ((!weapon || db_item(p->s->db, i->def)->cat == ITEM_WEAPON) && rnd(p, ++n) == 0)
            found = id;
        id = i->next;
    }
    return found;
}

static dnd_command random_command(player *p, ent *e)
{
    session *s = p->s;
    dnd_command c = {.actor = e->h.id};
    const u32 k = rnd(p, 100);
    ent *foe = E(s, random_foe(p, e));
    if (k < 25 && foe != nullptr) { // close in
        c.type = DND_CMD_MOVE;
        c.point = pub(foe->pos);
        point path[128];
        u32 n = 0;
        i32 cost = 0;
        enum move_mode mode = chance(p, 50) ? MM_ANY : MM_WALK;
        if (find_path(s, e, (goal){.at = foe->pos, .within = 5, .n = space_of(s, foe)}, &mode, movement_left(s, e, MM_WALK), path, countof(path), &n,
                      &cost) == DND_OK && n > 0)
            c.point = pub(path[n - 1]);
        c.has_point = true;
    } else if (k < 30) {
        c.type = DND_CMD_MOVE;
        const i32 far = 6 * p->scale;
        c.point = (dnd_point){(i16)(e->pos.x + (i32)rnd(p, (u32)(2 * far + 1)) - far),
                              (i16)(e->pos.y + (i32)rnd(p, (u32)(2 * far + 1)) - far),
                              e->flying || chance(p, 10) ? (i16)rnd(p, 5 * (u32)p->scale) : e->pos.z, e->pos.map, 0};
        c.has_point = true;
        c.a = (i32)rnd(p, 6);
        c.b = chance(p, 10);
    } else if (k < 50 && foe != nullptr) {
        c.type = DND_CMD_ATTACK;
        c.target = foe->h.id;
        c.item = random_item(p, e, true);
        c.a = (i32)rnd(p, 8);
        if (chance(p, 60))
            c.a = 0;
    } else if (k < 78) {
        static action_src src[512];
        const u32 n = list_actions(s, e, src, countof(src));
        for (u32 i = 0; n > 0 && i < 12; i++) {
            const action_src *q = &src[rnd(p, n)];
            c.type = DND_CMD_USE;
            c.def = q->action;
            c.item = q->item;
            if (action_available(s, e, q))
                break;
        }
        if (n == 0)
            c.type = DND_CMD_END_TURN;
    } else if (k < 81) { // what wands, scrolls and stored spells offer
        c.item = random_item(p, e, false);
        const item *i = item_get(&s->w, c.item);
        const item_def *d = i != nullptr ? db_item(s->db, i->def) : nullptr;
        if (d == nullptr || (i->spell == 0 && d->casts.n == 0)) {
            c.type = DND_CMD_STOW;
            c.a = (i32)random_item(p, e, false);
        } else {
            c.type = DND_CMD_CAST;
            c.def = i->spell != 0 ? i->spell : d->casts.p[rnd(p, d->casts.n)].spell;
            c.a = chance(p, 50) ? 0 : (i32)rnd(p, 10);
        }
    } else if (k < 93) {
        static def_id sp[512];
        const u32 n = list_spells(s, e, sp, countof(sp));
        c.type = n > 0 ? DND_CMD_CAST : DND_CMD_END_TURN;
        for (u32 i = 0; n > 0 && i < 12; i++) {
            c.def = sp[rnd(p, n)];
            if (spell_available(s, e, c.def))
                break;
        }
        c.a = chance(p, 50) ? 0 : (i32)rnd(p, 10);
        c.b = chance(p, 3);
    } else {
        static const u8 rare[] = {
            DND_CMD_STAND, DND_CMD_DROP_PRONE, DND_CMD_MOUNT, DND_CMD_DISMOUNT, DND_CMD_LAND, DND_CMD_RELEASE,
            DND_CMD_END_CONCENTRATION, DND_CMD_EQUIP, DND_CMD_UNEQUIP, DND_CMD_LIGHT_ITEM, DND_CMD_TRANSFER,
            DND_CMD_PICK_UP, DND_CMD_READY, DND_CMD_TRIGGER_READY, DND_CMD_CHECK, DND_CMD_SAVE, DND_CMD_ROLL,
            DND_CMD_INSPIRE, DND_CMD_ATTUNE, DND_CMD_IDENTIFY, DND_CMD_CONSUME, DND_CMD_DISMISS,
        };
        c.type = rare[rnd(p, countof(rare))];
        c.target = chance(p, 50) ? random_ent(p, true) : 0;
        c.item = random_item(p, e, false);
        c.a = (i32)rnd(p, 6);
        c.text = c.type == DND_CMD_SAVE ? "con" : c.type == DND_CMD_CHECK ? "athletics" : c.type == DND_CMD_ROLL
            ? "2d6+1" : "";
        if (c.type == DND_CMD_DISMISS) {
            u32 n = 0;
            c.item = 0;
            c.a = 0;
            FOR_ROWS(&s->w, TB_EFFECT, effect, f)
                if (f->source == e->h.id && rnd(p, ++n) == 0)
                    c.item = f->h.id;
            FOR_ROWS(&s->w, TB_ZONE, zone, z)
                if (z->source == e->h.id && rnd(p, ++n) == 0)
                    c.a = (i32)z->h.id;
        } else if (c.type == DND_CMD_READY) {
            static action_src src[512];
            const u32 n = list_actions(s, e, src, countof(src));
            c.def = n > 0 ? src[rnd(p, n)].action : 0;
            c.a = 0;
            c.b = (i32)rnd(p, 5);
        }
    }
    return c;
}

// --- a game ----------------------------------------------------------------------------------------------------------
static def_id random_def(player *p, def_kind k, const char *wanted)
{
    const dnd_content *db = p->s->db;
    if (wanted != nullptr)
        return db_find(db, k, wanted);
    return db->by_kind[k].data[rnd(p, db->by_kind[k].len)];
}

static void add_character(player *p, u8 map, i32 level)
{
    session *s = p->s;
    dnd_command c = {.type = DND_CMD_CREATE_CHARACTER, .def = random_def(p, K_CLASS, opt.class), .text = "Hero",
                     .a = 1, .b = 1, .has_point = true,
                     .point = {(i16)((3 + (i32)rnd(p, 6)) * p->scale), (i16)((3 + (i32)rnd(p, 14)) * p->scale), 0, map,
                               0}};
    if (run(p, &c) != DND_OK)
        broken("cannot create a character", db_id(s->db, c.def));
    ent_id who = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, e)
        who = e->pc && (who == 0 || e->h.id > who) ? e->h.id : who;
    for (i32 l = 1; l < level; l++) {
        c = (dnd_command){.type = DND_CMD_LEVEL_UP, .actor = who, .a = 1,
                          .def = chance(p, 5) && opt.class == nullptr ? random_def(p, K_CLASS, nullptr) : 0};
        (void)run(p, &c);
    }
    for (u32 i = rnd(p, 7); i > 0; i--) {
        c = (dnd_command){.type = DND_CMD_GIVE_ITEM, .target = who, .def = random_def(p, K_ITEM, opt.item), .a = 1};
        (void)run(p, &c);
    }
    // Put magic items to use: whatever can be attuned to and worn.
    item_id mine[64];
    u32 n = 0;
    for (item_id id = E(s, who) != nullptr ? E(s, who)->item_first : 0; id != 0 && n < countof(mine);
         id = item_get(&s->w, id)->next)
        if (db_item(s->db, item_get(&s->w, id)->def)->rarity != RARITY_NONE)
            mine[n++] = id;
    for (u32 i = 0; i < n; i++) {
        c = (dnd_command){.type = DND_CMD_ATTUNE, .actor = who, .item = mine[i], .a = 1};
        (void)run(p, &c);
        c = (dnd_command){.type = DND_CMD_EQUIP, .actor = who, .item = mine[i]};
        (void)run(p, &c);
    }
}

static void round_trip(player *p)
{
    session *s = p->s, *copy = nullptr;
    usize need = 0, size = 0;
    if (dnd_save(s, nullptr, 0, &need) != DND_OK && need == 0)
        broken("cannot measure the save", "");
    u8 *buf = malloc(need);
    if (buf == nullptr || dnd_save(s, buf, need, &size) != DND_OK)
        broken("cannot save", "");
    const dnd_config cfg = {.seed = 99};
    if (dnd_session_create(s->db, &cfg, &copy) != DND_OK || dnd_load(copy, buf, size) != DND_OK)
        broken("cannot load", dnd_last_error(copy).reason);
    if (dnd_state_hash(copy) != dnd_state_hash(s))
        broken("a loaded game differs", "");
    dnd_session_destroy(copy);
    free(buf);
}

static void between_fights(player *p)
{
    session *s = p->s;
    static const u8 calm[] = {DND_CMD_SHORT_REST, DND_CMD_LONG_REST, DND_CMD_ADVANCE_TIME, DND_CMD_TRAVEL,
                              DND_CMD_AWARD_XP, DND_CMD_BUY, DND_CMD_CRAFT, DND_CMD_SCRIBE, DND_CMD_SELL};
    dnd_command c = {.type = calm[rnd(p, countof(calm))]};
    const ent *e = E(s, random_ent(p, true));
    if (e == nullptr)
        return;
    ent_id all[64];
    u32 n = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, q)
        if (q->pc && !q->dead && n < countof(all))
            all[n++] = q->h.id;
    c.actor = n > 0 ? all[rnd(p, n)] : e->h.id;
    if (c.type == DND_CMD_SHORT_REST || c.type == DND_CMD_LONG_REST || c.type == DND_CMD_TRAVEL ||
        c.type == DND_CMD_AWARD_XP) {
        c.targets = all;
        c.target_count = n;
    }
    c.a = c.type == DND_CMD_ADVANCE_TIME ? (i32)rnd(p, 90'000) : c.type == DND_CMD_AWARD_XP ? 500 : (i32)rnd(p, 3);
    if (c.type == DND_CMD_TRAVEL) {
        c.def = random_def(p, K_BIOME, nullptr);
        c.b = 1 + (i32)rnd(p, 9);
    } else if (c.type == DND_CMD_BUY || c.type == DND_CMD_CRAFT) {
        c.def = random_def(p, K_ITEM, nullptr);
        c.a = 1;
    } else if (c.type == DND_CMD_SCRIBE) {
        c.def = random_def(p, K_SPELL, nullptr);
    } else if (c.type == DND_CMD_SELL) {
        c.item = random_item(p, E(s, c.actor), false);
    }
    (void)run(p, &c);
}

// What a game master may throw at the party: poisons, contagions, traps, weather.
static void adversity(player *p)
{
    session *s = p->s;
    const dnd_content *db = s->db;
    static const char *const weather[] = {"strong_wind", "heavy_rain", "underwater", "lair", "sunlight"};
    dnd_command c = {.type = DND_CMD_EXPOSE, .target = random_ent(p, true), .a = 1 + (i32)rnd(p, 20)};
    const u32 what = rnd(p, 10);
    if (what < 5) {
        for (u32 tries = 0; tries < 400 && c.def == 0; tries++) {
            const def_id d = random_def(p, K_EFFECT, nullptr);
            if (db_effect(db, d)->exposure.at != 0)
                c.def = d;
        }
    } else if (what < 9) {
        const def_id trap = random_def(p, K_ZONE, nullptr);
        if (db_def(db, trap)->parent != 0)
            return; // belongs to a spell or an item
        c = (dnd_command){.type = DND_CMD_ZONE, .def = trap, .c = 1 + (i32)rnd(p, 20), .has_point = true,
                          .a = chance(p, 50) ? 60 : 0, .b = 13, .dir_x = (i32)rnd(p, 3) - 1,
                          .dir_y = (i32)rnd(p, 3) - 1,
                          .point = {(i16)((i32)rnd(p, 24) * p->scale), (i16)((i32)rnd(p, 20) * p->scale), 0, 1, 0}};
    } else {
        c = (dnd_command){.type = DND_CMD_SET, .text = weather[rnd(p, countof(weather))], .a = (i32)rnd(p, 2),
                          .point = {.map = 1}};
    }
    (void)run(p, &c);
}

static void play(const dnd_content *db, u64 seed, u64 *hash, u64 *commands)
{
    player p = {.rng = seed * 0x9E3779B97F4A7C15u + 12345};
    const dnd_config cfg = {.seed = seed, .decide = decide, .decide_user = &p};
    if (dnd_session_create(db, &cfg, &p.s) != DND_OK)
        broken("cannot start a session", "");
    session *s = p.s;
    if (opt.log)
        fprintf(stderr, "--- game %llu\n", (unsigned long long)seed);
    const i32 grid = opt.grid >= 0 ? opt.grid : (i32)(seed % GRID_COUNT), scale = grid == GRID_FREE ? 5 : 1;
    p.scale = scale;
    dnd_command c = {.type = DND_CMD_MAP, .a = 24 * scale, .b = 20 * scale, .c = 1 + (i32)rnd(&p, 3),
                     .point = {.map = 1}, .d = grid,
                     .def = chance(&p, 15) ? random_def(&p, K_TERRAIN, nullptr) : db_find(db, K_TERRAIN, "floor")};
    if (run(&p, &c) != DND_OK)
        broken("cannot make a map", dnd_last_error(s).reason);
    for (u32 i = rnd(&p, 5); i > 0; i--) {
        dnd_point cells[12 * 25];
        const i32 x = (i32)rnd(&p, 24) * scale, y = (i32)rnd(&p, 20) * scale;
        const u32 wide = 4 * (u32)scale, n = wide * 3 * (u32)scale;
        for (u32 k = 0; k < n; k++)
            cells[k] = (dnd_point){(i16)imin(x + (i32)(k % wide), 24 * scale - 1),
                                   (i16)imin(y + (i32)(k / wide), 20 * scale - 1), 0, 1, 0};
        c = (dnd_command){.type = DND_CMD_TERRAIN, .def = random_def(&p, K_TERRAIN, nullptr), .path = cells,
                          .path_count = n, .a = chance(&p, 20) ? 2 * scale : 0, .point = {.map = 1}};
        (void)run(&p, &c);
    }
    const i32 level = 1 + (i32)rnd(&p, 20);
    const u32 heroes = 1 + rnd(&p, 3);
    for (u32 i = 0; i < heroes; i++)
        add_character(&p, 1, level);
    const u32 foes = 1 + rnd(&p, 4);
    for (u32 i = 0; i < foes; i++) {
        c = (dnd_command){.type = DND_CMD_SPAWN, .def = random_def(&p, K_MONSTER, i == 0 ? opt.monster : nullptr),
                          .a = 2,
                          .point = {(i16)((12 + (i32)rnd(&p, 10)) * scale), (i16)((2 + (i32)rnd(&p, 16)) * scale), 0, 1,
                                    0},
                          .has_point = true, .c = 3};
        (void)run(&p, &c);
    }
    round_trip(&p);
    c = (dnd_command){.type = DND_CMD_START_COMBAT};
    (void)run(&p, &c);
    for (int i = 0; i < opt.steps; i++) {
        ++*commands;
        if (chance(&p, 2))
            adversity(&p);
        ent *e = E(s, dnd_current_turn(s));
        if (s->w.hdr->combat.active && e != nullptr) {
            const bool stuck = has_flag(s, e, FL_CANT_ACT);
            if (stuck || chance(&p, 22))
                c = (dnd_command){.type = DND_CMD_END_TURN};
            else
                c = random_command(&p, e);
            if (chance(&p, 1))
                c.actor = random_ent(&p, false); // out of turn
        } else {
            if (chance(&p, 30)) {
                between_fights(&p);
                continue;
            }
            e = E(s, random_ent(&p, true));
            if (e == nullptr)
                break;
            c = random_command(&p, e);
            if (chance(&p, 20))
                c = (dnd_command){.type = DND_CMD_START_COMBAT};
        }
        (void)run(&p, &c);
        if (chance(&p, 2))
            round_trip(&p);
    }
    *hash = dnd_state_hash(s);
    dnd_session_destroy(s);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : "";
        if (strcmp(argv[i], "--log") == 0) {
            opt.log = true;
            continue;
        }
        if (strcmp(argv[i], "--stats") == 0) {
            opt.stats = true;
            continue;
        }
        if (strcmp(argv[i], "--bg3_house") == 0) {
            opt.bg3_house = true;
            continue;
        }
        if (strcmp(argv[i], "--games") == 0)
            opt.games = atoi(v);
        else if (strcmp(argv[i], "--steps") == 0)
            opt.steps = atoi(v);
        else if (strcmp(argv[i], "--seed") == 0)
            opt.seed = strtoull(v, nullptr, 0);
        else if (strcmp(argv[i], "--grid") == 0)
            opt.grid = atoi(v);
        else if (strcmp(argv[i], "--monster") == 0)
            opt.monster = v;
        else if (strcmp(argv[i], "--class") == 0)
            opt.class = v;
        else if (strcmp(argv[i], "--item") == 0)
            opt.item = v;
        i++;
    }
    dnd_content *db = nullptr;
    if (dnd_content_create(nullptr, &db) != DND_OK || dnd_content_add_srd(db) != DND_OK ||
        (opt.bg3_house && dnd_content_add_bg3_house(db) != DND_OK) || dnd_content_link(db) != DND_OK)
        broken("content", "doesn't link");
    u64 commands = 0;
    for (int i = 0; i < opt.games; i++) {
        u64 once = 0, again = 0, extra = 0;
        const u64 seed = opt.seed + (u64)i;
        play(db, seed, &once, &commands);
        if (i % 8 == 0) { // the same seed must lead to the same end
            play(db, seed, &again, &extra);
            if (once != again)
                broken("two identical games ended differently", "");
        }
        printf("game %llu %016llx\n", (unsigned long long)seed, (unsigned long long)once);
        fflush(stdout);
    }
    for (u32 i = 0; i < countof(tally) && tally[i].n > 0; i++)
        printf("%8llu %s\n", (unsigned long long)tally[i].n, tally[i].key);
    printf("%d games, %llu commands\n", opt.games, (unsigned long long)commands);
    dnd_content_destroy(db);
    return 0;
}
