// The JSON interface: one function that covers commands, decisions, events and queries.
#include "api/call.h"

// --- requests to commands --------------------------------------------------------------------------------------------
enum field : u8 { FA, FB, FC, FD, FTEXT, FACTOR, FTARGET, FITEM, FDIR_X, FDIR_Y, FC_BIT0, FC_BIT1 };

// Where the parameters described in call_schema.c go. cmd 0 applies to every command.
static const struct {
    u8 cmd;
    const char *key;
    enum field field;
} PARAMS[] = {
    {0, "name", FTEXT}, {0, "actor", FACTOR}, {0, "target", FTARGET}, {0, "team", FA}, {0, "controller", FB},
    {DND_CMD_MAP, "width", FA}, {DND_CMD_MAP, "height", FB}, {DND_CMD_MAP, "light", FC},
    {DND_CMD_TERRAIN, "height", FA}, {DND_CMD_TERRAIN, "light", FB}, {DND_CMD_TERRAIN, "width", FC},
    {DND_CMD_TERRAIN, "rise", FD},
    {DND_CMD_ZONE, "seconds", FA}, {DND_CMD_ZONE, "dc", FB}, {DND_CMD_ZONE, "level", FC},
    {DND_CMD_SPAWN, "level", FC}, {DND_CMD_CREATE_CHARACTER, "level", FC}, {DND_CMD_CREATE_CHARACTER, "wealth", FDIR_X},
    {DND_CMD_SET, "property", FTEXT}, {DND_CMD_SET, "value", FA},
    {DND_CMD_OPTION, "option", FTEXT}, {DND_CMD_OPTION, "value", FA},
    {DND_CMD_ATTACK, "ammunition", FB}, {DND_CMD_MOVE, "jump", FB}, {DND_CMD_CAST, "level", FA},
    {DND_CMD_CAST, "ritual", FB},
    {DND_CMD_CAST, "force", FC}, {DND_CMD_USE, "force", FC},
    {DND_CMD_READY, "level", FA}, {DND_CMD_READY, "when", FB}, {DND_CMD_READY, "range", FC},
    {DND_CMD_READY, "trigger", FTEXT}, {DND_CMD_MOUNT, "independent", FA},
    {DND_CMD_DISMISS, "effect_id", FITEM}, {DND_CMD_DISMISS, "zone_id", FA},
    {DND_CMD_GIVE_ITEM, "quantity", FA}, {DND_CMD_GIVE_ITEM, "unidentified", FC},
    {DND_CMD_TRANSFER, "quantity", FA}, {DND_CMD_STOW, "container", FA}, {DND_CMD_STOW, "quantity", FB},
    {DND_CMD_ATTUNE, "now", FA}, {DND_CMD_IDENTIFY, "now", FA},
    {DND_CMD_LIGHT_ITEM, "on", FA}, {DND_CMD_BUY, "quantity", FA}, {DND_CMD_SELL, "quantity", FA},
    {DND_CMD_CRAFT, "keep_time", FC}, {DND_CMD_SCRIBE, "keep_time", FC},
    {DND_CMD_LONG_REST, "review", FB}, {DND_CMD_LONG_REST, "hours", FA}, {DND_CMD_LONG_REST, "resume", FC},
    {DND_CMD_ADVANCE_TIME, "seconds", FA},
    {DND_CMD_TRAVEL, "hours", FB}, {DND_CMD_TRAVEL, "road", FC}, {DND_CMD_TRAVEL, "forage", FD},
    {DND_CMD_TRAVEL, "speed", FDIR_X}, {DND_CMD_TRAVEL, "gallop", FDIR_Y},
    {DND_CMD_CONSUME, "food", FA}, {DND_CMD_CONSUME, "water", FB},
    {DND_CMD_AWARD_XP, "amount", FA}, {DND_CMD_LEVEL_UP, "force", FA},
    {DND_CMD_CHECK, "skill", FTEXT}, {DND_CMD_CHECK, "dc", FA}, {DND_CMD_CHECK, "advantage", FB},
    {DND_CMD_CHECK, "sight", FC_BIT0}, {DND_CMD_CHECK, "hearing", FC_BIT1}, {DND_CMD_SAVE, "ability", FTEXT},
    {DND_CMD_SAVE, "dc", FA},
    {DND_CMD_SAVE, "advantage", FB}, {DND_CMD_DAMAGE, "dice", FTEXT}, {DND_CMD_HEAL, "dice", FTEXT},
    {DND_CMD_ROLL, "dice", FTEXT}, {DND_CMD_APPLY, "seconds", FA}, {DND_CMD_APPLY, "dc", FB},
    {DND_CMD_APPLY, "stacks", FC}, {DND_CMD_EXPOSE, "level", FA}, {DND_CMD_EXPOSE, "dc", FB},
    {DND_CMD_REVIVE, "hp", FA}, {DND_CMD_PUSH, "feet", FA},
};

