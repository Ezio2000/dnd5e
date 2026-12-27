// Public API: read-only queries, saved games, state hashing.
#include "engine/session.h"

dnd_status dnd_get_entity(dnd_session *s, dnd_id id, dnd_entity *out)
{
    ent *e = E(s, id);
    if (e == nullptr)
        return DND_E_NOT_FOUND;
    derive(s, e);
    const turn_state *t = &e->turn;
    *out = (dnd_entity){
        .id = id, .name = e->name, .monster = e->monster, .form = e->form, .species = e->species,
        .background = e->background, .team = e->team, .controller = e->controller,
        .is_object = e->kind == ENT_OBJECT, .is_character = e->pc, .dead = e->dead, .stable = e->stable,
        .inspired = e->inspired, .in_combat = e->in_combat, .flying = e->flying, .hp = e->hp,
        .max_hp = max_hp(s, e), .temp_hp = e->temp_hp, .ac = armor_class(s, e, nullptr, nullptr),
        .level = e->level, .proficiency_bonus = prof_bonus(s, e), .speed = speed_of(s, e, MM_WALK),
        .movement_left = movement_left(s, e, MM_WALK), .size = size_of(s, e), .exhaustion = e->d.exhaustion,
        .death_successes = e->death_ok, .death_failures = e->death_fail, .conditions = e->d.conditions,
        .position = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0}, .initiative = e->init,
        .action_available = !t->action_used || t->extra_any > 0 || t->extra_surge > 0 || t->extra_haste,
        .bonus_available = !t->bonus_used, .reaction_available = !t->reaction_used,
        .attacks_left = t->attack_open ? t->attacks_left : 0, .money_cp = e->money, .xp = e->xp,
    };
    for (u32 a = 0; a < 6; a++) {
        out->ability[a] = ability_score(s, e, a);
        out->modifier[a] = ability_mod(s, e, a);
    }
    const cast_rec *k = cast_get(&s->w, e->concentration);
    out->concentration = k != nullptr ? k->spell : 0;
    return DND_OK;
}

uint32_t dnd_list_entities(dnd_session *s, dnd_id *out, uint32_t capacity)
{
    u32 n = 0;
    FOR_ROWS(&s->w, TB_ENT, ent, e) {
        if (n < capacity)
            out[n] = e->h.id;
        n++;
    }
    return n;
}

dnd_id dnd_current_turn(const dnd_session *s) { return current_turn(s); }
int64_t dnd_now(const dnd_session *s) { return s->w.hdr->time; }

int32_t dnd_distance(dnd_session *s, dnd_id a, dnd_id b)
{
    ent *x = E(s, a), *y = E(s, b);
    return x != nullptr && y != nullptr ? distance_ft(s, x, y) : INT32_MAX;
}

bool dnd_can_see(dnd_session *s, dnd_id a, dnd_id b)
{
    ent *x = E(s, a), *y = E(s, b);
    return x != nullptr && y != nullptr && can_see(s, x, y);
}

// --- hashing and saving --------------------------------------------------------------------------------------
// Cached facts are derived data: they must not make equal states look different.
static u64 hash_world(const world *w)
{
    u64 h = 0;
    world_hdr hdr = *w->hdr;
    hdr.cells_version = 0;
    for (u32 t = 0; t < TB_COUNT; t++)
        hdr.t[t].cap = 0;
    h = hash_mix(h, hash_bytes(&hdr, sizeof hdr));
    for (u32 t = 0; t < TB_COUNT; t++) {
        const u32 len = w->hdr->t[t].len;
        if (t != TB_ENT) {
            h = hash_mix(h, hash_bytes(w->rows[t], row_size((enum table_id)t) * len));
            continue;
        }
        for (u32 i = 1; i < len; i++) {
            const ent *e = row_at(w, TB_ENT, i);
            h = hash_mix(h, hash_bytes(e, offsetof(ent, d)));
        }
    }
    return h;
}

uint64_t dnd_state_hash(const dnd_session *s) { return hash_world(&s->w); }

