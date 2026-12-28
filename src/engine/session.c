// Command execution: snapshot, run, replay after decisions, commit or roll back.
#include "engine/session.h"

// --- refusals and output ---------------------------------------------------------------------------------------------
status refuse(session *s, status code, const char *key, def_id def, ent_id who, i32 value)
{
    if (s->broken)
        return code; // the broken script is what has to be reported
    s->err_key = key;
    s->err_def = def;
    s->err_ent = who;
    s->err_value = value;
    s->err_line = 0;
    s->err_param = nullptr;
    return code;
}

void *new_row(session *s, enum table_id t)
{
    void *p = row_new(&s->w, t);
    if (p == nullptr)
        s->full_table = t;
    return p;
}

void emit_event(session *s, const dnd_event *ev)
{
    const dnd_allocator *a = &s->alloc;
    s->changes++; // everything that changes is told, so whatever depends on it has to be looked at again
    dnd_event e = *ev;
    e.serial = s->events.len + 1;
    // Breakdown and dice are copied; while the buffers may still move, pointers hold offsets.
    const u32 term_at = s->terms.len, roll_at = s->rolls.len, run_at = s->runs.len;
    for (u32 i = 0; i < ev->term_count; i++)
        if (vec_push(a, &s->terms, ev->terms[i]) != DND_OK)
            s->oom = true;
    for (u32 i = 0; i < ev->roll_count; i++)
        if (vec_push(a, &s->rolls, ev->rolls[i]) != DND_OK)
            s->oom = true;
    for (u32 i = 0; i < ev->run_count; i++)
        if (vec_push(a, &s->runs, ev->runs[i]) != DND_OK)
            s->oom = true;
    const event_slot slot = {.ev = e, .term_at = term_at, .roll_at = roll_at, .run_at = run_at};
    if (vec_push(a, &s->events, slot) != DND_OK)
        s->oom = true;
}

void note(session *s, ent_id who, const char *key, def_id rule, i32 value)
{
    EMIT(s, NOTE, note, rule, .who = who, .key = key, .rule = rule, .value = value);
}

const char *session_text(session *s, sv text)
{
    char *copy = arena_alloc(&s->tmp, text.n + 1, 1);
    if (copy == nullptr) {
        s->oom = true;
        return "";
    }
    if (text.n > 0)
        copy_bytes(copy, text.p, text.n);
    return copy;
}

i32 option(session *s, const char *id)
{
    const def_id d = db_find(s->db, K_OPTION, id);
    return d != 0 ? s->w.hdr->options[db_index(s->db, d)] : 0;
}

// --- command storage: a pending command must survive its caller ------------------------------------------------------
static usize aligned(usize n) { return (n + 7) & ~(usize)7; }

static status store_command(session *s, const dnd_command *c)
{
    usize need = aligned(sizeof(u32) * c->target_count) + aligned(sizeof(dnd_point) * c->path_count) +
                 aligned(sizeof(dnd_preset) * c->preset_count) + (c->text != nullptr ? cstr_len(c->text) + 1 : 0);
    for (u32 i = 0; i < c->preset_count; i++)
        need += cstr_len(c->presets[i].prompt) + cstr_len(c->presets[i].value) + 2 + sizeof *s->cmd.asked;
    if (need > s->cmd.cap) {
        void *p = mem_realloc(&s->alloc, s->cmd.blob, s->cmd.cap, need);
        if (p == nullptr)
            return DND_E_NOMEM;
        s->cmd.blob = p;
        s->cmd.cap = need;
    }
    s->cmd.c = *c;
    u8 *at = s->cmd.blob;
    if (c->target_count > 0) {
        copy_bytes(at, c->targets, sizeof(u32) * c->target_count);
        s->cmd.c.targets = (const u32 *)(const void *)at;
        at += aligned(sizeof(u32) * c->target_count);
    }
    if (c->path_count > 0) {
        copy_bytes(at, c->path, sizeof(dnd_point) * c->path_count);
        s->cmd.c.path = (const dnd_point *)(const void *)at;
        at += aligned(sizeof(dnd_point) * c->path_count);
    }
    dnd_preset *presets = (dnd_preset *)(void *)at;
    if (c->preset_count > 0) {
        s->cmd.c.presets = presets;
        at += aligned(sizeof(dnd_preset) * c->preset_count);
    }
    char *text = (char *)at;
    if (c->text != nullptr) {
        const u32 n = cstr_len(c->text) + 1;
        copy_bytes(text, c->text, n);
        s->cmd.c.text = text;
        text += n;
    }
    for (u32 i = 0; i < c->preset_count; i++) {
        const u32 a = cstr_len(c->presets[i].prompt) + 1, b = cstr_len(c->presets[i].value) + 1;
        copy_bytes(text, c->presets[i].prompt, a);
        copy_bytes(text + a, c->presets[i].value, b);
        presets[i] = (dnd_preset){text, text + a};
        text += a + b;
    }
    s->cmd.asked = (u8 *)text;
    return DND_OK;
}

