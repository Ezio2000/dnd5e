// Unit tests of the base layer, the content language and the public API. The rules are covered by the scenarios.
//   unit [NAME...]
#include "base/dice.h"
#include "base/json.h"
#include "base/rng.h"
#include "engine/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
static const char *current;

static void check(bool ok, const char *what, int line)
{
    checks++;
    if (ok)
        return;
    failures++;
    fprintf(stderr, "%s: tests/unit.c:%d: %s\n", current, line, what);
}
#define CHECK(...) check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

// --- an allocator that watches its callers ---------------------------------------------------------------------------
typedef struct watcher {
    usize live, blocks, calls;
    usize fail_at; // this allocation fails, and all that follow; 0 = never
    bool cheated;  // somebody was wrong about the size of a block
} watcher;

typedef struct block_head {
    alignas(max_align_t) usize size;
} block_head;

static void *watch(void *user, void *p, size_t old_size, size_t new_size)
{
    watcher *w = user;
    block_head *old = p != nullptr ? (block_head *)p - 1 : nullptr;
    if (old != nullptr && old->size != old_size)
        w->cheated = true;
    if (new_size == 0) {
        if (old != nullptr) {
            w->live -= old->size;
            w->blocks--;
            free(old);
        }
        return nullptr;
    }
    if (w->fail_at != 0 && ++w->calls >= w->fail_at)
        return nullptr;
    block_head *b = malloc(sizeof *b + new_size); // always moves: stale pointers don't survive
    if (b == nullptr)
        return nullptr;
    b->size = new_size;
    w->live += new_size;
    w->blocks++;
    if (old != nullptr) {
        memcpy(b + 1, p, old_size < new_size ? old_size : new_size);
        w->live -= old->size;
        w->blocks--;
        free(old);
    }
    return b + 1;
}

