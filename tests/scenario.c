// Runs scenario files: games written down as JSON requests with expectations in between.
//
//   scenario [--transcript OUT] [-v] [--on hex|hex_flat|free] [--bg3_house] FILE...
//
// With --on, maps of squares become maps of hexagons, or free ones five times as large. Many a distance is another one
// there, so nobody looks at the expectations; but no script may fail, whatever comes of the requests. The same goes for
// --bg3_house, which plays the files by the bundled house rules.
//
// Each file starts from a fresh session, and every request has to leave a sound state behind. Lines are
//   # comment
//   rules bg3_house                    the bundled house rules hold in this file; before anything else
//   | monster ...                 content of the file's own, on top of all that; before the first request
//   seed N                        start over with other dice
//   {"op":...}                    a request; it must succeed unless an expectation follows
//   @name {"op":"spawn",...}      the same, and $name stands for the creature or item it added
//   auto {"op":...}               open questions get the first possible answer ("no" to yes/no)
//   eager {"op":...}              the same, but it says yes, takes what may be taken and as much as possible
//   dice 15 4 3                   results of the next dice, instead of any that are left over
//   reload                        saves the game and goes on in a new session that loaded it
//   mark, back                    remembers this moment, returns to it as often as one likes
//   = {...}                       the last response contains this (objects may have more members)
//   + type {...}                  the last response has an event of this type with these members
//   - type {...}                  ... has no such event
// $last is the id of the latest effect or zone. Numbers in expectations may be "3..8" or "!0", words "!ok".
#include "base/json.h"
#include "engine/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct variable {
    char name[32];
    i64 value;
} variable;

typedef struct runner {
    const dnd_content *db;
    dnd_session *s;
    const char *file;
    int line, checks, failures;
    bool verbose, keep_going;
    const char *grid; // --on
    bool bg3_house;        // --bg3_house
    bool loose;       // either of them: the expectations don't count
    jw wider;         // the request as it is made there
    FILE *transcript;
    variable vars[128];
    u32 n_vars;
    char *response; // copy of the last one
    void *marked;   // saved game to go back to
    usize marked_len;
    bool unchecked; // it failed and nobody has said that this was expected
    bool serious;   // even --on doesn't excuse this
    arena mem;
    const json *last;
    const json *earlier[512]; // responses before it that belong to the same `auto` request
    u32 n_earlier;
} runner;

static void failed(runner *r, const char *what, const char *detail)
{
    if (r->loose && !r->serious)
        return;
    r->failures++;
    fprintf(stderr, "%s:%d: %s: %s\n", r->file, r->line, what, detail);
    if (r->response != nullptr)
        fprintf(stderr, "    last response: %.900s\n", r->response);
}

static void bind(runner *r, const char *name, i64 value)
{
    for (u32 i = 0; i < r->n_vars; i++)
        if (strcmp(r->vars[i].name, name) == 0) {
            r->vars[i].value = value;
            return;
        }
    if (r->n_vars < countof(r->vars)) {
        snprintf(r->vars[r->n_vars].name, sizeof r->vars[0].name, "%s", name);
        r->vars[r->n_vars++].value = value;
    }
}

// Replaces $name, also within quotes: "$ogre" becomes 3.
static bool expand(runner *r, const char *in, char *out, usize cap)
{
    usize n = 0;
    while (*in != '\0' && n + 24 < cap) {
        const bool quoted = in[0] == '"' && in[1] == '$';
        if (*in != '$' && !quoted) {
            out[n++] = *in++;
            continue;
        }
        const char *p = in + 1 + quoted;
        char name[32] = {};
        for (u32 i = 0; (*p == '_' || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) && i < 31; i++)
            name[i] = *p++;
        bool found = false;
        for (u32 i = 0; i < r->n_vars; i++)
            if (strcmp(r->vars[i].name, name) == 0) {
                n += (usize)snprintf(out + n, cap - n, "%lld", (long long)r->vars[i].value);
                found = true;
            }
        if (!found) {
            failed(r, "unknown name", name);
            return false;
        }
        in = p + (quoted && *p == '"');
    }
    out[n] = '\0';
    return true;
}