// --- the replay loop -------------------------------------------------------------------------------------------------
// Before every command, every repetition of it and every question.
void refuel(session *s)
{
    s->fuel = COMMAND_FUEL;
    s->depth = 0;
    s->broken = false;
    s->hooks = nullptr;
    s->open = nullptr;
}

static void begin_run(session *s)
{
    s->decision_no = 0;
    s->stretch_event = 0;
    if (s->cmd.c.preset_count > 0)
        memset(s->cmd.asked, 0, s->cmd.c.preset_count);
    s->events.len = 0;
    s->terms.len = 0;
    s->rolls.len = 0;
    s->runs.len = 0;
    s->contacts.len = s->touched.len = 0;
    s->reacting = false;
    s->chances.len = 0;
    s->scratch_top = 0;
    refuel(s);
    s->has_pending = false;
    s->err_key = nullptr;
    s->err_param = nullptr;
    s->err_line = 0;
    arena_free(&s->tmp);
}

static status run_command(session *s)
{
    for (;;) {
        begin_run(s);
        status st = execute(s, &s->cmd.c);
        if (s->oom) {
            s->oom = false;
            st = DND_E_NOMEM;
        }
        if (s->broken && st != DND_E_CAPACITY)
            st = DND_E_SCRIPT;
        s->broken = false;
        if (st == DND_OK) {
            s->running = false;
            return DND_OK;
        }
        if (st == DND_PENDING)
            return DND_PENDING; // the half-finished state stays visible to queries
        world_copy(&s->w, &s->base);
        if (st == DND_E_CAPACITY) { // a table is full: enlarge it and repeat, recorded answers included
            status g = world_grow(&s->w, &s->alloc, s->full_table);
            if (g == DND_OK)
                g = world_grow(&s->base, &s->alloc, s->full_table);
            if (g == DND_OK)
                continue;
            st = g;
        }
        s->running = s->has_pending = false;
        s->events.len = 0;
        s->delivered = 0;
        return st;
    }
}

static status start_command(session *s, const dnd_command *c)
{
    if (s == nullptr || c == nullptr || c->type == DND_CMD_NONE || c->type >= DND_CMD_COUNT)
        return DND_E_ARG;
    if (s->running)
        return refuse(s, DND_E_STATE, "decision_pending", 0, 0, 0);
    TRY(store_command(s, c));
    s->answers.len = 0;
    s->answer_end.len = 0;
    s->delivered = 0;
    s->running = true;
    s->shoving = 0;
    s->potency = 0;
    world_copy(&s->base, &s->w);
    s->error = run_command(s);
    return s->error;
}

dnd_status dnd_submit(dnd_session *s, const dnd_command *c) { return start_command(s, c); }

dnd_status dnd_preview(dnd_session *s, const dnd_command *c)
{
    if (s == nullptr || c == nullptr)
        return DND_E_ARG;
    const bool idle = !s->running;
    s->foresees = idle;
    s->foreseer = c->actor;
    const status st = start_command(s, c);
    s->foresees = false;
    if (idle && st == DND_OK)
        world_copy(&s->w, &s->base); // as if nothing had happened
    return st;
}

const dnd_chance *dnd_chances(const dnd_session *s, uint32_t *count)
{
    *count = s != nullptr ? s->chances.len : 0;
    return *count > 0 ? s->chances.data : nullptr;
}