// --- base layer ------------------------------------------------------------------------------------------------------
static void test_arithmetic(void)
{
    CHECK(floor_div(-1, 2) == -1 && floor_div(1, 2) == 0 && floor_div(-4, 2) == -2 && floor_div(7, -2) == -4);
    CHECK(ceil_div(1, 2) == 1 && ceil_div(-1, 2) == 0 && ceil_div(4, 2) == 2);
    CHECK(sat_i32(INT64_MAX) == INT32_MAX && sat_i32(INT64_MIN) == INT32_MIN && sat_i32(-5) == -5);
    CHECK(isqrt(0) == 0 && isqrt(15) == 3 && isqrt(16) == 4 && isqrt(UINT32_MAX) == 65'535);
    CHECK(popcount64(UINT64_MAX) == 64 && lowest_bit(UINT64_C(1) << 63) == 63);
    CHECK(pow2_ceil(1) == 1 && pow2_ceil(5) == 8 && pow2_ceil(64) == 64);
    i32 seen = 0;
    FOR_BITS(b, UINT64_C(0b1000'0101))
        seen = seen * 10 + b;
    CHECK(seen == 27);
}

static void test_random_numbers(void)
{
    rng a, b;
    rng_seed(&a, 42, 1);
    rng_seed(&b, 42, 1);
    bool same = true;
    for (int i = 0; i < 1000; i++)
        same &= rng_u32(&a) == rng_u32(&b);
    CHECK(same);
    rng_seed(&b, 42, 2);
    CHECK(rng_u32(&a) != rng_u32(&b));
    // Every face of a d20 comes up about equally often: chi-square with 19 degrees of freedom, p = 0.001.
    u32 count[21] = {};
    constexpr i32 ROLLS = 200'000;
    bool within = true;
    for (i32 i = 0; i < ROLLS; i++) {
        const i32 r = rng_die(&a, 20);
        within &= r >= 1 && r <= 20;
        count[r < 0 || r > 20 ? 0 : r]++;
    }
    i64 chi = 0;
    for (u32 i = 1; i <= 20; i++) {
        const i64 d = (i64)count[i] - ROLLS / 20;
        chi += d * d * 1000 / (ROLLS / 20);
    }
    CHECK(within && chi < 43'820);
    CHECK(rng_die(&a, 1) == 1);
}

static void test_dice(void)
{
    const dice_t d = dice_make(2, 6, -3);
    CHECK(dice_n(d) == 2 && dice_sides(d) == 6 && dice_bonus(d) == -3 && dice_type(d) == DICE_UNTYPED);
    CHECK(dice_average(dice_make(2, 6, 5)) == 12 && dice_max(d) == 9);
    const dice_t t = dice_with_bonus(dice_with_type(dice_with_count(d, 5), 7), 100);
    CHECK(dice_n(t) == 5 && dice_sides(t) == 6 && dice_type(t) == 7 && dice_bonus(t) == 100);
    CHECK(dice_bonus(dice_make(0, 0, INT32_MIN)) == -(1 << 19)); // clamped instead of spilling over
}

static const json *parse(arena *mem, const char *text) { return json_parse(mem, text, strlen(text)); }

static void test_json(void)
{
    watcher w = {};
    const dnd_allocator a = {watch, &w};
    arena mem;
    arena_init(&mem, &a);
    const json *j = parse(&mem,
                          " {\"a\": [1, -2.75, 3e2], \"b\": {\"c\": \"x\\n\\u00e9\\ud83d\\ude00\"}, \"t\": true, \"n\": null} ");
    CHECK(j != nullptr && j->type == J_OBJ && j->count == 4);
    const json *list = json_get(j, "a");
    CHECK(list != nullptr && list->count == 3 && list->child->num == 1 && list->child->next->num == -2 &&
          list->child->next->next->num == 300);
    CHECK(sv_is(json_str(json_get(j, "b"), "c"), "x\n\u00e9\U0001F600"));
    CHECK(json_int(j, "t", 5) == 1 && json_int(j, "missing", 5) == 5);
    static const char *const broken[] = {"", "{", "[1,]", "{\"a\" 1}", "{\"a\":1", "tru", "\"\\x\"", "\"abc", "[1 2]",
                                         "{a:1}", "1 2", "nul", "-", "\"\\u12\"", "]"};
    for (u32 i = 0; i < countof(broken); i++)
        if (parse(&mem, broken[i]) != nullptr)
            check(false, broken[i], __LINE__);
    static const struct {
        const char *text;
        i64 value;
    } numbers[] = {{"9223372036854775807", INT64_MAX}, {"-9223372036854775808", INT64_MIN}, {"1e30", INT64_MAX},
                   {"-99999999999999999999", INT64_MIN}, {"2.5e1", 25}, {"125e-1", 12}, {"0.9", 0}, {"-0", 0}, {"1E2",
                    100},
                   {"0.00000000000000000000000001", 0}, {"12345.678e2", 1'234'567}};
    for (u32 i = 0; i < countof(numbers); i++) {
        const json *n = parse(&mem, numbers[i].text);
        if (n == nullptr || n->num != numbers[i].value)
            check(false, numbers[i].text, __LINE__);
    }
    CHECK(sv_is(parse(&mem, "\"\\ud83dx\"")->str, "\uFFFDx") && parse(&mem, "\"a\nb\"") == nullptr);
    char deep[4096];
    memset(deep, '[', sizeof deep);
    CHECK(json_parse(&mem, deep, sizeof deep) == nullptr); // no stack overflow

    jw o = {.alloc = &a};
    jw_open(&o, '{');
    JW_STR(&o, "s", "a\"\\\n\x01\u00e9");
    JW_INT(&o, "i", INT64_MIN);
    jw_key(&o, "l");
    jw_open(&o, '[');
    jw_bool(&o, false);
    jw_null(&o);
    jw_close(&o, ']');
    jw_close(&o, '}');
    const json *back = json_parse(&mem, o.out, o.len);
    CHECK(back != nullptr && sv_is(json_str(back, "s"), "a\"\\\n\x01\u00e9") && json_int(back, "i", 0) == INT64_MIN);
    mem_free(&a, o.out, o.cap);
    arena_free(&mem);
    CHECK(w.live == 0 && w.blocks == 0 && !w.cheated);
}

static void test_containers(void)
{
    watcher w = {};
    const dnd_allocator a = {watch, &w};
    strpool pool = {};
    char text[16];
    str_id first = 0;
    bool stable = true;
    for (int i = 0; i < 5000; i++) {
        snprintf(text, sizeof text, "name_%d", i);
        str_id id = 0;
        stable &= str_intern(&a, &pool, sv_from(text), &id) == DND_OK && id != 0;
        if (i == 0)
            first = id;
        str_id again = 0;
        stable &= str_intern(&a, &pool, sv_from(text), &again) == DND_OK && again == id;
        stable &= strcmp(str_get(&pool, id), text) == 0;
    }
    CHECK(stable && str_find(&pool, SV("name_0")) == first && str_find(&pool, SV("name_5000")) == 0);
    strpool_free(&a, &pool);
    map64 m = {};
    bool found = true;
    for (u64 k = 1; k <= 3000; k++)
        found &= map64_put(&a, &m, k * 0x1'0001, (u32)k) == DND_OK;
    u32 value = 0;
    for (u64 k = 1; k <= 3000; k++)
        found &= map64_get(&m, k * 0x1'0001, &value) && value == k;
    CHECK(found && !map64_get(&m, 5, &value));
    map64_free(&a, &m);
    CHECK(w.live == 0 && !w.cheated);
}

// --- the content language --------------------------------------------------------------------------------------------
// The least the rules kernel works with: everything it knows by name, without any content.
static const char CORE[] =
#define NEEDS_EFFECT(n) "condition " #n " \"" #n "\" { }\n"
#define NEEDS_ACTION(n) "action " #n " \"" #n "\" { universal }\n"
#define NEEDS_DAMAGE(n) "damage_type " #n " \"" #n "\"\n"
#define NEEDS_SKILL(n) "skill " #n " \"" #n "\" { ability str }\n"
#define NEEDS_ITEM(n) "item " #n " \"" #n "\" { }\n"
#define NEEDS_TERRAIN(n) "terrain " #n " \"" #n "\"\n"
#define X(kind, name) NEEDS_##kind(name)
    WELL_KNOWN_LIST(X)
#undef X
    "ability str \"Strength\"\nability dex \"Dexterity\"\nability con \"Constitution\"\nability int \"Intelligence\"\n"
    "ability wis \"Wisdom\"\nability cha \"Charisma\"\ncreature_type beast \"Beast\"\n"
    "monster rat \"Rat\" { size tiny; type beast; ac 10; hp 7 2d6; speed 20; abilities 2 11 9 2 10 4; cr 0 xp 10 pb 2 }\n";

typedef struct notebook {
    i64 got[64];
    u32 n;
} notebook;

static dnd_status write_down(void *user, const int64_t *args, uint32_t count, int64_t *result)
{
    notebook *b = user;
    if (count != 1 || b->n == countof(b->got))
        return DND_E_LIMIT;
    b->got[b->n++] = args[0];
    *result = args[0] * 2;
    return DND_OK;
}

static dnd_content *compile(const dnd_allocator *a, const char *text, notebook *book)
{
    dnd_content *c = nullptr;
    if (dnd_content_create(a, &c) != DND_OK)
        return nullptr;
    if (book != nullptr)
        CHECK(dnd_content_add_function(c, "record", "v:int -> int", write_down, book) == DND_OK);
    (void)dnd_content_add(c, "core.grim", CORE, strlen(CORE));
    (void)dnd_content_add(c, "test.grim", text, strlen(text));
    (void)dnd_content_link(c);
    return c;
}

// Runs `code` as the action of a rat and compares what it records.
static void script(const char *code, const i64 *want, u32 n, int line)
{
    static char text[4096];
    notebook book = {};
    snprintf(text, sizeof text,
             "fn fib(n: int) -> int { if n < 2 { return n }; return fib(n - 1) + fib(n - 2) }\n"
             "fn twice(a: int, b: int = 3) -> int = a * 2 + b\n"
             "effect counter \"Counter\" { vars n = 5; on turn_start { n += 1; record(n) } }\n"
             "action test \"Test\" { universal; use { %s } }\n", code);
    dnd_content *c = compile(nullptr, text, &book);
    dnd_session *s = nullptr;
    if (dnd_content_diagnostic_count(c) > 0)
        fprintf(stderr, "%s: %s\n", code, dnd_content_diagnostic(c, 0).message);
    check(dnd_session_create(c, nullptr, &s) == DND_OK, "session", line);
    if (s != nullptr) {
        dnd_command cmd = {.type = DND_CMD_SPAWN, .def = dnd_content_find(c, "monster", "rat"), .a = 1};
        check(dnd_submit(s, &cmd) == DND_OK, "spawn", line);
        cmd = (dnd_command){.type = DND_CMD_USE, .actor = 1, .def = dnd_content_find(c, "action", "test")};
        const dnd_status st = dnd_submit(s, &cmd);
        check(st == DND_OK, dnd_last_error(s).reason, line);
        bool same = book.n == n;
        for (u32 i = 0; i < n && same; i++)
            same = book.got[i] == want[i];
        check(same, code, line);
        for (u32 i = 0; i < book.n && !same; i++)
            fprintf(stderr, "  recorded %lld\n", (long long)book.got[i]);
    }
    dnd_session_destroy(s);
    dnd_content_destroy(c);
}
#define SCRIPT(code, ...) \
    script((code), (const i64[]){__VA_ARGS__}, sizeof((const i64[]){__VA_ARGS__}) / sizeof(i64), __LINE__)

static void test_scripts(void)
{
    SCRIPT("record(1 + 2 * 3 - 4); record((1 + 2) * 3); record(-7 / 2); record(7 % 4)", 3, 9, -4, 3);
    SCRIPT("record(3 > 2 && !(1 == 2) || false ? 10 : 20); record(2 <= 2 ? 1 : 0)", 10, 1);
    SCRIPT("let a = 5; a += 2; a -= 1; a *= 3; record(a); let b: int = a > 10 ? a : 0; record(b)", 18, 18);
    SCRIPT("let n = 0; while true { n += 1; if n == 3 { continue }; if n > 5 { break }; record(n) }", 1, 2, 4, 5);
    SCRIPT("for i in 1..3 { record(i * i) }; for i in 3..1 { record(100) }", 1, 4, 9);
    SCRIPT("record(fib(10)); record(twice(4)); record(twice(4, 1)); record(twice(b: 0, a: 7))", 55, 11, 9, 14);
    SCRIPT("each t in [self] { record(t.hp); record(t.max_hp) }", 7, 7);
    SCRIPT("each t in creatures_near(self, 60) { record(1) }; record(count(targets))", 0);
    SCRIPT("record(self.type == beast ? 1 : 0); record(self.size == tiny ? 1 : 0); record(self.type in [beast] ? 1 : 0)",
           1, 1, 1);
    SCRIPT("record(min(3, 5)); record(max(3, 5)); record(abs(-4)); record(mod(dex)); record(mod(str))", 3, 5, 4, 0, -4);
    SCRIPT("record(record(21))", 21, 42);
    SCRIPT("let r = roll(3d1 + 4); record(r)", 7);
    SCRIPT("damage(self, [2d1 fire, 3 cold]); record(self.hp)", 2);
    SCRIPT("if false { record(1) } else if true { record(2) } else { record(3) }", 2);
    SCRIPT("let x = 1; { let x = 2; record(x) }; record(x)", 2, 1);
    SCRIPT("each t in creatures_near(self, 60) where t.hp > 3 && it.hp > 3 { record(t.hp) }; record(1)", 1);
    SCRIPT("record(9_000); record(1 minute); record(2 hours); record(1 mile)", 9000, 60, 7200, 5280);
}

static void refused_content(const char *text, u32 line_no, const char *part, int line)
{
    dnd_content *c = compile(nullptr, text, nullptr);
    bool found = false;
    for (u32 i = 0; i < dnd_content_diagnostic_count(c); i++) {
        const dnd_diagnostic d = dnd_content_diagnostic(c, i);
        found |= d.line == line_no && strstr(d.message, part) != nullptr && strcmp(d.file, "test.grim") == 0;
    }
    check(found, part, line);
    for (u32 i = 0; i < dnd_content_diagnostic_count(c) && !found; i++)
        fprintf(stderr, "  %u: %s\n", dnd_content_diagnostic(c, i).line, dnd_content_diagnostic(c, i).message);
    dnd_session *s = nullptr;
    check(dnd_session_create(c, nullptr, &s) != DND_OK, "a session with broken content", line);
    dnd_content_destroy(c);
}
#define REFUSED(text, line_no, part) refused_content((text), (line_no), (part), __LINE__)

static void test_diagnostics(void)
{
    REFUSED("action a \"A\" {\n  universal\n  use { dance(self) }\n}", 3, "dance");
    REFUSED("action a \"A\" { use { let x = 1; x = self } }", 1, "");
    REFUSED("action a \"A\" { use { record(1 + ) } }", 1, "");
    REFUSED("monster rat \"Rat\" { size tiny }", 1, "already defined");
    REFUSED("monster cat \"Cat\" {\n  size enormous\n}", 2, "enormous");
    REFUSED("monster cat \"Cat\" {\n  colour black\n}", 2, "colour");
    REFUSED("monster cat \"Cat\" {\n  size tiny\n", 3, "unbalanced braces");
    REFUSED("fn f(a: int = 1, b: int) -> int = a", 1, "optional");
    REFUSED("dragon fafnir \"Fafnir\" { }", 1, "dragon");
    REFUSED("effect e \"E\" {\n  bonus armour 1\n}", 2, "armour");
    REFUSED("effect e \"E\" {\n  on sneeze { }\n}", 2, "sneeze");
    REFUSED("action a \"A\" { range 5\n  use { missing_effect(self) }\n}", 2, "missing_effect");
    REFUSED("action a \"A\" { use { apply(self, nowhere) } }", 1, "nowhere");
    REFUSED("fn f(a: int) -> int = a\nfn g() -> int = f()", 2, "");
    REFUSED("fn f(a: int) -> int = a\nfn g() -> int = f(1, 2)", 2, "");
    REFUSED("patch monster unicorn { hp 3 }", 1, "unicorn");
    REFUSED("monster cat \"Cat\" { size tiny; type beast; ac 10; hp 7 2d6; speed 999999 }", 1, "out of range");
}

// --- modding ---------------------------------------------------------------------------------------------------------
static void test_patches(void)
{
    dnd_content *c = compile(nullptr,
                             "patch monster rat { hp 50 }\n"
                             "monster giant_rat \"Giant Rat\" extends rat { size small; ac 13 }\n"
                             "override terrain floor \"Marble\" { }\n", nullptr);
    CHECK(dnd_content_diagnostic_count(c) == 0);
    const dnd_def rat = dnd_content_find(c, "monster", "rat"), giant = dnd_content_find(c, "monster", "giant_rat");
    CHECK(db_monster(c, rat)->hp_avg == 50 || db_monster(c, rat)->hp_fixed.k == 50);
    CHECK(db_monster(c, giant)->size == SZ_SMALL && db_monster(c, giant)->ac.k == 13);
    CHECK(db_monster(c, giant)->ctype == db_monster(c, rat)->ctype);
    CHECK(strcmp(dnd_def_name(c, dnd_content_find(c, "terrain", "floor")), "Marble") == 0);
    CHECK(strcmp(dnd_def_kind(c, rat), "monster") == 0 && strcmp(dnd_def_id(c, giant), "giant_rat") == 0);
    CHECK(dnd_content_count(c, "monster") == 2 && dnd_content_at(c, "monster", 1) == giant);
    CHECK(dnd_content_find(c, "monster", "cat") == 0 && dnd_content_find(c, "nonsense", "rat") == 0);
    CHECK(dnd_def_id(c, 999'999) != nullptr);
    dnd_content_destroy(c);
}

// --- memory ----------------------------------------------------------------------------------------------------------
static dnd_status small_game(const dnd_allocator *a)
{
    dnd_content *c = nullptr;
    dnd_session *s = nullptr;
    dnd_status st = dnd_content_create(a, &c);
    if (st == DND_OK)
        st = dnd_content_add(c, "core.grim", CORE, strlen(CORE));
    static const char more[] = "effect weak \"Weak\" { bonus save 1d4; duration 1 minute }\n"
                               "action curse \"Curse\" { universal; target creature; range 60; use { each t in targets { "
                               "if !save(t, con, 10) { apply(t, weak); damage(t, 1d4 fire) } } } }\n";
    if (st == DND_OK)
        st = dnd_content_add(c, "more.grim", more, strlen(more));
    if (st == DND_OK)
        st = dnd_content_link(c);
    if (st == DND_E_LINK && dnd_content_diagnostic_count(c) > 0)
        fprintf(stderr, "  %s\n", dnd_content_diagnostic(c, 0).message);
    if (st == DND_OK)
        st = dnd_session_create(c, &(dnd_config){.seed = 4, .entities = 8, .effects = 8, .items = 8}, &s);
    static const char *const requests[] = {
        "{\"op\":\"map\",\"map\":1,\"width\":8,\"height\":8,\"terrain\":\"floor\"}",
        "{\"op\":\"spawn\",\"monster\":\"rat\",\"at\":[1,1,0,1]}",
        "{\"op\":\"spawn\",\"monster\":\"rat\",\"at\":[2,1,0,1]}",
        "{\"op\":\"use\",\"actor\":1,\"action\":\"curse\",\"target\":2}", "{\"op\":\"sheet\",\"actor\":2}",
        "{\"op\":\"save_game\"}", "{\"op\":\"start_combat\"}", "{\"op\":\"end_turn\"}"};
    for (u32 i = 0; i < countof(requests) && st == DND_OK; i++) {
        const u64 before = dnd_state_hash(s);
        const char *r = dnd_call(s, requests[i], strlen(requests[i]));
        if (strstr(r, "out_of_memory") != nullptr) {
            st = DND_E_NOMEM;
            CHECK(dnd_state_hash(s) == before || strcmp(r, "{\"status\":\"out_of_memory\"}") == 0);
        } else if (strstr(r, "\"status\":\"ok\"") == nullptr) {
            fprintf(stderr, "%s\n", r);
            st = DND_E_STATE;
        }
    }
    dnd_session_destroy(s);
    dnd_content_destroy(c);
    return st;
}

static void test_memory(void)
{
    watcher w = {};
    const dnd_allocator a = {watch, &w};
    CHECK(small_game(&a) == DND_OK);
    CHECK(w.live == 0 && w.blocks == 0 && !w.cheated);
    // Running out of memory at any point is reported, leaks nothing and corrupts nothing.
    usize reached = 0;
    for (usize n = 1; n < 100'000; n++) {
        w = (watcher){.fail_at = n};
        const dnd_status st = small_game(&a);
        if (st == DND_OK)
            break;
        reached = n;
        if (st != DND_E_NOMEM || w.live != 0 || w.cheated) {
            fprintf(stderr, "  allocation %zu: status %d, %zu bytes left\n", n, (int)st, w.live);
            check(false, "out of memory", __LINE__);
            break;
        }
    }
    CHECK(reached > 50);
}

// The same with the whole SRD.
static dnd_content *srd_content(void)
{
    static dnd_content *c;
    if (c == nullptr) {
        CHECK(dnd_content_create(nullptr, &c) == DND_OK && dnd_content_add_srd(c) == DND_OK);
        CHECK(dnd_content_link(c) == DND_OK && dnd_content_diagnostic_count(c) == 0);
    }
    return c;
}

static dnd_status compile_srd(const dnd_allocator *a)
{
    dnd_content *c = nullptr;
    dnd_status st = dnd_content_create(a, &c);
    if (st == DND_OK)
        st = dnd_content_add_srd(c);
    if (st == DND_OK)
        st = dnd_content_link(c);
    dnd_content_destroy(c);
    return st;
}

static dnd_status large_game(const dnd_allocator *a)
{
    dnd_session *s = nullptr;
    dnd_status st = dnd_session_create(srd_content(),
                                       &(dnd_config){.alloc = *a, .seed = 4, .entities = 4, .effects = 8, .items = 8},
                                       &s);
    static const char *const requests[] = {
        "{\"op\":\"map\",\"map\":1,\"width\":30,\"height\":30,\"terrain\":\"floor\"}",
        "{\"op\":\"spawn\",\"monster\":\"lich\",\"at\":[1,1,0,1]}",
        "{\"op\":\"spawn\",\"monster\":\"knight\",\"at\":[9,1,0,1],\"team\":2}",
        "{\"op\":\"spawn\",\"monster\":\"adult_red_dragon\",\"at\":[12,9,0,1],\"team\":2}",
        "{\"op\":\"actions\",\"actor\":1}", "{\"op\":\"reachable\",\"actor\":2}",
        "{\"op\":\"cast\",\"actor\":1,\"spell\":\"fireball\",\"at\":[10,5,0,1],\"force\":true}", "{\"op\":\"cancel\"}",
        "{\"op\":\"definitions\",\"kind\":\"monster\",\"details\":true,\"count\":20}",
        "{\"op\":\"long_rest\",\"targets\":[1,2,3]}"};
    for (u32 i = 0; i < countof(requests) && st == DND_OK; i++)
        if (strstr(dnd_call(s, requests[i], strlen(requests[i])), "\"status\":\"out_of_memory\"") != nullptr)
            st = DND_E_NOMEM;
    dnd_session_destroy(s);
    return st;
}

static void run_dry(dnd_status (*work)(const dnd_allocator *), usize points, const char *what)
{
    watcher w = {.fail_at = SIZE_MAX};
    const dnd_allocator a = {watch, &w};
    const dnd_status fine = work(&a);
    CHECK(fine == DND_OK && w.live == 0 && !w.cheated);
    const usize total = w.calls;
    for (usize i = 1; i <= points && i < total; i++) {
        w = (watcher){.fail_at = points < total ? total * i / (points + 1) : i};
        const usize n = w.fail_at;
        const dnd_status st = work(&a);
        if (st != DND_E_NOMEM || w.live != 0 || w.cheated)
            fprintf(stderr, "  %s, allocation %zu of %zu: status %d, %zu bytes left\n", what, n, total, (int)st,
                    w.live);
        CHECK(st == DND_E_NOMEM && w.live == 0 && !w.cheated);
    }
}

static void test_much_memory(void)
{
    run_dry(compile_srd, 5, "content");
    run_dry(large_game, 400, "game");
}

// --- the public interface --------------------------------------------------------------------------------------------
static const json *query(dnd_session *s, arena *mem, const char *request)
{
    const char *r = dnd_call(s, request, strlen(request));
    const json *j = json_parse(mem, r, strlen(r));
    CHECK(j != nullptr);
    return j;
}

static const char *sample_value(sv type)
{
    static char word[80];
    static const struct {
        const char *type, *value;
    } samples[] = {{"int", "1"}, {"bool", "true"}, {"text", "\"x\""}, {"dice", "\"1d4\""}, {"point", "[1,1,0,1]"},
                   {"points", "[[1,1,0,1]]"}, {"direction", "[1,0]"}, {"creature", "1"}, {"creatures", "[1]"},
                   {"item", "1"}, {"effect", "1"}, {"zone", "1"}, {"ints", "[3]"}, {"choices", "{\"a\":1}"}, {"any",
                    "0"},
                   {"kind", "\"spell\""}};
    for (u32 i = 0; i < countof(samples); i++)
        if (sv_is(type, samples[i].type))
            return samples[i].value;
    if (type.p[0] == '@') {
        dnd_content *c = srd_content();
        char kind[32];
        const u32 n = type.n - 1 - (type.p[type.n - 1] == '*');
        snprintf(kind, sizeof kind, "%.*s", (int)n, type.p + 1);
        const char *id = dnd_def_id(c, dnd_content_at(c, kind, 0));
        snprintf(word, sizeof word, type.p[type.n - 1] == '*' ? "[\"%s\"]" : "\"%s\"", id);
        return word;
    }
    u32 n = 0; // a|b|c: the first word
    while (n < type.n && type.p[n] != '|')
        n++;
    snprintf(word, sizeof word, "\"%.*s\"", (int)n, type.p);
    return word;
}

// The description of the interface is right: names, order, and every parameter is understood.
static void test_schema(void)
{
    static const char *const ops[] = {
#define X(name, text) text,
        DND_COMMAND_LIST(X)
#undef X
    };
    dnd_session *s = nullptr;
    CHECK(dnd_session_create(srd_content(), nullptr, &s) == DND_OK);
    arena mem;
    arena_init(&mem, &s->alloc);
    const json *schema = query(s, &mem, "{\"op\":\"schema\"}");
    static const char *const sections[] = {"commands", "queries"};
    for (u32 k = 0; k < countof(sections); k++) {
        u32 i = 0;
        for (const json *op = json_get(schema, sections[k])->child; op != nullptr; op = op->next, i++) {
            const sv name = json_str(op, "op");
            if (k == 0)
                CHECK(i < countof(ops) && sv_is(name, ops[i]));
            CHECK(json_str(op, "text").n > 5);
            for (const json *p = json_get(op, "params")->child; p != nullptr; p = p->next) {
                char request[1'024]; // the parameter and whatever else is required
                int n = snprintf(request, sizeof request, "{\"op\":\"%.*s\"", (int)name.n, name.p);
                for (const json *q = json_get(op, "params")->child; q != nullptr; q = q->next)
                    if (q == p || json_int(q, "required", 0) != 0)
                        n += snprintf(request + n, sizeof request - (usize)n, ",\"%.*s\":%s",
                                      (int)json_str(q, "name").n,
                                      json_str(q, "name").p, sample_value(json_str(q, "type")));
                snprintf(request + n, sizeof request - (usize)n, "}");
                const json *error = json_get(query(s, &mem, request), "error");
                const sv reason = error != nullptr ? json_str(error, "reason") : (sv){};
                if (sv_is(reason, "unknown_parameter") || sv_is(reason, "unknown_op") || sv_is(reason, "bad_point") ||
                    (sv_is(reason, "unknown_definition") && !sv_is(name, "definition")))
                    check(false, request, __LINE__);
                if (dnd_pending(s) != nullptr)
                    CHECK(dnd_cancel(s) == DND_OK);
            }
        }
        CHECK(k == 1 || i == countof(ops));
    }
    CHECK(json_get(schema, "events")->count == DND_EV_COUNT - 1);
    arena_free(&mem);
    dnd_session_destroy(s);
}

static void test_api(void)
{
    dnd_content *c = nullptr;
    CHECK(dnd_content_create(nullptr, &c) == DND_OK);
    dnd_session *s = nullptr;
    CHECK(dnd_session_create(c, nullptr, &s) != DND_OK); // not linked yet
    CHECK(dnd_content_add(c, "core.grim", CORE, strlen(CORE)) == DND_OK && dnd_content_link(c) == DND_OK);
    CHECK(dnd_session_create(c, nullptr, &s) == DND_OK);
    CHECK(strcmp(dnd_status_name(DND_E_RANGE), "out_of_range") == 0 && dnd_status_name(12345) != nullptr);
    CHECK(dnd_submit(s, nullptr) == DND_E_ARG && dnd_submit(nullptr, nullptr) == DND_E_ARG);
    CHECK(dnd_submit(s, &(dnd_command){.type = 9999}) == DND_E_ARG);
    CHECK(dnd_answer(s, (int64_t[]){1}, 1) == DND_E_STATE && dnd_cancel(s) == DND_E_STATE);
    CHECK(dnd_pending(s) == nullptr && dnd_current_turn(s) == 0 && dnd_distance(s, 1, 2) == dnd_distance(s, 2, 1));
    dnd_entity e;
    CHECK(dnd_get_entity(s, 77, &e) == DND_E_NOT_FOUND);
    for (int i = 0; i < 40; i++) { // more than the tables hold at first
        CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_SPAWN, .def = dnd_content_find(c, "monster", "rat"),
                                           .a = i % 3}) == DND_OK);
        dnd_event ev;
        u32 events = 0;
        while (dnd_next_event(s, &ev))
            events++;
        CHECK(events > 0 && !dnd_next_event(s, &ev));
    }
    dnd_id ids[8];
    CHECK(dnd_list_entities(s, ids, 8) == 40 && dnd_get_entity(s, ids[7], &e) == DND_OK && e.hp == 7);
    // A saved game loads only with the content it was played with, and only undamaged.
    static alignas(max_align_t) unsigned char file[1 << 20];
    size_t size = 0;
    CHECK(dnd_save(s, file, 10, &size) == DND_E_LIMIT && size > 10 && size < sizeof file);
    CHECK(dnd_save(s, file, sizeof file, &size) == DND_OK);
    const uint64_t hash = dnd_state_hash(s);
    dnd_session *other = nullptr, *foreign = nullptr;
    CHECK(dnd_session_create(c, &(dnd_config){.seed = 9}, &other) == DND_OK && dnd_load(other, file, size) == DND_OK);
    CHECK(dnd_state_hash(other) == hash);
    CHECK(dnd_session_create(srd_content(), nullptr, &foreign) == DND_OK);
    CHECK(dnd_load(foreign, file, size) == DND_E_VERSION);
    memmove(file + 1, file, size);
    CHECK(dnd_load(other, file + 1, size) == DND_OK); // wherever it lies in memory
    file[1 + size / 2] ^= 4;
    CHECK(dnd_load(other, file + 1, size) == DND_E_FORMAT && dnd_load(other, file + 1, size / 2) == DND_E_FORMAT);
    CHECK(dnd_load(other, nullptr, 0) == DND_E_FORMAT && dnd_state_hash(other) == hash);
    dnd_session_destroy(foreign);
    dnd_session_destroy(other);
    dnd_session_destroy(s);
    dnd_content_destroy(c);
    dnd_session_destroy(nullptr);
    dnd_content_destroy(nullptr);
}

static void test_lists(void) // the structured queries say the same as the JSON ones
{
    dnd_session *s = nullptr;
    dnd_content *c = srd_content();
    CHECK(dnd_session_create(c, nullptr, &s) == DND_OK);
    arena mem;
    arena_init(&mem, &s->alloc);
    (void)query(s, &mem, "{\"op\":\"map\",\"map\":1,\"width\":20,\"height\":20,\"terrain\":\"floor\"}");
    (void)query(s, &mem, "{\"op\":\"spawn\",\"monster\":\"mage\",\"at\":[3,3,0,1]}");
    dnd_action_info actions[200];
    dnd_spell_info spells[100];
    const u32 n = dnd_list_actions(s, 1, actions, countof(actions)), k = dnd_list_spells(s, 1, spells, countof(spells));
    const json *menu = query(s, &mem, "{\"op\":\"actions\",\"actor\":1}");
    CHECK(n > 10 && n == json_get(menu, "actions")->count && k == json_get(menu, "spells")->count);
    u32 i = 0;
    for (const json *a = json_get(menu, "actions")->child; a != nullptr && i < n; a = a->next, i++)
        CHECK(sv_is(json_str(a, "action"), dnd_def_id(c, actions[i].action)) &&
              (json_int(a, "available", 0) != 0) == actions[i].available &&
              sv_is(json_str(a, "cost"), actions[i].cost) &&
              json_int(a, "uses_left", -1) == actions[i].uses_left);
    dnd_point path[32];
    int32_t cost = 0;
    CHECK(dnd_find_path(s, 1, (dnd_point){8, 3, 0, 1, 0}, 0, 0, path, countof(path), &cost) == 5 && cost == 25);
    CHECK(dnd_find_path(s, 1, (dnd_point){99, 3, 0, 1, 0}, 0, 0, path, countof(path), &cost) == 0);
    CHECK(dnd_find_path_to(s, 1, 999, 5, 0, path, countof(path), &cost) == 0);
    (void)query(s, &mem, "{\"op\":\"spawn\",\"monster\":\"ogre\",\"at\":[9,3,0,1]}");
    CHECK(dnd_find_path_to(s, 1, 2, 0, 0, path, countof(path), &cost) == 5 && cost == 25);
    CHECK(dnd_find_path_to(s, 2, 1, 10, 0, path, countof(path), &cost) == 4 && cost == 20);
    CHECK(dnd_list_actions(s, 5, actions, 1) == 0);
    arena_free(&mem);
    dnd_session_destroy(s);
}

// --- paths -----------------------------------------------------------------------------------------------------------
static i32 movement_spent(dnd_session *s, dnd_id who, dnd_point *at, bool *fell)
{
    i32 feet = 0;
    dnd_event ev;
    *fell = false;
    while (dnd_next_event(s, &ev))
        if (ev.type == DND_EV_MOVED && ev.u.moved.who == who) {
            feet += ev.u.moved.cost;
            *at = ev.u.moved.to;
            *fell |= strcmp(ev.u.moved.mode, "fall") == 0;
        }
    return feet;
}

static u32 below(rng *dice, u32 n) { return rng_u32(dice) % n; }

static dnd_session *wilderness(u32 seed, rng *dice) // hills, water and trees, with all sorts of creatures between them
{
    static const char *const grounds[] = {"wall", "rubble", "deep_water", "shallow_water", "tree", "ladder", "floor"};
    static const char *const kinds[] = {"ogre", "giant_spider", "cat", "crocodile", "giant_eagle", "ghost", "roc",
                                        "hunter_shark"};
    dnd_content *c = srd_content();
    dnd_session *s = nullptr;
    CHECK(dnd_session_create(c, &(dnd_config){.seed = seed}, &s) == DND_OK);
    (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_MAP, .point.map = 1, .a = 24, .b = 20,
                                       .d = (i32)(seed / 2 % 3)}); // squares and hexagons
    for (u32 i = 0; i < 120; i++) {
        const dnd_point p = {(i16)below(dice, 24), (i16)below(dice, 20), 0, 1, 0};
        (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_TERRAIN, .path = &p, .path_count = 1,
                                           .a = (i32)below(dice, 4),
                                           .def = dnd_content_find(c, "terrain", grounds[i % countof(grounds)])});
    }
    if (seed % 3 == 0)
        (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_SET, .text = "underwater", .a = 1, .point.map = 1});
    for (u32 i = 0; i < countof(kinds); i++)
        (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_SPAWN, .def = dnd_content_find(c, "monster", kinds[i]),
                                           .a = i % 2,
                                           .point = {(i16)below(dice, 24), (i16)below(dice, 20), 0, 1, 0}});
    return s;
}

static void test_paths(void) // what a way is said to cost is what it costs to go there
{
    u32 found = 0;
    for (u32 seed = 1; seed <= 6; seed++) {
        rng dice;
        rng_seed(&dice, seed, 0);
        dnd_session *s = wilderness(seed, &dice);
        for (u32 i = 0; i < 25; i++) {
            const dnd_id who = 1 + below(&dice, 8);
            const u32 mode = below(&dice, MM_COUNT + 1);
            const dnd_point to = {(i16)below(&dice, 24), (i16)below(&dice, 20), (i16)below(&dice, 7), 1, 0};
            dnd_point path[256], at = {};
            i32 cost = 0;
            const u32 n = dnd_find_path(s, who, to, 0, mode, path, countof(path), &cost);
            const dnd_status st = dnd_submit(s,
                                             &(dnd_command){.type = DND_CMD_MOVE, .actor = who, .point = to,
                                                            .a = (i32)mode});
            bool fell = false;
            const i32 spent = movement_spent(s, who, &at, &fell);
            if (st == DND_OK && !fell) {
                found++;
                CHECK(n > 0 && spent == cost && at.x == to.x && at.y == to.y && at.z == path[n - 1].z);
            } else {
                CHECK(n == 0 || fell);
            }
            (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_SET, .target = who, .text = "hp", .a = 40});
            (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_UNAPPLY, .target = who, .def = s->db->wk.prone});
        }
        for (dnd_id who = 1; who <= 8; who++) { // the survey of all cells finds what a search for each of them does
            ent *e = E(s, who);
            const enum move_mode mode = way_to(s, e, e->pos, MM_ANY);
            reach_map around;
            CHECK(survey_reach(s, e, mode, 30, &around) == DND_OK && around.cost != nullptr);
            for (i32 y = 0; y < around.deep; y++)
                for (i32 x = 0; x < around.wide; x++) {
                    point path[64], to = {.x = (i16)(around.x0 + x), .y = (i16)(around.y0 + y), .map = 1};
                    if ((x + 2 * y + (i32)who) % 7 != 0)
                        continue; // a sample will do
                    to.z = usual_level(s, e, to);
                    enum move_mode how = mode;
                    u32 n = 0;
                    i32 cost = 0;
                    CHECK(find_path(s, e, (goal){.at = to}, &how, 30, path, countof(path), &n, &cost) == DND_OK);
                    if (to.x != e->pos.x || to.y != e->pos.y)
                        CHECK(around.cost[y * around.wide + x] == (n > 0 ? cost : -1));
                }
            reach_free(s, &around);
        }
        dnd_session_destroy(s);
    }
    CHECK(found > 25);
}