// Words accepted for numeric parameters.
static const struct {
    u8 cmd;
    const char *key, *word;
    enum field field;
    i32 value;
    bool add; // or'ed into the field
} WORDS[] = {
    {DND_CMD_ATTACK, "mode", "two_handed", FA, 1, true}, {DND_CMD_ATTACK, "mode", "thrown", FA, 2, true},
    {DND_CMD_ATTACK, "mode", "light", FA, 4, true}, {DND_CMD_ATTACK, "mode", "improvised", FA, 8, true},
    {DND_CMD_MOVE, "mode", "walk", FA, MM_WALK + 1, false}, {DND_CMD_MOVE, "mode", "climb", FA, MM_CLIMB + 1, false},
    {DND_CMD_MOVE, "mode", "swim", FA, MM_SWIM + 1, false}, {DND_CMD_MOVE, "mode", "fly", FA, MM_FLY + 1, false},
    {DND_CMD_MOVE, "mode", "burrow", FA, MM_BURROW + 1, false},
    {DND_CMD_TRAVEL, "pace", "slow", FA, 0, false}, {DND_CMD_TRAVEL, "pace", "normal", FA, 1, false},
    {DND_CMD_TRAVEL, "pace", "fast", FA, 2, false},
    {DND_CMD_MAP, "light", "dark", FC, 1, false}, {DND_CMD_MAP, "light", "dim", FC, 2, false},
    {DND_CMD_MAP, "light", "bright", FC, 3, false},
    {DND_CMD_MAP, "grid", "square", FD, DND_GRID_SQUARE, false}, {DND_CMD_MAP, "grid", "hex", FD, DND_GRID_HEX, false},
    {DND_CMD_MAP, "grid", "hex_flat", FD, DND_GRID_HEX_FLAT, false},
    {DND_CMD_MAP, "grid", "free", FD, DND_GRID_FREE, false},
    {DND_CMD_READY, "when", "manual", FB, 0, false}, {DND_CMD_READY, "when", "approach", FB, 1, false},
    {DND_CMD_READY, "when", "attack", FB, 2, false}, {DND_CMD_READY, "when", "cast", FB, 3, false},
    {DND_CMD_READY, "when", "move", FB, 4, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "unaligned", FD, 0, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "lawful_good", FD, 1, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "neutral_good", FD, 2, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "chaotic_good", FD, 3, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "lawful_neutral", FD, 4, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "neutral", FD, 5, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "chaotic_neutral", FD, 6, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "lawful_evil", FD, 7, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "neutral_evil", FD, 8, false},
    {DND_CMD_CREATE_CHARACTER, "alignment", "chaotic_evil", FD, 9, false},
#define X(n, s) {DND_CMD_EQUIP, "slot", s, FA, SLOT_##n, false},
    SLOT_LIST(X)
#undef X
};

static const char *const OPS[] = {
    "",
#define X(name, text) text,
    DND_COMMAND_LIST(X)
#undef X
};