status resume_command(session *s, const dnd_command *c, const i64 *answers, u32 n_answers, const u32 *ends,
                      u32 n_ends)
{
    TRY(store_command(s, c));
    s->answers.len = s->answer_end.len = 0;
    for (u32 i = 0; i < n_answers; i++)
        TRY(vec_push(&s->alloc, &s->answers, answers[i]));
    for (u32 i = 0; i < n_ends; i++) {
        if (ends[i] > n_answers || (i > 0 && ends[i] < ends[i - 1]))
            return DND_E_FORMAT;
        TRY(vec_push(&s->alloc, &s->answer_end, ends[i]));
    }
    s->running = true;
    s->shoving = 0;
    s->potency = 0;
    s->delivered = 0;
    s->resumed = true;
    s->error = run_command(s);
    s->resumed = false;
    return s->error == DND_PENDING ? DND_OK : s->error;
}

const dnd_decision *dnd_pending(const dnd_session *s)
{
    return s != nullptr && s->has_pending ? &s->pending : nullptr;
}

// Without a height, a point lies on the ground.
point answer_point(session *s, const dnd_decision *d, const i64 *v, u32 n)
{
    point p = {.x = (i16)v[0], .y = (i16)v[1], .map = d->origin.map};
    p.corner = n > 3 ? corner_named(grid_of(&s->w, p.map), v[3]) : 0;
    p.z = (i16)(n > 2 ? v[2] : height_at(s, p));
    return p;
}

static bool point_fits(session *s, const dnd_decision *d, const i64 *v, u32 n)
{
    for (u32 i = 0; i < n; i++)
        if (v[i] < INT16_MIN || v[i] > INT16_MAX)
            return false;
    const point p = answer_point(s, d, v, n);
    if (p.x == d->origin.x && p.y == d->origin.y && p.z == d->origin.z)
        return true; // staying put is always possible
    if (p.map != 0 && p.map != MAP_ELSEWHERE && map_cell(&s->w, p.map, p.x, p.y) == nullptr)
        return false;
    ent *e = E(s, d->entity), *from = d->subject != 0 ? E(s, d->subject) : e; // where a creature is to be moved
    if (e == nullptr || from == nullptr)
        return true;
    return (d->range == RANGE_UNLIMITED || distance_point(s, from, p) <= d->range) &&
           (!d->in_sight || can_see_point(s, e, p) || can_see_point(s, from, p));
}

bool answer_fits(session *s, const dnd_decision *d, const i64 *v, u32 n)
{
    switch (d->kind) {
    case DND_DECIDE_CONFIRM: return n == 1 && (v[0] == 0 || v[0] == 1);
    case DND_DECIDE_NUMBER: return n == 1 && v[0] >= d->min && v[0] <= d->max;
    case DND_DECIDE_POINT: return n >= 2 && n <= 4 && point_fits(s, d, v, n);
    case DND_DECIDE_DIRECTION: return n == 2 && (v[0] != 0 || v[1] != 0);
    case DND_DECIDE_DICE:
        for (u32 i = 0; i < n; i++)
            if (v[i] < 1 || v[i] > d->max)
                return false;
        return n == (u32)d->min;
    case DND_DECIDE_OPTION:
    case DND_DECIDE_ENTITIES:
        if ((i32)n < d->min || (i32)n > d->max)
            return false;
        for (u32 i = 0; i < n; i++) {
            bool found = false;
            for (u32 k = 0; k < d->option_count && !found; k++)
                found = d->kind == DND_DECIDE_OPTION ? v[i] == k : (dnd_id)v[i] == d->options[k].entity;
            for (u32 k = 0; k < i && !d->repeat; k++)
                found &= v[k] != v[i];
            if (!found)
                return false;
        }
        return true;
    default: return false;
    }
}

static status record_answer(session *s, const i64 *v, u32 n)
{
    for (u32 i = 0; i < n; i++)
        TRY(vec_push(&s->alloc, &s->answers, v[i]));
    return vec_push(&s->alloc, &s->answer_end, s->answers.len);
}