// --- free maps -------------------------------------------------------------------------------------------------------
static void paint(dnd_session *s, const char *terrain, i32 height, i32 x0, i32 y0, i32 x1, i32 y1)
{
    static dnd_point cells[16'384];
    u32 n = 0;
    for (i32 y = y0; y <= y1; y++)
        for (i32 x = x0; x <= x1 && n < countof(cells); x++)
            cells[n++] = (dnd_point){(i16)x, (i16)y, 0, 1, 0};
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_TERRAIN, .path = cells, .path_count = n, .a = height,
                                       .def = dnd_content_find(srd_content(), "terrain", terrain)}) == DND_OK);
}

static dnd_session *open_field(i32 wide, i32 high)
{
    dnd_session *s = nullptr;
    CHECK(dnd_session_create(srd_content(), &(dnd_config){.seed = 1}, &s) == DND_OK);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_MAP, .point.map = 1, .a = wide, .b = high,
                                       .d = DND_GRID_FREE}) == DND_OK);
    return s;
}

static dnd_id put(dnd_session *s, const char *monster, i32 x, i32 y, i32 team)
{
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_SPAWN, .a = team, .point = {(i16)x, (i16)y, 0, 1, 0},
                                       .def = dnd_content_find(srd_content(), "monster", monster)}) == DND_OK);
    u32 last = 0;
    for (u32 i = 1; i <= 64; i++)
        last = E(s, i) != nullptr ? i : last;
    return last;
}

