// Public API: read-only queries, saved games, state hashing.
#include "api/call.h"

dnd_status dnd_get_entity(dnd_session *s, dnd_id id, dnd_entity *out)
{
    refuel(s);
    ent *e = E(s, id);
    if (e == nullptr)
        return DND_E_NOT_FOUND;
    derive(s, e);
    const turn_state *t = &e->turn;
    *out = (dnd_entity){
        .id = id, .name = e->name, .monster = e->monster, .form = e->form, .species = e->species,
        .background = e->background, .team = e->team, .controller = controller_of(s, e),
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

dnd_id dnd_current_turn(const dnd_session *s)
{
    const ent_id who = current_turn(s);
    return ent_get(&s->w, who) != nullptr ? who : 0;
}
int64_t dnd_now(const dnd_session *s) { return s->w.hdr->time; }

int32_t dnd_distance(dnd_session *s, dnd_id a, dnd_id b)
{
    refuel(s);
    ent *x = E(s, a), *y = E(s, b);
    return x != nullptr && y != nullptr ? distance_ft(s, x, y) : INT32_MAX;
}

bool dnd_can_see(dnd_session *s, dnd_id a, dnd_id b)
{
    refuel(s);
    ent *x = E(s, a), *y = E(s, b);
    return x != nullptr && y != nullptr && can_see(s, x, y);
}

// --- what a creature can do ------------------------------------------------------------------------------------------
uint32_t dnd_list_actions(dnd_session *s, dnd_id creature, dnd_action_info *out, uint32_t capacity)
{
    refuel(s);
    ent *e = E(s, creature);
    if (e == nullptr)
        return 0;
    action_src src[256];
    const u32 n = list_actions(s, e, src, countof(src));
    u32 count = 0;
    for (u32 i = 0; i < n; i++) {
        const action_def *a = db_action(s->db, src[i].action);
        if (a->flags & (AF_HIDDEN | AF_MULTI))
            continue;
        if (count++ >= capacity || out == nullptr)
            continue;
        const status st = action_ready(s, e, &src[i]);
        const def_id key = usage_key(s, src[i].action);
        const enum usage_per per = db_action(s->db, key)->per;
        const bool counted = per != PER_NONE && per != PER_TURN && per != PER_COOLDOWN;
        const i32 max = counted ? action_uses_max(s, e, src[i].action, src[i].via) : -1;
        const i32 spent = counted ? uses_spent(s, src[i].object != 0 ? src[i].object : creature,
                                               usage_item(s, src[i].action, src[i].item), key)
                                  : 0;
        out[count - 1] = (dnd_action_info){.action = src[i].action, .item = src[i].item, .object = src[i].object,
                                           .cost = COSTS[a->cost], .available = st == DND_OK && a->triggers.n == 0,
                                           .triggered = a->triggers.n > 0, .reason = st == DND_OK ? "" : s->err_key,
                                           .uses_left = counted ? imax(max - spent, 0) : -1, .uses_maximum = max};
    }
    return count;
}

uint32_t dnd_list_spells(dnd_session *s, dnd_id creature, dnd_spell_info *out, uint32_t capacity)
{
    refuel(s);
    ent *e = E(s, creature);
    if (e == nullptr)
        return 0;
    def_id spells[256];
    const u32 n = list_spells(s, e, spells, countof(spells));
    for (u32 i = 0; i < n && i < capacity && out != nullptr; i++) {
        const spell_def *d = db_spell(s->db, spells[i]);
        out[i] = (dnd_spell_info){.spell = spells[i], .level = d->level, .cost = COSTS[d->act.cost],
                                  .available = d->act.triggers.n == 0 && spell_available(s, e, spells[i]),
                                  .triggered = d->act.triggers.n > 0, .ritual = find_spell(s, e, spells[i]).ritual,
                                  .concentration = d->dur.concentration};
    }
    return n;
}

static u32 path_to(session *s, ent *e, goal to, u32 mode, dnd_point *out, u32 capacity, i32 *cost)
{
    point path[256];
    u32 n = 0;
    i32 feet = 0;
    enum move_mode m = mode > 0 ? (enum move_mode)(mode - 1) : MM_ANY;
    if (e == nullptr || mode > MM_COUNT || find_path(s, e, to, &m, -1, path, countof(path), &n, &feet) != DND_OK)
        n = 0;
    if (cost != nullptr)
        *cost = feet;
    for (u32 i = 0; i < n && i < capacity && out != nullptr; i++)
        out[i] = (dnd_point){path[i].x, path[i].y, path[i].z, path[i].map, 0};
    return n;
}

uint32_t dnd_find_path(dnd_session *s, dnd_id creature, dnd_point to, int32_t within, uint32_t mode, dnd_point *out,
                       uint32_t capacity, int32_t *cost)
{
    refuel(s);
    const goal g = {.at = {.x = to.x, .y = to.y, .z = to.z}, .within = within};
    return path_to(s, E(s, creature), g, mode, out, capacity, cost);
}

uint32_t dnd_find_path_to(dnd_session *s, dnd_id creature, dnd_id target, int32_t within, uint32_t mode,
                          dnd_point *out, uint32_t capacity, int32_t *cost)
{
    refuel(s);
    ent *t = E(s, target);
    const goal g = t != nullptr ? (goal){.at = t->pos, .within = imax(within, 5), .n = space_of(s, t)} : (goal){};
    return path_to(s, t != nullptr ? E(s, creature) : nullptr, g, mode, out, capacity, cost);
}

// --- hashing and saving ----------------------------------------------------------------------------------------------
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
    u64 sum;        // hash of everything after the header: detects damaged files
} save_hdr;
static_assert(sizeof(save_hdr) % 8 == 0);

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
    if (buffer == nullptr)
        return DND_OK;
    if (out.at > capacity)
        return DND_E_LIMIT;
    save_seal(buffer, out.at);
    return DND_OK;
}