dnd_status dnd_answer(dnd_session *s, const int64_t *values, uint32_t count)
{
    if (s == nullptr || !s->has_pending)
        return DND_E_STATE;
    if (!answer_fits(s, &s->pending, values, count))
        return refuse(s, DND_E_ARG, "invalid_answer", s->pending.def, s->pending.entity, (i32)count);
    TRY(record_answer(s, values, count));
    world_copy(&s->w, &s->base);
    s->error = run_command(s);
    return s->error;
}

dnd_status dnd_cancel(dnd_session *s)
{
    if (s == nullptr || !s->running)
        return DND_E_STATE;
    world_copy(&s->w, &s->base);
    begin_run(s);
    s->running = false;
    s->delivered = 0;
    return DND_OK;
}

bool dnd_next_event(dnd_session *s, dnd_event *out)
{
    if (s == nullptr || s->delivered >= s->events.len)
        return false;
    const event_slot *e = &s->events.data[s->delivered++];
    *out = e->ev;
    out->terms = e->ev.term_count > 0 ? &s->terms.data[e->term_at] : nullptr;
    out->rolls = e->ev.roll_count > 0 ? &s->rolls.data[e->roll_at] : nullptr;
    out->runs = e->ev.run_count > 0 ? &s->runs.data[e->run_at] : nullptr;
    return true;
}

dnd_error dnd_last_error(const dnd_session *s)
{
    return (dnd_error){.status = s->error, .reason = s->err_key != nullptr ? s->err_key : "",
                       .def = s->err_def, .entity = s->err_ent, .value = s->err_value,
                       .file = s->err_line != 0 && s->err_file < s->db->files.len
                                   ? db_str(s->db, s->db->files.data[s->err_file].name)
                                   : "",
                       .line = s->err_line};
}

// --- decisions -------------------------------------------------------------------------------------------------------
// "sorcerer.metamagic.quickened_spell" also goes by "quickened_spell".
static const char *last_part(const char *id)
{
    const char *tail = id;
    for (const char *p = id; *p != '\0'; p++)
        if (*p == '.')
            tail = p + 1;
    return tail;
}

static i32 match_label(const dnd_decision *d, sv word, const dnd_content *db)
{
    for (u32 pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < d->option_count; i++) {
            const char *label = d->options[i].label, *id = d->options[i].def != 0 ? db_id(db, d->options[i].def)
                : label;
            if (sv_is(word, pass == 0 ? label : last_part(label)) || sv_is(word, pass == 0 ? id : last_part(id)))
                return (i32)i;
        }
    return -1;
}

static bool parse_int(sv w, i64 *out)
{
    const bool neg = w.n > 0 && w.p[0] == '-';
    i64 v = 0;
    if (w.n == neg)
        return false;
    for (u32 i = neg; i < w.n; i++) {
        if (w.p[i] < '0' || w.p[i] > '9')
            return false;
        v = v * 10 + (w.p[i] - '0');
    }
    *out = neg ? -v : v;
    return true;
}

static i32 option_with_id(const dnd_decision *d, i64 id)
{
    for (u32 i = 0; i < d->option_count; i++)
        if (d->options[i].item == id || d->options[i].entity == id)
            return (i32)i;
    return -1;
}

// Turns "yes", "3", "fire_bolt,light", "2,2,5", "Ann" (a creature among those offered) or "#17" (the option for item
// or creature 17) into answer values. A semicolon ends the answer.
bool parse_answer(session *s, const dnd_decision *d, const char *text, i64 *out, u32 cap, u32 *n)
{
    *n = 0;
    const char *p = text;
    while (*p != '\0' && *p != ';') {
        while (*p == ',' || *p == ' ')
            p++;
        const char *start = p;
        while (*p != '\0' && *p != ',' && *p != ';')
            p++;
        sv w = {start, (u32)(p - start)};
        while (w.n > 0 && w.p[w.n - 1] == ' ')
            w.n--;
        if (w.n == 0)
            continue;
        if (*n == cap)
            return false;
        i64 v = 0;
        const i32 label = d->kind == DND_DECIDE_OPTION ? match_label(d, w, s->db) : -1;
        if (label >= 0)
            v = label;
        else if (d->kind == DND_DECIDE_ENTITIES && !parse_int(w, &v)) { // by name
            const i32 named = match_label(d, w, s->db);
            if (named < 0)
                return false;
            v = d->options[named].entity;
        }
        else if (d->kind == DND_DECIDE_OPTION && w.n > 1 && w.p[0] == '#') {
            if (!parse_int((sv){w.p + 1, w.n - 1}, &v) || (v = option_with_id(d, v)) < 0)
                return false;
        } else if (sv_is(w, "yes") || sv_is(w, "true"))
            v = 1;
        else if (sv_is(w, "no") || sv_is(w, "false"))
            v = 0;
        else if (!parse_int(w, &v))
            return false;
        out[(*n)++] = v;
    }
    return *n > 0 || d->min == 0;
}