static i32 path_cost(dnd_session *s, dnd_id who, dnd_point to, i32 within, u32 mode, dnd_point *path, u32 *n)
{
    i32 cost = 0;
    *n = dnd_find_path(s, who, to, within, mode, path, 64, &cost);
    return cost;
}

static void test_straight_ways(void)
{
    dnd_session *s = open_field(200, 120);
    const dnd_id who = put(s, "knight", 30, 60, 1);
    dnd_point path[64];
    u32 n;
    rng dice;
    rng_seed(&dice, 7, 0);
    for (u32 i = 0; i < 40; i++) { // in the open one goes straight on in any direction
        const dnd_point to = {(i16)(2 + below(&dice, 190)), (i16)(2 + below(&dice, 110)), 0, 1, 0};
        const i32 d2 = (to.x - 30) * (to.x - 30) + (to.y - 60) * (to.y - 60);
        const i32 cost = path_cost(s, who, to, 0, 0, path, &n);
        CHECK(d2 == 0 || (n == 1 && cost == (i32)isqrt_up((u64)d2)));
    }
    // Around the end of a wall: two straight lines that touch its corner.
    paint(s, "wall", 0, 60, 0, 61, 79);
    i32 cost = path_cost(s, who, (dnd_point){92, 60, 0, 1, 0}, 0, 0, path, &n);
    CHECK(n >= 2 && n <= 4 && cost >= 74 && cost <= 78); // 2 * hypot(31, 21) = 74.9
    // Swamp costs twice as much, so it pays to skirt it.
    paint(s, "rubble", 0, 100, 40, 130, 80);
    cost = path_cost(s, who, (dnd_point){92, 60, 0, 1, 0}, 0, 0, path, &n);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_PLACE, .actor = who, .point = {92, 45, 0, 1, 0}}) == DND_OK);
    cost = path_cost(s, who, (dnd_point){140, 45, 0, 1, 0}, 0, 0, path, &n);
    CHECK(cost > 48 && cost < 58);
    cost = path_cost(s, who, (dnd_point){115, 60, 0, 1, 0}, 0, 0, path, &n);
    CHECK(cost > 30 && cost < 50); // in the middle of it there is no way around
    dnd_session_destroy(s);
}