// --- matching --------------------------------------------------------------------------------------------------------
static bool number_fits(const char *want, u32 n, i64 v)
{
    char buf[64];
    snprintf(buf, sizeof buf, "%.*s", (int)n, want);
    const char *dots = strstr(buf, "..");
    if (buf[0] == '!')
        return v != strtoll(buf + 1, nullptr, 10);
    if (dots == nullptr)
        return false;
    return v >= strtoll(buf, nullptr, 10) && v <= strtoll(dots + 2, nullptr, 10);
}

static char mismatch[256]; // where the latest comparison failed

static bool differs(const char *path, const json *have, const json *want)
{
    char h[64] = "something else", w[64] = "something else";
    const json *const side[] = {have, want};
    char *const text[] = {h, w};
    for (u32 i = 0; i < 2; i++)
        if (side[i] == nullptr)
            snprintf(text[i], 64, "nothing");
        else if (side[i]->type == J_NUM || side[i]->type == J_BOOL)
            snprintf(text[i], 64, "%lld", (long long)side[i]->num);
        else if (side[i]->type == J_STR)
            snprintf(text[i], 64, "%.*s", (int)umin(side[i]->str.n, 40), side[i]->str.p);
    snprintf(mismatch, sizeof mismatch, "%s is %s, not %s", path, h, w);
    return false;
}

static bool contains(const json *have, const json *want, const char *path)
{
    if (have == nullptr)
        return want->type == J_NULL || (want->type == J_BOOL && want->num == 0) // false is left out
                   ? true
                   : differs(path, have, want);
    if (want->type == J_STR && have->type == J_NUM)
        return number_fits(want->str.p, want->str.n, have->num) || differs(path, have, want);
    if (have->type != want->type)
        return differs(path, have, want);
    char inner[160];
    switch (want->type) {
    case J_NUM:
    case J_BOOL: return have->num == want->num || differs(path, have, want);
    case J_STR:
        if (want->str.n > 1 && want->str.p[0] == '!') // anything but this
            return !sv_eq(have->str, (sv){want->str.p + 1, want->str.n - 1}) || differs(path, have, want);
        return sv_eq(have->str, want->str) || differs(path, have, want);
    case J_OBJ:
        for (const json *m = want->child; m != nullptr; m = m->next) {
            char key[64];
            snprintf(key, sizeof key, "%.*s", (int)m->key.n, m->key.p);
            snprintf(inner, sizeof inner, "%s.%s", path, key);
            if (!contains(json_get(have, key), m, inner))
                return false;
        }
        return true;
    case J_ARR: // every element wanted is somewhere in the array
        for (const json *m = want->child; m != nullptr; m = m->next) {
            bool found = false;
            snprintf(inner, sizeof inner, "%s[]", path);
            for (const json *h = have->child; h != nullptr && !found; h = h->next)
                found = contains(h, m, inner);
            if (!found) {
                if (have->child == nullptr)
                    snprintf(mismatch, sizeof mismatch, "%s is empty", path);
                return false;
            }
        }
        return want->child != nullptr || have->child == nullptr || differs(path, have, nullptr); // []: nothing at all
    default: return true;
    }
}

static const json *find_event(const runner *r, const char *type, const json *want)
{
    for (u32 i = 0; i <= r->n_earlier; i++) {
        const json *from = i < r->n_earlier ? r->earlier[i] : r->last;
        const json *events = from != nullptr ? json_get(from, "events") : nullptr;
        for (const json *e = events != nullptr ? events->child : nullptr; e != nullptr; e = e->next)
            if (sv_is(json_str(e, "type"), type) && (want == nullptr || contains(e, want, type)))
                return e;
    }
    return nullptr;
}

// --- requests --------------------------------------------------------------------------------------------------------
static void settle_last(runner *r)
{
    if (r->unchecked)
        failed(r, "request failed", "");
    r->unchecked = false;
}

static bool pending(const runner *r)
{
    return r->last != nullptr && sv_is(json_str(r->last, "status"), "pending");
}