static void set_field(dnd_command *c, enum field f, i32 v, bool add)
{
    switch (f) {
    case FA: c->a = add ? c->a | v : v; break;
    case FB: c->b = v; break;
    case FC: c->c = v; break;
    case FC_BIT0: c->c |= v != 0 ? 1 : 0; break;
    case FC_BIT1: c->c |= v != 0 ? 2 : 0; break;
    case FD: c->d = v; break;
    case FACTOR: c->actor = (u32)v; break;
    case FTARGET: c->target = (u32)v; break;
    case FITEM: c->item = (u32)v; break;
    case FDIR_X: c->dir_x = v; break;
    case FDIR_Y: c->dir_y = v; break;
    default: break;
    }
}

static const char *zstr(session *s, sv v)
{
    char *p = arena_alloc(&s->tmp, v.n + 1, 1);
    if (p != nullptr && v.n > 0)
        memcpy(p, v.p, v.n);
    return p != nullptr ? p : "";
}

static def_id def_by_name(const session *s, def_kind k, sv id)
{
    return db_lookup(s->db, k, str_find(&s->db->strings, id));
}

// A value like "fireball" for key "spell"; numbers are taken as definition ids.
static bool def_param(session *s, const json *v, def_kind k, def_id *out)
{
    if (v->type == J_NUM) {
        *out = (def_id)v->num;
        return *out < s->db->defs.len && db_def(s->db, *out)->kind == k;
    }
    *out = v->type == J_STR ? def_by_name(s, k, v->str) : 0;
    return *out != 0;
}

constexpr i16 NO_LEVEL = INT16_MIN; // of a point given without its height, until it is known where that is

bool point_param(const json *v, dnd_point *p)
{
    i32 n[5] = {0, 0, NO_LEVEL};
    if (v->type == J_ARR) {
        u32 i = 0;
        for (const json *e = v->child; e != nullptr && i < 5; e = e->next)
            n[i++] = (i32)e->num;
        if (i < 2)
            return false;
    } else if (v->type == J_OBJ) {
        n[0] = (i32)json_int(v, "x", 0);
        n[1] = (i32)json_int(v, "y", 0);
        n[2] = (i32)json_int(v, "z", NO_LEVEL);
        n[3] = (i32)json_int(v, "map", 0);
        n[4] = (i32)json_int(v, "corner", 0);
    } else {
        return false;
    }
    *p = (dnd_point){(int16_t)n[0], (int16_t)n[1], (int16_t)n[2], (uint8_t)n[3], (uint8_t)n[4]};
    return true;
}

static bool in_turn(const json *v) // answers to one question after the other: [["large"], ["done"]]
{
    return v->type == J_ARR && v->child != nullptr && v->child->type == J_ARR;
}