static void test_heights(void)
{
    dnd_session *s = open_field(120, 60);
    const dnd_id who = put(s, "commoner", 20, 30, 1); // Speed 30, no Climb Speed
    dnd_point path[64], at = {};
    u32 n;
    bool fell;
    for (i32 i = 0; i < 20; i++) // a slope of 45 degrees up to a plateau, which ends in a cliff
        paint(s, "floor", i, 40 + i, 0, 40 + i, 59);
    paint(s, "floor", 20, 60, 0, 79, 59);
    i32 cost = path_cost(s, who, (dnd_point){70, 30, 20, 1, 0}, 0, 0, path, &n);
    CHECK(n > 0 && cost == 50); // slopes cost nothing extra
    CHECK(path_cost(s, who, (dnd_point){100, 30, 0, 1, 0}, 0, 1, path, &n) == 0 && n == 0); // nobody walks off a cliff
    cost = path_cost(s, who, (dnd_point){100, 30, 0, 1, 0}, 0, 2, path, &n); // but climbing down works
    CHECK(n > 0 && cost >= 80 + 20 && cost <= 80 + 2 * 24);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_MOVE, .actor = who, .point = {100, 30, 0, 1, 0}, .a = 2}) ==
          DND_OK);
    const i32 spent = movement_spent(s, who, &at, &fell);
    CHECK(iabs(spent - cost) <= 1 && at.x == 100 && at.z == 0 && !fell);
    cost = path_cost(s, who, (dnd_point){70, 30, 20, 1, 0}, 0, 2, path, &n); // up the cliff again
    CHECK(n > 0 && cost >= 30 + 38 && cost <= 30 + 48);
    // A ledge as high as a table takes some climbing, too, but no special mode.
    paint(s, "floor", 4, 100, 0, 110, 20);
    cost = path_cost(s, who, (dnd_point){105, 10, 4, 1, 0}, 0, 0, path, &n);
    CHECK(n > 0 && cost == (i32)isqrt_up(25 + 400) + 8);
    dnd_session_destroy(s);
}