// "large;medium;done": a question that comes up again and again gets these answers in turn, then always the last.
static const char *answer_in_turn(const char *value, u32 turn)
{
    for (const char *p = value; turn > 0 && *p != '\0'; p++)
        if (*p == ';') {
            value = p + 1;
            turn--;
        }
    return value;
}

bool answered_beforehand(const session *s, const char *prompt)
{
    const dnd_command *c = &s->cmd.c;
    for (u32 i = 0; i < c->preset_count; i++)
        if (sv_is(sv_from(c->presets[i].prompt), prompt))
            return true;
    return false;
}

static bool from_preset(session *s, const dnd_decision *d, i64 *out, u32 cap, u32 *n)
{
    const dnd_command *c = &s->cmd.c;
    for (u32 i = 0; i < c->preset_count; i++) {
        if (!sv_is(sv_from(c->presets[i].prompt), d->prompt))
            continue;
        const char *value = answer_in_turn(c->presets[i].value, s->cmd.asked[i]);
        s->cmd.asked[i] += s->cmd.asked[i] < UINT8_MAX;
        if (parse_answer(s, d, value, out, cap, n) && answer_fits(s, d, out, *n))
            return true;
        // The question will be asked; tell why the prepared answer didn't do (too few picks, wrong level, ...).
        EMIT(s, PRESET_IGNORED, preset_ignored, 0, .who = d->entity, .prompt = session_text(s, sv_from(d->prompt)));
    }
    return false;
}

// Who decides for a creature: its player, or whoever has taken control of it (Dominate Person...).
u32 controller_of(session *s, const ent *e)
{
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        if (flag_in(d->flags, FL_CONTROLLED) && !(f->state & EFS_ENDING)) {
            const ent *master = f->source != e->h.id ? E(s, f->source) : nullptr;
            return master != nullptr ? master->controller : 0; // possessed by nobody in play: the game master
        }
    return e->controller;
}

// Looking ahead, nobody can be asked: no to everything, the first of what has to be chosen, and staying put. Only
// Opportunity Attacks are expected to be made.
static void guess(const dnd_decision *d, i64 *answers, u32 cap, u32 *n)
{
    const bool declinable = d->kind == DND_DECIDE_OPTION && d->option_count > 0 &&
                            sv_is(sv_from(d->options[d->option_count - 1].label), "decline") &&
                            !sv_is(sv_from(d->prompt), "opportunity_attack");
    *n = 1;
    answers[0] = 0;
    switch (d->kind) {
    case DND_DECIDE_OPTION:
    case DND_DECIDE_ENTITIES:
        *n = umin((u32)imax(d->min, 0), cap);
        for (u32 i = 0; i < *n; i++) {
            const u32 k = declinable ? d->option_count - 1 : umin(i, umax(d->option_count, 1) - 1);
            answers[i] = d->kind == DND_DECIDE_OPTION ? (i64)k : (i64)d->options[k].entity;
        }
        break;
    case DND_DECIDE_NUMBER: answers[0] = d->min; break;
    case DND_DECIDE_POINT:
        *n = umin(3, cap);
        answers[0] = d->origin.x;
        answers[1] = d->origin.y;
        answers[2] = d->origin.z;
        break;
    case DND_DECIDE_DIRECTION:
        *n = umin(2, cap);
        answers[0] = 1;
        answers[1] = 0;
        break;
    case DND_DECIDE_DICE:
        *n = umin((u32)imax(d->min, 0), cap);
        for (u32 i = 0; i < *n; i++)
            answers[i] = (d->max + 1) / 2;
        break;
    default: break;
    }
}