// Flattens an answer value to the text form parse_answer() understands.
static const char *answer_text(session *s, const json *v)
{
    char *buf = arena_alloc(&s->tmp, 2'048, 1);
    u32 n = 0;
    if (buf == nullptr)
        return "";
    if (in_turn(v)) {
        for (const json *one = v->child; one != nullptr; one = one->next) {
            const sv text = sv_from(answer_text(s, one));
            if (n + text.n + 2 > 2'048)
                break;
            copy_bytes(buf + n, text.p, text.n);
            n += text.n;
            if (one->next != nullptr)
                buf[n++] = ';';
        }
        return buf;
    }
    const json *item = v->type == J_ARR ? v->child : v;
    for (; item != nullptr; item = v->type == J_ARR ? item->next : nullptr) {
        if (n > 0 && n < 2'040)
            buf[n++] = ',';
        if (item->type == J_STR) {
            for (u32 i = 0; i < item->str.n && n < 2'040; i++)
                buf[n++] = item->str.p[i];
        } else if (n < 2'020) {
            char digits[24];
            u32 k = 0;
            u64 u = item->num < 0 ? (u64)0 - (u64)item->num : (u64)item->num;
            do
                digits[k++] = (char)('0' + u % 10);
            while ((u /= 10) != 0);
            if (item->num < 0)
                digits[k++] = '-';
            while (k > 0)
                buf[n++] = digits[--k];
        }
        if (v->type != J_ARR)
            break;
    }
    return buf;
}

status refuse_param(session *s, sv name, const char *reason)
{
    const status st = refuse(s, DND_E_ARG, reason, 0, 0, 0);
    s->err_param = zstr(s, name);
    return st;
}

void fill_level(session *s, const ent *who, bool moves, dnd_point *p)
{
    if (p->z != NO_LEVEL)
        return;
    const bool placed = who != nullptr && who->pos.map != 0 && who->pos.map != MAP_ELSEWHERE;
    const point q = {.x = p->x, .y = p->y, .map = p->map != 0 ? p->map : placed ? who->pos.map : 1};
    p->z = map_exists(s, q.map) ? usual_level(s, moves ? who : nullptr, q) : 0;
}

static status build_command(session *s, const json *req, u32 cmd, dnd_command *c)
{
    *c = (dnd_command){.type = cmd, .a = cmd == DND_CMD_TRAVEL}; // a Normal pace unless something else is said
    dnd_point *places = nullptr;
    for (const json *v = req->child; v != nullptr; v = v->next) {
        const sv k = v->key;
        if (sv_is(k, "op") || v->type == J_NULL)
            continue;
        // "item": 12 is an item somebody carries, "item": "rope" a kind of item.
        if (sv_is(k, "item") && v->type == J_NUM) {
            c->item = (u32)v->num;
            continue;
        }
        bool done = false;
        if (sv_is(k, "base") || (sv_is(k, "species") && cmd == DND_CMD_CREATE_CHARACTER) ||
            (sv_is(k, "vehicle") && cmd == DND_CMD_TRAVEL)) {
            if (!def_param(s, v, sv_is(k, "base") ? K_ITEM : sv_is(k, "vehicle") ? K_VEHICLE : K_SPECIES, &c->def2))
                return refuse_param(s, k, "unknown_definition");
            continue;
        }
        if (sv_is(k, "spell") && (cmd == DND_CMD_GIVE_ITEM || cmd == DND_CMD_BUY)) { // what a scroll holds
            dnd_def spell = 0;
            if (!def_param(s, v, K_SPELL, &spell))
                return refuse_param(s, k, "unknown_definition");
            c->d = (i32)spell;
            continue;
        }
        if (cmd == DND_CMD_TERRAIN && (sv_is(k, "from") || sv_is(k, "to"))) { // the corners of a rectangle
            if (places == nullptr && (places = arena_array(&s->tmp, dnd_point, 2)) == nullptr)
                return DND_E_NOMEM;
            if (!point_param(v, &places[sv_is(k, "to") ? 1 : 0]))
                return refuse_param(s, k, "bad_point");
            c->path = places;
            c->path_count++;
            c->c = 1;
            continue;
        }
        if (sv_is(k, "to") || sv_is(k, "at")) {
            if (!point_param(v, &c->point))
                return refuse_param(s, k, "bad_point");
            c->has_point = true;
            continue;
        }
        if (sv_is(k, "map") && v->type == J_NUM) {
            c->point.map = (u8)v->num;
            continue;
        }
        if (sv_is(k, "direction")) {
            dnd_point p;
            if (!point_param(v, &p))
                return refuse_param(s, k, "bad_direction");
            c->dir_x = p.x;
            c->dir_y = p.y;
            continue;
        }
        if (sv_is(k, "path") || sv_is(k, "cells")) {
            places = arena_array(&s->tmp, dnd_point, v->count + 1);
            if (places == nullptr)
                return DND_E_NOMEM;
            for (const json *e = v->child; e != nullptr; e = e->next)
                if (!point_param(e, &places[c->path_count++]))
                    return refuse_param(s, k, "bad_path");
            c->path = places;
            continue;
        }
        c->d = sv_is(k, "kinds") ? 1 : c->d;
        if (sv_is(k, "targets") || sv_is(k, "spells") || sv_is(k, "dice_results") || sv_is(k, "heights") ||
            sv_is(k, "kinds")) {
            u32 *list = arena_array(&s->tmp, u32, v->count + 1);
            if (list == nullptr)
                return DND_E_NOMEM;
            for (const json *e = v->child; e != nullptr; e = e->next) {
                def_id d = 0;
                if (e->type == J_STR && !def_param(s, e, K_SPELL, &d))
                    return refuse_param(s, k, "unknown_definition");
                list[c->target_count++] = e->type == J_STR ? d : (u32)e->num;
            }
            c->targets = list;
            continue;
        }
        if (sv_is(k, "choices")) {
            dnd_preset *p = arena_array(&s->tmp, dnd_preset, v->count + 1);
            if (p == nullptr)
                return DND_E_NOMEM;
            for (const json *e = v->child; e != nullptr; e = e->next)
                p[c->preset_count++] = (dnd_preset){zstr(s, e->key), answer_text(s, e)};
            c->presets = p;
            continue;
        }
        // One word, or a list of words that add up: {"mode": ["thrown", "light"]}.
        const json *word = v->type == J_ARR ? v->child : v;
        for (; word != nullptr; word = v->type == J_ARR ? word->next : nullptr)
            for (u32 i = 0; i < countof(WORDS) && word->type == J_STR; i++)
                if (WORDS[i].cmd == cmd && sv_is(k, WORDS[i].key) && sv_is(word->str, WORDS[i].word)) {
                    set_field(c, WORDS[i].field, WORDS[i].value, WORDS[i].add);
                    done = true;
                }
        for (u32 i = 0; i < countof(PARAMS) && !done; i++) {
            if ((PARAMS[i].cmd != 0 && PARAMS[i].cmd != cmd) || !sv_is(k, PARAMS[i].key))
                continue;
            if (PARAMS[i].field == FTEXT)
                c->text = zstr(s, v->str);
            else
                set_field(c, PARAMS[i].field, sat_i32(v->num), false);
            done = true;
        }
        if (cmd == DND_CMD_CHECK && (sv_is(k, "task") || sv_is(k, "ability") || sv_is(k, "tool"))) {
            dnd_def what = 0; // {"skill": "intimidation", "ability": "str"}, {"skill": "athletics", "task": "climb"}
            if (!def_param(s, v, sv_is(k, "task") ? K_TAG : sv_is(k, "tool") ? K_ITEM : K_ABILITY, &what))
                return refuse_param(s, k, "unknown_definition");
            if (sv_is(k, "task"))
                c->d = (i32)what;
            else if (sv_is(k, "tool"))
                c->def = what;
            else
                c->def2 = what;
            done = true;
        }
        for (u32 d = 1; d < K_COUNT && !done; d++)
            if (sv_is(k, kind_keyword((def_kind)d))) {
                if (!def_param(s, v, (def_kind)d, &c->def))
                    return refuse_param(s, k, "unknown_definition");
                done = true;
            }
        if (!done && sv_is(k, "type") && cmd == DND_CMD_DAMAGE) {
            if (!def_param(s, v, K_DAMAGE, &c->def))
                return refuse_param(s, k, "unknown_definition");
            done = true;
        }
        if (!done)
            return refuse_param(s, k, "unknown_parameter");
    }
    const ent *who = E(s, c->actor != 0 ? c->actor : c->target);
    const bool moves = cmd == DND_CMD_MOVE || cmd == DND_CMD_TRIGGER_READY;
    fill_level(s, who, moves, &c->point);
    for (u32 i = 0; i < c->path_count; i++)
        fill_level(s, who, moves, &places[i]);
    return DND_OK;
}

// --- responses -------------------------------------------------------------------------------------------------------
void write_def(jw *w, const session *s, const char *key, def_id d)
{
    if (d != 0)
        JW_STR(w, key, db_id(s->db, d));
}

void write_point(jw *w, const char *key, dnd_point p)
{
    jw_key(w, key);
    jw_open(w, '[');
    jw_int(w, p.x);
    jw_int(w, p.y);
    jw_int(w, p.z);
    jw_int(w, p.map);
    jw_close(w, ']');
}

void write_cells(jw *w, const dnd_run *runs, u32 n) // [x, y, how many]
{
    jw_key(w, "cells");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        jw_open(w, '[');
        jw_int(w, runs[i].x);
        jw_int(w, runs[i].y);
        jw_int(w, runs[i].n);
        jw_close(w, ']');
    }
    jw_close(w, ']');
}

// Field tables generated from the public event list.
typedef struct event_field {
    const char *name;
    char type;
    u16 at;
} event_field;
#define DND_E(n) {#n, 'E', offsetof(self, n)},
#define DND_D(n) {#n, 'D', offsetof(self, n)},
#define DND_N(n) {#n, 'N', offsetof(self, n)},
#define DND_B(n) {#n, 'B', offsetof(self, n)},
#define DND_S(n) {#n, 'S', offsetof(self, n)},
#define DND_P(n) {#n, 'P', offsetof(self, n)},
#define DND_I(n) {#n, 'I', offsetof(self, n)},
#define X(upper, lower, fields)                                                                    \
    static const event_field *fields_of_##lower(void)                                              \
    {                                                                                              \
        typedef dnd_ev_##lower self;                                                               \
        static const event_field table[] = {fields{"", 0, 0}};                                     \
        return table;                                                                              \
    }
DND_EVENT_LIST(X)
#undef X

static const struct {
    const char *name;
    const event_field *(*fields)(void);
} EVENTS[] = {
    {"", nullptr},
#define X(upper, lower, fields) {#lower, fields_of_##lower},
    DND_EVENT_LIST(X)
#undef X
};

void write_event_schema(jw *w)
{
    jw_key(w, "events");
    jw_open(w, '[');
    for (u32 i = 1; i < countof(EVENTS); i++) {
        jw_open(w, '{');
        JW_STR(w, "type", EVENTS[i].name);
        jw_key(w, "fields");
        jw_open(w, '[');
        for (const event_field *f = EVENTS[i].fields(); f->type != 0; f++) {
            jw_open(w, '{');
            JW_STR(w, "name", f->name);
            JW_STR(w, "type", f->type == 'E'   ? "creature"
                              : f->type == 'I' ? "id"
                              : f->type == 'D' ? "definition"
                              : f->type == 'N' ? "int"
                              : f->type == 'B' ? "bool"
                              : f->type == 'S' ? "text"
                                               : "point");
            jw_close(w, '}');
        }
        jw_close(w, ']');
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_terms(jw *w, const session *s, const dnd_term *t, u32 n)
{
    jw_key(w, "terms");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        jw_open(w, '{');
        if (t[i].def != 0)
            JW_STR(w, "from", db_id(s->db, t[i].def));
        else if (t[i].label != nullptr)
            JW_STR(w, "from", t[i].label);
        JW_INT(w, "value", t[i].value);
        if (t[i].dice != 0) {
            JW_INT(w, "dice", t[i].dice);
            JW_INT(w, "sides", t[i].sides);
        }
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

static void write_event(jw *w, const session *s, const dnd_event *e)
{
    jw_open(w, '{');
    JW_STR(w, "type", EVENTS[e->type].name);
    const u8 *base = (const u8 *)&e->u;
    for (const event_field *f = EVENTS[e->type].fields(); f->type != 0; f++) {
        const void *p = base + f->at;
        switch (f->type) {
        case 'E':
        case 'I': {
            const dnd_id v = *(const dnd_id *)p;
            if (v != 0)
                JW_INT(w, f->name, v);
            break;
        }
        case 'D': write_def(w, s, f->name, *(const dnd_def *)p); break;
        case 'N': JW_INT(w, f->name, *(const int32_t *)p); break;
        case 'B':
            if (*(const bool *)p)
                JW_BOOL(w, f->name, true);
            break;
        case 'S': {
            const char *t = *(const char *const *)p;
            if (t != nullptr && t[0] != '\0')
                JW_STR(w, f->name, t);
            break;
        }
        case 'P': write_point(w, f->name, *(const dnd_point *)p); break;
        default: break;
        }
    }
    write_def(w, s, "cause", e->cause);
    if (e->term_count > 0)
        write_terms(w, s, e->terms, e->term_count);
    if (e->roll_count > 0) {
        jw_key(w, "rolls");
        jw_open(w, '[');
        for (u32 i = 0; i < e->roll_count; i++)
            jw_int(w, e->rolls[i]);
        jw_close(w, ']');
    }
    if (e->type == DND_EV_SURFACE)
        write_cells(w, e->runs, e->run_count);
    jw_close(w, '}');
}

static void write_events(jw *w, session *s)
{
    jw_key(w, "events");
    jw_open(w, '[');
    dnd_event e;
    while (dnd_next_event(s, &e))
        write_event(w, s, &e);
    jw_close(w, ']');
}

static void write_decision(jw *w, const session *s)
{
    static const char *const kinds[] = {
        "",
#define X(name, text) text,
        DND_DECISION_LIST(X)
#undef X
    };
    static const char *const shapes[] = {AREA_NAMES};
    const dnd_decision *d = dnd_pending(s);
    if (d == nullptr)
        return;
    jw_key(w, "decision");
    jw_open(w, '{');
    JW_INT(w, "serial", d->serial);
    JW_STR(w, "kind", kinds[d->kind]);
    JW_STR(w, "prompt", d->prompt);
    JW_INT(w, "entity", d->entity);
    JW_INT(w, "controller", d->controller);
    write_def(w, s, "rule", d->def);
    if (d->subject != 0)
        JW_INT(w, "subject", d->subject);
    if (d->kind != DND_DECIDE_CONFIRM && d->kind != DND_DECIDE_POINT && d->kind != DND_DECIDE_DIRECTION) {
        JW_INT(w, "min", d->min);
        JW_INT(w, "max", d->max);
    }
    if (d->repeat)
        JW_BOOL(w, "repeat", true);
    if (d->option_count > 0) {
        jw_key(w, "options");
        jw_open(w, '[');
        for (u32 i = 0; i < d->option_count; i++) {
            const dnd_option *o = &d->options[i];
            jw_open(w, '{');
            JW_STR(w, "label", o->label);
            write_def(w, s, "def", o->def);
            if (o->entity != 0)
                JW_INT(w, "entity", o->entity);
            if (o->item != 0)
                JW_INT(w, "item", o->item);
            jw_close(w, '}');
        }
        jw_close(w, ']');
    }
    if (d->kind == DND_DECIDE_POINT || d->kind == DND_DECIDE_DIRECTION) {
        write_point(w, "origin", d->origin);
        if (d->range != RANGE_UNLIMITED)
            JW_INT(w, "range", d->range);
        if (d->in_sight)
            JW_BOOL(w, "in_sight", true);
        if (d->area_shape != DND_AREA_NONE) {
            JW_STR(w, "area", shapes[d->area_shape]);
            JW_INT(w, "size", d->area_size);
            JW_INT(w, "width", d->area_width);
        }
    }
    jw_close(w, '}');
}

static void write_error(jw *w, const session *s)
{
    const dnd_error e = dnd_last_error(s);
    jw_key(w, "error");
    jw_open(w, '{');
    JW_STR(w, "reason", e.reason);
    if (s->err_param != nullptr)
        JW_STR(w, "parameter", s->err_param);
    write_def(w, s, "rule", e.def);
    if (e.entity != 0)
        JW_INT(w, "entity", e.entity);
    if (e.value != 0)
        JW_INT(w, "value", e.value);
    if (e.line != 0) {
        JW_STR(w, "file", e.file);
        JW_INT(w, "line", e.line);
    }
    jw_close(w, '}');
}

// What would come of another request.
static status preview(session *s, const json *req)
{
    const sv op = req != nullptr && req->type == J_OBJ ? json_str(req, "op") : (sv){};
    u32 cmd = 0;
    for (u32 i = 1; i < DND_CMD_COUNT; i++)
        if (op.n > 0 && sv_is(op, OPS[i]))
            cmd = i;
    if (cmd == 0)
        return refuse_param(s, sv_from("command"), "expected_a_command");
    if (s->running)
        return refuse(s, DND_E_STATE, "decision_pending", 0, 0, 0);
    TRY(check_request(s, req, op));
    dnd_command c;
    TRY(build_command(s, req, cmd, &c));
    return dnd_preview(s, &c);
}

static void write_chances(jw *w, session *s)
{
    u32 n = 0;
    const dnd_chance *all = dnd_chances(s, &n);
    jw_key(w, "chances");
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        const dnd_chance *k = &all[i];
        jw_open(w, '{');
        JW_STR(w, "kind", k->kind);
        JW_INT(w, "who", k->who);
        if (k->against != 0)
            JW_INT(w, "against", k->against);
        JW_INT(w, "percent", k->percent);
        JW_INT(w, "advantage", k->advantage);
        JW_INT(w, "bonus", k->bonus);
        JW_INT(w, "target_number", k->target_number);
        write_def(w, s, "cause", k->cause);
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

// --- entry point -----------------------------------------------------------------------------------------------------
const char *dnd_call(dnd_session *s, const char *request, size_t len)
{
    jw w = {.alloc = &s->alloc, .out = s->json.data, .cap = s->json.cap};
    // Parsing uses an arena of its own: s->tmp belongs to the running command.
    arena mem;
    arena_init(&mem, &s->alloc);
    const json *req = json_parse(&mem, request, len);
    const sv op = req != nullptr && req->type == J_OBJ ? json_str(req, "op") : (sv){};
    jw_open(&w, '{');
    status st = DND_E_ARG;
    bool command = false;
    if (req == nullptr || op.n == 0) {
        st = mem.oom ? refuse(s, DND_E_NOMEM, "out_of_memory", 0, 0, 0)
                     : refuse(s, DND_E_ARG, req == nullptr ? "malformed_json" : "missing_op", 0, 0, 0);
        JW_STR(&w, "status", dnd_status_name(st));
        write_error(&w, s);
    } else {
        u32 cmd = 0;
        for (u32 i = 1; i < DND_CMD_COUNT; i++)
            if (sv_is(op, OPS[i]))
                cmd = i;
        command = cmd != 0 || sv_is(op, "answer") || sv_is(op, "cancel");
        const status fits = check_request(s, req, op);
        if (fits != DND_OK) {
            st = fits;
        } else if (sv_is(op, "answer")) {
            const json *v = json_get(req, "value");
            i64 values[256];
            u32 n = 0;
            const dnd_decision *d = dnd_pending(s);
            if (d == nullptr)
                st = refuse(s, DND_E_STATE, "nothing_to_answer", 0, 0, 0);
            else if (in_turn(v) || !parse_answer(s, d, answer_text(s, v), values, countof(values), &n))
                st = refuse(s, DND_E_ARG, "invalid_answer", d->def, d->entity, 0);
            else
                st = dnd_answer(s, values, n);
        } else if (sv_is(op, "preview")) {
            command = true;
            st = preview(s, json_get(req, "command"));
        } else if (sv_is(op, "cancel")) {
            st = dnd_cancel(s);
        } else if (cmd != 0) {
            dnd_command c;
            if (s->running) {
                st = refuse(s, DND_E_STATE, "decision_pending", 0, 0, 0);
            } else {
                st = build_command(s, req, cmd, &c);
                if (st != DND_OK && s->tmp.oom)
                    st = refuse(s, DND_E_NOMEM, "out_of_memory", 0, 0, 0);
                if (st == DND_OK)
                    st = dnd_submit(s, &c);
            }
        } else {
            st = run_query(s, req, op, &w);
        }
        JW_STR(&w, "status", dnd_status_name(st));
        if (st < 0)
            write_error(&w, s);
        if (command) {
            write_events(&w, s);
            write_decision(&w, s);
        }
        if (sv_is(op, "preview") && st == DND_OK)
            write_chances(&w, s);
    }
    jw_close(&w, '}');
    arena_free(&mem);
    s->json.data = w.out;
    s->json.cap = w.cap;
    s->json.len = w.len;
    return w.oom || w.out == nullptr ? "{\"status\":\"out_of_memory\"}" : w.out;
}