static void test_turns_on_foot(void) // movement is counted to a fraction of a foot
{
    dnd_session *s = open_field(200, 60);
    const dnd_id who = put(s, "knight", 20, 30, 1);
    put(s, "knight", 190, 50, 2);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_START_COMBAT}) == DND_OK);
    while (dnd_current_turn(s) != who)
        CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_END_TURN}) == DND_OK);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_MOVE, .actor = who, .point = {120, 41, 0, 1, 0}}) == DND_OK);
    dnd_point at = {};
    bool fell;
    i32 spent = movement_spent(s, who, &at, &fell);
    CHECK(spent == 29 && (at.x - 20) * (at.x - 20) + (at.y - 30) * (at.y - 30) > 29 * 29 &&
          (at.x - 20) * (at.x - 20) + (at.y - 30) * (at.y - 30) <= 31 * 31);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_MOVE, .actor = who, .point = {120, 41, 0, 1, 0}}) ==
          DND_E_NO_MOVEMENT);
    dnd_session_destroy(s);
}

static void test_roaming(void) // hills, cliffs, water and walls: what a way is said to cost is what it costs
{
    static const char *const kinds[] = {"ogre",        "giant_spider", "cat", "crocodile",
                                        "giant_eagle", "ghost",        "roc", "knight"};
    u32 found = 0, reached = 0;
    for (u32 seed = 1; seed <= 4; seed++) {
        rng dice;
        rng_seed(&dice, seed, 0);
        dnd_session *s = open_field(110, 90);
        for (u32 i = 0; i < 40; i++) {
            const i32 x = (i32)below(&dice, 100), y = (i32)below(&dice, 80), w = 2 + (i32)below(&dice, 12);
            static const char *const grounds[] = {"wall", "rubble", "deep_water", "shallow_water", "floor", "floor"};
            const char *t = grounds[i % countof(grounds)];
            paint(s, t, t[0] == 'f' ? (i32)below(&dice, 15) : 0, x, y, imin(x + w, 109),
                  imin(y + 2 + (i32)below(&dice, 12), 89));
        }
        if (seed == 4)
            (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_SET, .text = "underwater", .a = 1, .point.map = 1});
        for (u32 i = 0; i < countof(kinds); i++)
            put(s, kinds[i], 5 + (i32)below(&dice, 100), 5 + (i32)below(&dice, 80), (i32)(i % 2));
        for (u32 i = 0; i < 60; i++) {
            const dnd_id who = 1 + below(&dice, 8);
            const u32 mode = below(&dice, MM_COUNT + 1);
            const point here = E(s, who)->pos;
            const dnd_point to = {(i16)iclamp(here.x + (i32)below(&dice, 61) - 30, 0, 109),
                                  (i16)iclamp(here.y + (i32)below(&dice, 61) - 30, 0, 89), (i16)below(&dice, 20), 1, 0};
            dnd_point path[256], at = {};
            i32 cost = 0;
            const u32 n = dnd_find_path(s, who, to, 0, mode, path, countof(path), &cost);
            const dnd_status st = dnd_submit(s, &(dnd_command){.type = DND_CMD_MOVE, .actor = who, .point = to,
                                                               .a = (i32)mode});
            bool fell = false;
            const i32 spent = movement_spent(s, who, &at, &fell);
            if (st == DND_OK && !fell && n > 0) {
                found++;
                CHECK(iabs(spent - cost) <= 1 && at.x == to.x && at.y == to.y && at.z == path[n - 1].z);
            } else {
                CHECK(n == 0 || fell);
            }
            (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_SET, .target = who, .text = "hp", .a = 40});
            (void)dnd_submit(s, &(dnd_command){.type = DND_CMD_UNAPPLY, .target = who, .def = s->db->wk.prone});
        }
        for (dnd_id who = 1; who <= 8; who++) { // the survey of all places finds what a search for each of them does
            ent *e = E(s, who);
            const enum move_mode mode = way_to(s, e, e->pos, MM_ANY);
            reach_map around;
            CHECK(survey_reach(s, e, mode, 30, &around) == DND_OK && around.cost != nullptr);
            for (i32 y = 0; y < around.deep; y += 9)
                for (i32 x = (i32)who % 9; x < around.wide; x += 9) {
                    point path[64], to = {.x = (i16)(around.x0 + x), .y = (i16)(around.y0 + y), .map = 1};
                    to.z = usual_level(s, e, to);
                    enum move_mode how = mode;
                    u32 n = 0;
                    i32 cost = 0;
                    CHECK(find_path(s, e, (goal){.at = to}, &how, 32, path, countof(path), &n, &cost) == DND_OK);
                    const i32 said = around.cost[y * around.wide + x];
                    if (said > 0 && mode == MM_WALK) {
                        CHECK(n > 0 && iabs(said - cost) <= 1);
                        reached++;
                    } else if (said < 0 && mode == MM_WALK) {
                        CHECK(n == 0 || cost > 28);
                    }
                }
            reach_free(s, &around);
        }
        dnd_session_destroy(s);
    }
    CHECK(found > 60 && reached > 60);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } tests[] = {{"arithmetic", test_arithmetic}, {"random_numbers", test_random_numbers}, {"dice", test_dice},
                 {"json", test_json}, {"containers", test_containers}, {"scripts", test_scripts},
                 {"diagnostics", test_diagnostics}, {"patches", test_patches}, {"memory",
                  test_memory}, {"much_memory", test_much_memory},
                 {"schema", test_schema}, {"api", test_api}, {"lists", test_lists}, {"paths", test_paths},
                 {"straight_ways", test_straight_ways}, {"heights", test_heights},
                 {"turns_on_foot", test_turns_on_foot}, {"roaming", test_roaming}};
    for (u32 i = 0; i < countof(tests); i++) {
        bool wanted = argc < 2;
        for (int k = 1; k < argc; k++)
            wanted |= strcmp(argv[k], tests[i].name) == 0;
        if (!wanted)
            continue;
        current = tests[i].name;
        const int before = failures, first = checks;
        tests[i].run();
        printf("%s %s (%d checks)\n", failures == before ? "ok  " : "FAIL", current, checks - first);
    }
    dnd_content_destroy(srd_content());
    printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