status ask(session *s, const dnd_decision *q, i64 *answers, u32 cap, u32 *n)
{
    dnd_decision d = *q;
    const ent *e = E(s, d.entity);
    d.controller = e != nullptr ? controller_of(s, e) : 0;
    const u32 no = s->decision_no++;
    // Looked up on every run: replays must produce the same events.
    const bool prepared = from_preset(s, &d, answers, cap, n);
    if (no < s->answer_end.len) { // already decided during an earlier run
        const u32 from = no == 0 ? 0 : s->answer_end.data[no - 1], to = s->answer_end.data[no];
        *n = umin(to - from, cap);
        copy_bytes(answers, s->answers.data + from, *n * sizeof(i64));
        if (s->resumed && (to - from > cap || !answer_fits(s, &d, answers, *n)))
            return refuse(s, DND_E_FORMAT, "saved_answer_does_not_fit", d.def, d.entity, 0);
        return DND_OK;
    }
    d.serial = no + 1;
    if (!prepared && s->foresees)
        guess(&d, answers, cap, n);
    if (prepared || s->foresees)
        return record_answer(s, answers, *n);
    if (s->decide != nullptr) {
        u32 got = 0;
        const status st = s->decide(s->decide_user, &d, answers, cap, &got);
        if (st == DND_OK) {
            if (!answer_fits(s, &d, answers, got))
                return refuse(s, DND_E_ARG, "invalid_answer", d.def, d.entity, (i32)got);
            *n = got;
            return record_answer(s, answers, got);
        }
        if (st != DND_PENDING)
            return st;
    }
    // Keep the question: options live on the caller's stack.
    s->options.len = 0;
    for (u32 i = 0; i < d.option_count; i++)
        TRY(vec_push(&s->alloc, &s->options, d.options[i]));
    d.options = s->options.data;
    s->pending = d;
    s->has_pending = true;
    return DND_PENDING;
}

status ask_confirm(session *s, ent_id who, const char *prompt, def_id def, ent_id subject, bool *yes)
{
    const dnd_decision d = {.kind = DND_DECIDE_CONFIRM, .entity = who, .prompt = prompt, .def = def,
                            .subject = subject, .max = 1};
    i64 v = 0;
    u32 n = 0;
    TRY(ask(s, &d, &v, 1, &n));
    *yes = v != 0;
    return DND_OK;
}

status ask_option(session *s, ent_id who, const char *prompt, def_id def, const dnd_option *opts, u32 n,
                  u32 *pick)
{
    i64 v = 0;
    u32 got = 0;
    if (n <= 1) { // nothing to decide
        *pick = 0;
        return n == 1 ? DND_OK : refuse(s, DND_E_REQUIREMENT, "no_options", def, who, 0);
    }
    TRY(ask_options(s, who, prompt, def, opts, n, 1, 1, false, &v, &got));
    *pick = (u32)v;
    return DND_OK;
}

status ask_options(session *s, ent_id who, const char *prompt, def_id def, const dnd_option *opts, u32 n,
                   i32 min, i32 max, bool repeat, i64 *picks, u32 *n_picks)
{
    if (min >= (i32)n && max >= (i32)n && !repeat) { // everything is taken
        for (u32 i = 0; i < n; i++)
            picks[i] = i;
        *n_picks = n;
        return DND_OK;
    }
    const dnd_decision d = {.kind = DND_DECIDE_OPTION, .entity = who, .prompt = prompt, .def = def,
                            .min = min, .max = max, .repeat = repeat, .options = opts, .option_count = n};
    return ask(s, &d, picks, (u32)max, n_picks);
}

status ask_number(session *s, ent_id who, const char *prompt, def_id def, i32 lo, i32 hi, i32 *out)
{
    if (lo >= hi) {
        *out = lo;
        return DND_OK;
    }
    const dnd_decision d = {.kind = DND_DECIDE_NUMBER, .entity = who, .prompt = prompt, .def = def,
                            .min = lo, .max = hi};
    i64 v = lo;
    u32 n = 0;
    TRY(ask(s, &d, &v, 1, &n));
    *out = sat_i32(v);
    return DND_OK;
}