constexpr u32 SAVE_MAGIC = 0x53444E44; // "DNDS"
constexpr u32 SAVE_VERSION = 1;

typedef struct save_hdr {
    u32 magic, version;
    u64 content;    // rules and content the game was played with
    u32 row[TB_COUNT];
    u32 len[TB_COUNT];
    u32 pending;    // a command waits for a decision: followed by the command and its answers
    u32 answers, answer_ends;
    u32 text_len, targets, path, presets;
    u32 reserved;
} save_hdr;

typedef struct writer {
    u8 *out;
    usize cap, at;
} writer;

static void put(writer *w, const void *p, usize n)
{
    if (w->out != nullptr && w->at + n <= w->cap)
        copy_bytes(w->out + w->at, p, n);
    w->at += n;
    static const u8 zero[8] = {};
    const usize pad = (8 - n % 8) % 8;
    if (w->out != nullptr && w->at + pad <= w->cap)
        copy_bytes(w->out + w->at, zero, pad);
    w->at += pad;
}

dnd_status dnd_save(const dnd_session *s, void *buffer, size_t capacity, size_t *size)
{
    // While a decision is pending the last committed state is saved together with the command.
    const world *w = s->running ? &s->base : &s->w;
    const dnd_command *c = &s->cmd.c;
    save_hdr h = {.magic = SAVE_MAGIC, .version = SAVE_VERSION, .content = s->db->fingerprint,
                  .pending = s->running};
    for (u32 t = 0; t < TB_COUNT; t++) {
        h.row[t] = (u32)row_size((enum table_id)t);
        h.len[t] = w->hdr->t[t].len;
    }
    if (s->running) {
        h.answers = s->answers.len;
        h.answer_ends = s->answer_end.len;
        h.text_len = c->text != nullptr ? cstr_len(c->text) + 1 : 0;
        h.targets = c->target_count;
        h.path = c->path_count;
        h.presets = c->preset_count;
    }
    writer out = {.out = buffer, .cap = buffer != nullptr ? capacity : 0};
    put(&out, &h, sizeof h);
    put(&out, w->hdr, sizeof *w->hdr);
    for (u32 t = 0; t < TB_COUNT; t++)
        put(&out, w->rows[t], row_size((enum table_id)t) * h.len[t]);
    if (s->running) {
        const i32 scalars[] = {(i32)c->type, (i32)c->actor, (i32)c->target, (i32)c->item, (i32)c->def,
                               (i32)c->def2, c->a, c->b, c->c, c->d, c->dir_x, c->dir_y, c->point.x,
                               c->point.y, c->point.z, c->point.map, c->point.corner, c->has_point};
        put(&out, scalars, sizeof scalars);
        put(&out, s->answers.data, sizeof(i64) * h.answers);
        put(&out, s->answer_end.data, sizeof(u32) * h.answer_ends);
        put(&out, c->text, h.text_len);
        put(&out, c->targets, sizeof(u32) * h.targets);
        put(&out, c->path, sizeof(dnd_point) * h.path);
        for (u32 i = 0; i < h.presets; i++) {
            const u32 n[2] = {cstr_len(c->presets[i].prompt) + 1, cstr_len(c->presets[i].value) + 1};
            put(&out, n, sizeof n);
            put(&out, c->presets[i].prompt, n[0]);
            put(&out, c->presets[i].value, n[1]);
        }
    }
    *size = out.at;
    return buffer == nullptr || out.at <= capacity ? DND_OK : DND_E_LIMIT;
}

typedef struct reader {
    const u8 *in;
    usize size, at;
    bool bad;
} reader;

static const void *get(reader *r, usize n)
{
    const usize step = (n + 7) & ~(usize)7;
    if (r->bad || step > r->size - r->at) {
        r->bad = true;
        return nullptr;
    }
    const void *p = r->in + r->at;
    r->at += step;
    return p;
}