void save_seal(u8 *file, usize size)
{
    save_hdr h;
    memcpy(&h, file, sizeof h);
    h.sum = hash_bytes(file + sizeof h, size - sizeof h);
    memcpy(file, &h, sizeof h);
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

// Re-creates the waiting command and replays it up to the open question.
static status resume(session *s, reader *r, const save_hdr *h)
{
    constexpr u32 PLENTY = 100'000;
    if (h->answers > PLENTY || h->answer_ends > PLENTY || h->text_len > PLENTY || h->targets > PLENTY ||
        h->path > PLENTY || h->presets > PLENTY)
        return DND_E_FORMAT;
    const i32 *v = get(r, 18 * sizeof(i32));
    const i64 *answers = get(r, sizeof(i64) * h->answers);
    const u32 *ends = get(r, sizeof(u32) * h->answer_ends);
    const char *text = get(r, h->text_len);
    const u32 *targets = get(r, sizeof(u32) * h->targets);
    const dnd_point *path = get(r, sizeof(dnd_point) * h->path);
    if (r->bad || (h->text_len > 0 && text[h->text_len - 1] != '\0'))
        return DND_E_FORMAT;
    dnd_preset *presets = arena_array(&s->tmp, dnd_preset, h->presets + 1);
    if (presets == nullptr)
        return DND_E_NOMEM;
    for (u32 i = 0; i < h->presets; i++) {
        const u32 *n = get(r, 2 * sizeof(u32));
        if (n == nullptr || n[0] == 0 || n[1] == 0 || n[0] > PLENTY || n[1] > PLENTY)
            return DND_E_FORMAT;
        presets[i].prompt = get(r, n[0]);
        presets[i].value = get(r, n[1]);
        if (r->bad || presets[i].prompt[n[0] - 1] != '\0' || presets[i].value[n[1] - 1] != '\0')
            return DND_E_FORMAT;
    }
    const dnd_command c = {.type = (u32)v[0], .actor = (u32)v[1], .target = (u32)v[2], .item = (u32)v[3],
                           .def = (u32)v[4], .def2 = (u32)v[5], .a = v[6], .b = v[7], .c = v[8], .d = v[9],
                           .dir_x = v[10], .dir_y = v[11],
                           .point = {(i16)v[12], (i16)v[13], (i16)v[14], (u8)v[15], (u8)v[16]},
                           .has_point = v[17] != 0, .text = h->text_len > 0 ? text : nullptr,
                           .targets = targets, .target_count = h->targets, .path = path, .path_count = h->path,
                           .presets = presets, .preset_count = h->presets};
    return resume_command(s, &c, answers, h->answers, ends, h->answer_ends);
}

dnd_status dnd_load(dnd_session *s, const void *data, size_t size)
{
    if (data != nullptr && (uintptr_t)data % alignof(max_align_t) != 0) { // the file is read in place
        u8 *copy = mem_realloc(&s->alloc, nullptr, 0, size + 1);
        if (copy == nullptr)
            return DND_E_NOMEM;
        copy_bytes(copy, data, size);
        const status st = dnd_load(s, copy, size);
        mem_free(&s->alloc, copy, size + 1);
        return st;
    }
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
    if (h.sum != hash_bytes(r.in + r.at, r.size - r.at))
        return DND_E_FORMAT;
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
    FOR_ROWS(&fresh, TB_ENT, ent, e)
        e->d = (derived){}; // worked out again when needed
    if (world_fault(&fresh, s->db) != nullptr) {
        world_free(&fresh, &s->alloc);
        world_free(&base, &s->alloc);
        return DND_E_FORMAT;
    }
    base.hdr->cells_version = fresh.hdr->cells_version + 1; // force a full first copy
    world_copy(&base, &fresh);
    world was = s->w, was_base = s->base;
    const bool interrupted = s->running;
    s->w = fresh;
    s->base = base;
    const status result = h.pending != 0 ? resume(s, &r, &h) : DND_OK;
    if (result != DND_OK) { // the game goes on where it was, without the command that waited for an answer
        world_free(&s->w, &s->alloc);
        world_free(&s->base, &s->alloc);
        if (interrupted)
            world_copy(&was, &was_base);
        s->w = was;
        s->base = was_base;
    } else {
        world_free(&was, &s->alloc);
        world_free(&was_base, &s->alloc);
    }
    if (h.pending == 0 || result != DND_OK) {
        s->running = s->has_pending = false;
        s->events.len = 0;
        s->delivered = 0;
    }
    return result;
}