status ask_entities(session *s, ent_id who, const char *prompt, def_id def, const ent_id *list, u32 n,
                    i32 min, i32 max, bool repeat, ent_id *out, u32 *n_out)
{
    dnd_option *o = arena_array(&s->tmp, dnd_option, n + 1);
    if (o == nullptr)
        return DND_E_NOMEM;
    for (u32 i = 0; i < n; i++)
        o[i] = (dnd_option){.label = E(s, list[i])->name, .entity = list[i]};
    const dnd_decision d = {.kind = DND_DECIDE_ENTITIES, .entity = who, .prompt = prompt, .def = def,
                            .min = min, .max = max, .repeat = repeat, .options = o, .option_count = n};
    i64 v[MAX_TARGETS] = {};
    u32 got = 0;
    if (n == 1 && min == 1 && max == 1) {
        out[0] = list[0];
        *n_out = 1;
        return DND_OK;
    }
    TRY(ask(s, &d, v, MAX_TARGETS, &got));
    for (u32 i = 0; i < got; i++)
        out[i] = (ent_id)v[i];
    *n_out = got;
    return DND_OK;
}

// --- creation --------------------------------------------------------------------------------------------------------
dnd_status dnd_session_create(const dnd_content *content, const dnd_config *cfg, dnd_session **out)
{
    *out = nullptr;
    if (content == nullptr || !content->linked)
        return DND_E_STATE;
    const dnd_config zero = {};
    if (cfg == nullptr)
        cfg = &zero;
    const dnd_allocator a = cfg->alloc.realloc != nullptr ? cfg->alloc : content->alloc;
    session *s = mem_alloc_zero(&a, sizeof *s);
    if (s == nullptr)
        return DND_E_NOMEM;
    s->alloc = a;
    s->db = content;
    s->decide = cfg->decide;
    s->decide_user = cfg->decide_user;
    arena_init(&s->tmp, &s->alloc);
    const u32 caps[TB_COUNT] = {
        [TB_ENT] = cfg->entities != 0 ? cfg->entities : 64,
        [TB_ITEM] = cfg->items != 0 ? cfg->items : 256,
        [TB_EFFECT] = cfg->effects != 0 ? cfg->effects : 512,
        [TB_ZONE] = 32,
        [TB_CAST] = 64,
        [TB_KNOWN] = 256,
        [TB_USE] = 256,
        [TB_CHOICE] = 256,
        [TB_CELL] = cfg->cells != 0 ? cfg->cells + 1 : 64 * 64 + 1,
    };
    if (world_create(&s->w, &a, caps) != DND_OK || world_create(&s->base, &a, caps) != DND_OK) {
        dnd_session_destroy(s);
        return DND_E_NOMEM;
    }
    world_hdr *h = s->w.hdr;
    h->magic = 0x35444E44; // "DND5"
    h->version = 1;
    h->content = content->fingerprint;
    h->time = 8 * 3'600; // the story starts at eight in the morning
    h->turn_no = 1;
    rng_seed(&h->dice, cfg->seed, 0x5E);
    for (u32 i = 0; i < content->by_kind[K_OPTION].len; i++) {
        const def_id d = content->by_kind[K_OPTION].data[i];
        if (db_index(content, d) < MAX_OPTIONS)
            h->options[db_index(content, d)] = DB_GET(content, option, d)->value;
    }
    world_copy(&s->base, &s->w);
    *out = s;
    return DND_OK;
}

void dnd_session_destroy(dnd_session *s)
{
    if (s == nullptr)
        return;
    const dnd_allocator a = s->alloc;
    world_free(&s->w, &a);
    world_free(&s->base, &a);
    mem_free(&a, s->cmd.blob, s->cmd.cap);
    vec_free(&a, &s->answers);
    vec_free(&a, &s->answer_end);
    vec_free(&a, &s->options);
    vec_free(&a, &s->events);
    vec_free(&a, &s->runs);
    vec_free(&a, &s->contacts);
    vec_free(&a, &s->chances);
    vec_free(&a, &s->touched);
    vec_free(&a, &s->terms);
    vec_free(&a, &s->rolls);
    vec_free(&a, &s->json);
    arena_free(&s->tmp);
    mem_free(&a, s, sizeof *s);
}