dnd_status dnd_load(dnd_session *s, const void *data, size_t size)
{
    reader r = {.in = data, .size = size};
    save_hdr h;
    const void *p = get(&r, sizeof h);
    if (p == nullptr)
        return DND_E_FORMAT;
    memcpy(&h, p, sizeof h);
    if (h.magic != SAVE_MAGIC)
        return DND_E_FORMAT;
    if (h.version != SAVE_VERSION || h.content != s->db->fingerprint)
        return DND_E_VERSION;
    const void *hdr = get(&r, sizeof(world_hdr));
    const void *rows[TB_COUNT];
    for (u32 t = 0; t < TB_COUNT; t++) {
        if (h.row[t] != row_size((enum table_id)t) || h.len[t] > ID_INDEX_MASK)
            return DND_E_VERSION;
        rows[t] = get(&r, (usize)h.row[t] * h.len[t]);
    }
    if (r.bad)
        return DND_E_FORMAT;
    u32 caps[TB_COUNT];
    for (u32 t = 0; t < TB_COUNT; t++)
        caps[t] = umax(s->w.hdr->t[t].cap, h.len[t] + h.len[t] / 4 + 8);
    world fresh, base;
    TRY(world_create(&fresh, &s->alloc, caps));
    const status st = world_create(&base, &s->alloc, caps);
    if (st != DND_OK) {
        world_free(&fresh, &s->alloc);
        return st;
    }
    memcpy(fresh.hdr, hdr, sizeof(world_hdr));
    for (u32 t = 0; t < TB_COUNT; t++) {
        fresh.hdr->t[t].cap = caps[t];
        fresh.hdr->t[t].len = h.len[t];
        copy_bytes(fresh.rows[t], rows[t], (usize)h.row[t] * h.len[t]);
    }
    base.hdr->cells_version = fresh.hdr->cells_version + 1; // force a full first copy
    world_copy(&base, &fresh);
    world_free(&s->w, &s->alloc);
    world_free(&s->base, &s->alloc);
    s->w = fresh;
    s->base = base;
    s->running = s->has_pending = false;
    s->events.len = 0;
    s->delivered = 0;
    if (h.pending == 0)
        return DND_OK;
    // Re-create the waiting command, then replay it up to the open question.
    const i32 *v = get(&r, 18 * sizeof(i32));
    const i64 *answers = get(&r, sizeof(i64) * h.answers);
    const u32 *ends = get(&r, sizeof(u32) * h.answer_ends);
    const char *text = get(&r, h.text_len);
    const u32 *targets = get(&r, sizeof(u32) * h.targets);
    const dnd_point *path = get(&r, sizeof(dnd_point) * h.path);
    if (r.bad || h.presets > 1'000)
        return DND_E_FORMAT;
    dnd_preset *presets = arena_array(&s->tmp, dnd_preset, h.presets + 1);
    if (presets == nullptr)
        return DND_E_NOMEM;
    for (u32 i = 0; i < h.presets; i++) {
        const u32 *n = get(&r, 2 * sizeof(u32));
        if (n == nullptr)
            return DND_E_FORMAT;
        presets[i].prompt = get(&r, n[0]);
        presets[i].value = get(&r, n[1]);
        if (r.bad || presets[i].prompt[n[0] - 1] != '\0' || presets[i].value[n[1] - 1] != '\0')
            return DND_E_FORMAT;
    }
    const dnd_command c = {.type = (u32)v[0], .actor = (u32)v[1], .target = (u32)v[2], .item = (u32)v[3],
                           .def = (u32)v[4], .def2 = (u32)v[5], .a = v[6], .b = v[7], .c = v[8], .d = v[9],
                           .dir_x = v[10], .dir_y = v[11],
                           .point = {(i16)v[12], (i16)v[13], (i16)v[14], (u8)v[15], (u8)v[16]},
                           .has_point = v[17] != 0, .text = h.text_len > 0 ? text : nullptr,
                           .targets = targets, .target_count = h.targets, .path = path, .path_count = h.path,
                           .presets = presets, .preset_count = h.presets};
    return resume_command(s, &c, answers, h.answers, ends, h.answer_ends);
}