static void default_answer(runner *r, bool eager);

// Where a square was there are five times five feet now.
static void write_place(jw *w, const json *p, i64 dx, i64 dy) // [x, y, z, map]
{
    jw_open(w, '[');
    i32 i = 0;
    for (const json *v = p->child; v != nullptr && i < 4; v = v->next, i++)
        jw_int(w, i == 0 ? 5 * v->num + 2 + dx : i == 1 ? 5 * v->num + 2 + dy : i == 2 ? 5 * v->num : v->num);
    jw_close(w, ']');
}

static bool is_one_of(sv key, const char *const *names, u32 n)
{
    for (u32 i = 0; i < n; i++)
        if (sv_is(key, names[i]))
            return true;
    return false;
}

static void write_wider(jw *w, const json *v, sv op)
{
    static const char *const places[] = {"at", "to", "point"}, *const lists[] = {"path", "cells"};
    const bool map = sv_is(op, "map"), ground = sv_is(op, "terrain");
    if (v->type == J_ARR && is_one_of(v->key, places, countof(places)) && v->child != nullptr &&
        v->child->type == J_NUM) {
        write_place(w, v, 0, 0);
    } else if (v->type == J_ARR && is_one_of(v->key, lists, countof(lists))) {
        jw_open(w, '[');
        for (const json *p = v->child; p != nullptr; p = p->next)
            for (i64 i = 0; i < (ground ? 25 : 1); i++) // the whole square, or its middle
                write_place(w, p, ground ? i % 5 - 2 : 0, ground ? i / 5 - 2 : 0);
        jw_close(w, ']');
    } else if (v->type == J_ARR || v->type == J_OBJ) {
        jw_open(w, v->type == J_ARR ? '[' : '{');
        if (map && v->key.n == 0)
            JW_STR(w, "grid", "free");
        for (const json *x = v->child; x != nullptr; x = x->next) {
            char key[64];
            snprintf(key, sizeof key, "%.*s", (int)x->key.n, x->key.p);
            if (v->type == J_OBJ)
                jw_key(w, key);
            write_wider(w, x, op);
        }
        jw_close(w, v->type == J_ARR ? ']' : '}');
    } else if (v->type == J_NUM) {
        const bool wider = (map && (sv_is(v->key, "width") || sv_is(v->key, "height"))) ||
                           (ground && sv_is(v->key, "height"));
        jw_int(w, wider ? 5 * v->num : v->num);
    } else if (v->type == J_STR) {
        jw_str(w, v->str);
    } else if (v->type == J_BOOL) {
        jw_bool(w, v->num != 0);
    } else {
        jw_null(w);
    }
}

static const char *on_free_ground(runner *r, const char *text)
{
    arena mem;
    arena_init(&mem, &r->s->alloc);
    char *copy = arena_array(&mem, char, strlen(text) + 1); // the tree points into it
    if (copy != nullptr)
        strcpy(copy, text);
    const json *req = copy != nullptr ? json_parse(&mem, copy, strlen(copy)) : nullptr;
    if (req != nullptr && req->type == J_OBJ && json_get(req, "grid") == nullptr) {
        r->wider.alloc = &r->s->alloc;
        r->wider.len = 0;
        r->wider.comma = false;
        write_wider(&r->wider, req, json_str(req, "op"));
        jw_raw(&r->wider, "", 1); // the end of the text
        text = r->wider.oom ? text : r->wider.out;
    }
    arena_free(&mem);
    return text;
}

static const char *on_other_grid(runner *r, const char *text)
{
    static char other[32'768];
    if (strcmp(r->grid, "free") == 0)
        return on_free_ground(r, text);
    if (strstr(text, "\"op\":\"map\"") == nullptr || strstr(text, "\"grid\"") != nullptr || text[0] != '{')
        return text;
    snprintf(other, sizeof other, "{\"grid\":\"%s\",%s", r->grid, text + 1);
    return other;
}

static void judge(runner *r)
{
    const char *fault = dnd_pending(r->s) == nullptr ? world_fault(&r->s->w, r->db) : nullptr;
    r->serious = true;
    if (fault != nullptr)
        failed(r, "the state is broken", fault);
    if (r->loose && r->last != nullptr && sv_is(json_str(r->last, "status"), "script_error"))
        failed(r, "script error", "");
    const json *error = r->loose && r->last != nullptr ? json_get(r->last, "error") : nullptr;
    if (error != nullptr && sv_is(json_str(error, "reason"), "no_such_map") && r->checks == 0)
        failed(r, "there is no map", "");
    r->serious = false;
}

static void send(runner *r, const char *text, bool same)
{
    settle_last(r);
    for (u32 i = 0; r->loose && !same && pending(r) && i < 500; i++)
        default_answer(r, true); // the answers in the file may be about something else
    if (r->grid != nullptr)
        text = on_other_grid(r, text);
    if (pending(r) && strstr(text, "\"answer\"") == nullptr && strstr(text, "\"cancel\"") == nullptr &&
        strstr(text, "_game\"") == nullptr)
        failed(r, "nobody answered the question before", text);
    const char *answer = dnd_call(r->s, text, strlen(text));
    if (r->verbose)
        printf("%s:%d> %s\n%s\n", r->file, r->line, text, answer);
    if (r->transcript != nullptr)
        fprintf(r->transcript, "%s\n%s\n", text, answer);
    free(r->response);
    r->response = malloc(strlen(answer) + 1);
    if (r->response == nullptr)
        exit(2);
    strcpy(r->response, answer);
    if (same) {
        if (r->n_earlier < countof(r->earlier))
            r->earlier[r->n_earlier++] = r->last;
    } else {
        arena_free(&r->mem);
        arena_init(&r->mem, &r->s->alloc);
        r->n_earlier = 0;
    }
    char *kept = arena_array(&r->mem, char, strlen(answer) + 1); // the tree points into the text
    if (kept == nullptr)
        exit(2);
    strcpy(kept, answer);
    r->last = json_parse(&r->mem, kept, strlen(kept));
    if (r->last == nullptr) {
        failed(r, "not JSON", "");
        return;
    }
    const sv status = json_str(r->last, "status");
    r->unchecked = !sv_is(status, "ok") && !sv_is(status, "pending");
    const json *events = json_get(r->last, "events");
    for (const json *e = events != nullptr ? events->child : nullptr; e != nullptr; e = e->next) {
        const sv type = json_str(e, "type");
        if (sv_is(type, "effect_gained"))
            bind(r, "last", json_int(e, "effect_id", 0));
        else if (sv_is(type, "zone_added"))
            bind(r, "last", json_int(e, "zone", 0));
    }
    judge(r);
}

static void request(runner *r, const char *text) { send(r, text, false); }

static void name_added(runner *r, const char *name)
{
    static const struct {
        const char *event, *id;
    } added[] = {{"entity_added", "who"}, {"item_gained", "gained"}, {"zone_added", "zone"}};
    const json *e = nullptr;
    for (usize i = 0; i < sizeof added / sizeof *added && e == nullptr; i++) {
        e = find_event(r, added[i].event, nullptr);
        if (e != nullptr)
            bind(r, name, json_int(e, added[i].id, 0));
    }
    if (e == nullptr)
        failed(r, "nothing was added for", name);
}

static void default_answer(runner *r, bool eager)
{
    const json *d = json_get(r->last, "decision");
    const sv kind = json_str(d, "kind");
    char text[2'048];
    usize n = (usize)snprintf(text, sizeof text, "{\"op\":\"answer\",\"value\":[");
    const i64 max = json_int(d, "max", 1);
    i64 min = json_int(d, "min", 0);
    if (sv_is(kind, "confirm")) {
        n += (usize)snprintf(text + n, sizeof text - n, eager ? "1" : "0");
    } else if (sv_is(kind, "number")) {
        n += (usize)snprintf(text + n, sizeof text - n, "%lld", (long long)(eager && max <= 60 ? max : min));
    } else if (sv_is(kind, "direction")) {
        n += (usize)snprintf(text + n, sizeof text - n, "1,0");
    } else if (sv_is(kind, "point")) {
        const json *p = json_get(d, "origin")->child;
        n += (usize)snprintf(text + n, sizeof text - n, "%lld,%lld,%lld", (long long)p->num,
                             (long long)p->next->num, (long long)p->next->next->num);
    } else {
        const json *o = json_get(d, "options") != nullptr ? json_get(d, "options")->child : nullptr;
        if (eager && min == 0 && max > 0)
            min = 1;
        for (i64 i = 0; i < min && n + 32 < sizeof text; i++, o = o != nullptr ? o->next : nullptr) {
            const i64 v = sv_is(kind, "entities") && o != nullptr ? json_int(o, "entity", 0)
                          : sv_is(kind, "dice")                   ? 1
                                                                  : i;
            n += (usize)snprintf(text + n, sizeof text - n, i > 0 ? ",%lld" : "%lld", (long long)v);
        }
    }
    snprintf(text + n, sizeof text - n, "]}");
    send(r, text, true);
}

static void restart(runner *r, u64 seed)
{
    settle_last(r);
    arena_free(&r->mem);
    dnd_session_destroy(r->s);
    r->last = nullptr;
    r->n_earlier = 0;
    r->n_vars = 0;
    const dnd_config cfg = {.seed = seed};
    if (dnd_session_create(r->db, &cfg, &r->s) != DND_OK)
        exit(2);
    arena_init(&r->mem, &r->s->alloc);
    if (r->transcript != nullptr)
        fprintf(r->transcript, "seed %llu\n", (unsigned long long)seed);
}

static void reload(runner *r)
{
    settle_last(r);
    const u64 before = dnd_state_hash(r->s);
    const char *save = "{\"op\":\"save_game\"}";
    const char *answer = dnd_call(r->s, save, strlen(save));
    const json *root = json_parse(&r->mem, answer, strlen(answer));
    const sv data = root != nullptr ? json_str(root, "data") : (sv){};
    const usize cap = data.n + 64;
    char *load = malloc(cap);
    if (load == nullptr)
        exit(2);
    snprintf(load, cap, "{\"op\":\"load_game\",\"data\":\"%.*s\"}", (int)data.n, data.p);
    if (r->transcript != nullptr)
        fprintf(r->transcript, "reload\n");
    dnd_session *fresh = nullptr;
    const dnd_config cfg = {.seed = 4'711};
    if (dnd_session_create(r->db, &cfg, &fresh) != DND_OK)
        exit(2);
    const char *result = dnd_call(fresh, load, strlen(load));
    if (strstr(result, "\"status\":\"ok\"") == nullptr && strstr(result, "\"status\":\"pending\"") == nullptr)
        failed(r, "cannot load the game", result);
    else if (dnd_state_hash(fresh) != before)
        failed(r, "the loaded game differs", "");
    free(load);
    // What the last response said still stands, but its memory belongs to the old session.
    arena_free(&r->mem);
    dnd_session_destroy(r->s);
    r->s = fresh;
    arena_init(&r->mem, &r->s->alloc);
    r->n_earlier = 0;
    r->last = r->response != nullptr ? json_parse(&r->mem, r->response, strlen(r->response)) : nullptr;
}

static void mark(runner *r)
{
    settle_last(r);
    usize need = 0;
    if (dnd_save(r->s, nullptr, 0, &need) != DND_OK && need == 0)
        exit(2);
    free(r->marked);
    r->marked = malloc(need);
    if (r->marked == nullptr || dnd_save(r->s, r->marked, need, &r->marked_len) != DND_OK)
        failed(r, "cannot save the game", "");
    if (r->transcript != nullptr)
        fprintf(r->transcript, "mark\n");
}

static void back(runner *r)
{
    settle_last(r);
    if (r->marked == nullptr || dnd_load(r->s, r->marked, r->marked_len) != DND_OK)
        failed(r, "nothing to go back to", "");
    r->last = nullptr;
    r->n_earlier = 0;
    if (r->transcript != nullptr)
        fprintf(r->transcript, "back\n");
}

static void expect(runner *r, const char *text)
{
    const char sign = text[0];
    text++;
    while (*text == ' ')
        text++;
    char type[48] = {};
    if (sign != '=')
        for (u32 i = 0; *text != '\0' && *text != ' ' && i < 47; i++)
            type[i] = *text++;
    arena mem;
    arena_init(&mem, &r->s->alloc);
    const json *want = nullptr;
    while (*text == ' ')
        text++;
    if (*text != '\0' && (want = json_parse(&mem, text, strlen(text))) == nullptr)
        failed(r, "malformed expectation", text);
    r->checks++;
    if (sign == '=') {
        if (want != nullptr && !contains(r->last, want, ""))
            failed(r, "expected", mismatch);
        r->unchecked = false;
    } else {
        settle_last(r);
        snprintf(mismatch, sizeof mismatch, "%s", type);
        const bool found = find_event(r, type, want) != nullptr;
        if (found != (sign == '+'))
            failed(r, sign == '+' ? "expected event" : "unexpected event", found ? type : mismatch);
    }
    arena_free(&mem);
}

// The SRD, the house rules if they are wanted and, if there is any, the content that comes with the file.
static dnd_content *compile(const char *name, bool bg3_house, const char *pack, usize len)
{
    dnd_content *db = nullptr;
    if (dnd_content_create(nullptr, &db) != DND_OK || dnd_content_add_srd(db) != DND_OK ||
        (bg3_house && dnd_content_add_bg3_house(db) != DND_OK) ||
        (len > 0 && dnd_content_add(db, name, pack, len) != DND_OK) || dnd_content_link(db) != DND_OK) {
        for (uint32_t i = 0; i < dnd_content_diagnostic_count(db); i++) {
            const dnd_diagnostic d = dnd_content_diagnostic(db, i);
            fprintf(stderr, "%s:%u:%u: %s\n", d.file, d.line, d.column, d.message);
        }
        exit(2);
    }
    return db;
}

// Lines that start with "| ", without that, and whether the house rules are asked for.
static char *read_pack(FILE *f, usize *len, bool *bg3_house)
{
    static char line[16'384];
    char *pack = nullptr;
    *len = 0;
    while (fgets(line, sizeof line, f) != nullptr) {
        const usize n = strlen(line);
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        if (strncmp(line, "rules bg3_house", 15) == 0) {
            *bg3_house = true;
            continue;
        }
        if (line[0] != '|')
            break;
        const usize skip = line[1] == ' ' ? 2 : 1;
        pack = realloc(pack, *len + n);
        if (pack == nullptr)
            exit(2);
        memcpy(pack + *len, line + skip, n - skip);
        *len += n - skip;
    }
    rewind(f);
    return pack;
}

static void run_file(runner *r, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == nullptr) {
        fprintf(stderr, "%s: cannot open\n", path);
        exit(2);
    }
    r->file = path;
    r->line = 0;
    usize pack_len = 0;
    bool bg3_house = r->bg3_house;
    char *pack = read_pack(f, &pack_len, &bg3_house);
    const dnd_content *usual = r->db;
    const char *name = strrchr(path, '/') != nullptr ? strrchr(path, '/') + 1 : path;
    const bool usual_rules = bg3_house == r->bg3_house;
    dnd_content *own = pack != nullptr || !usual_rules ? compile(name, bg3_house, pack, pack_len) : nullptr;
    if (own != nullptr) {
        r->db = own;
        if (r->transcript != nullptr && bg3_house)
            fprintf(r->transcript, "rules bg3_house\n");
        if (r->transcript != nullptr) {
            jw w = {.alloc = &r->s->alloc};
            jw_str(&w, (sv){pack, (u32)pack_len});
            fprintf(r->transcript, "pack %.*s\n", (int)w.len, w.out);
            mem_free(w.alloc, w.out, w.cap);
        }
    }
    restart(r, 1);
    static char raw[16'384], line[32'768];
    const int before = r->failures;
    // The first failure is the telling one: what follows usually fails because of it.
    while ((r->failures == before || r->keep_going) && fgets(raw, sizeof raw, f) != nullptr) {
        r->line++;
        raw[strcspn(raw, "\r\n")] = '\0';
        const char *p = raw;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0' || *p == '#' || *p == '|' || strncmp(p, "rules ", 6) == 0)
            continue;
        if (strncmp(p, "seed ", 5) == 0) {
            restart(r, strtoull(p + 5, nullptr, 10));
            continue;
        }
        if (strcmp(p, "reload") == 0) {
            reload(r);
            continue;
        }
        if (strcmp(p, "mark") == 0 || strcmp(p, "back") == 0) {
            (*p == 'm' ? mark : back)(r);
            continue;
        }
        if (!expand(r, p, line, sizeof line))
            continue;
        p = line;
        if (strncmp(p, "dice ", 5) == 0) {
            static char cmd[4'096];
            request(r, "{\"op\":\"force_dice\",\"dice_results\":[]}");
            int n = snprintf(cmd, sizeof cmd, "{\"op\":\"force_dice\",\"dice_results\":[");
            char *end = line + 5;
            for (bool first = true; *end != '\0'; first = false) {
                const long v = strtol(end, &end, 10);
                n += snprintf(cmd + n, sizeof cmd - (usize)n, first ? "%ld" : ",%ld", v);
                while (*end == ' ')
                    end++;
            }
            snprintf(cmd + n, sizeof cmd - (usize)n, "]}");
            request(r, cmd);
        } else if (*p == '=' || *p == '+' || *p == '-') {
            expect(r, p);
        } else {
            char name[32] = {};
            if (*p == '@') {
                p++;
                for (u32 i = 0; *p != '\0' && *p != ' ' && i < 31; i++)
                    name[i] = *p++;
                while (*p == ' ')
                    p++;
            }
            const bool eager = strncmp(p, "eager ", 6) == 0, automatic = eager || strncmp(p, "auto ", 5) == 0;
            request(r, eager ? p + 6 : automatic ? p + 5 : p);
            for (u32 i = 0; automatic && pending(r) && i < 500; i++)
                default_answer(r, eager);
            if (name[0] != '\0')
                name_added(r, name);
        }
    }
    settle_last(r);
    fclose(f);
    if (own != nullptr) {
        r->db = usual;
        restart(r, 1);
        dnd_content_destroy(own);
        free(pack);
    }
}

int main(int argc, char **argv)
{
    bool bg3_house = false;
    for (int i = 1; i < argc; i++)
        bg3_house |= strcmp(argv[i], "--bg3_house") == 0;
    dnd_content *db = compile("", bg3_house, nullptr, 0);
    runner r = {.db = db, .bg3_house = bg3_house, .loose = bg3_house};
    const dnd_config cfg = {.seed = 1};
    if (dnd_session_create(db, &cfg, &r.s) != DND_OK)
        return 2;
    arena_init(&r.mem, &r.s->alloc);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0) {
            r.verbose = true;
        } else if (strcmp(argv[i], "-k") == 0) {
            r.keep_going = true;
        } else if (strcmp(argv[i], "--on") == 0 && i + 1 < argc) {
            r.grid = argv[++i];
            r.loose = true;
        } else if (strcmp(argv[i], "--bg3_house") == 0) {
            continue;
        } else if (strcmp(argv[i], "--transcript") == 0 && i + 1 < argc) {
            r.transcript = fopen(argv[++i], "wb");
        } else {
            const int before = r.failures;
            run_file(&r, argv[i]);
            printf("%s %s\n", r.failures == before ? "ok  " : "FAIL", argv[i]);
        }
    }
    if (r.transcript != nullptr)
        fclose(r.transcript);
    arena_free(&r.mem);
    if (r.wider.out != nullptr)
        mem_free(&r.s->alloc, r.wider.out, r.wider.cap);
    dnd_session_destroy(r.s);
    dnd_content_destroy(db);
    free(r.response);
    free(r.marked);
    printf("%d checks, %d failures\n", r.checks, r.failures);
    return r.failures == 0 ? 0 : 1;
}
