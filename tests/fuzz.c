// Feeds damaged input to everything that takes input from outside: requests, content packs, saved games. Nothing may
// crash, hang or trip a sanitizer; whatever is refused must leave the game alone.
//   fuzz requests|content|saves [--seed N] [--runs N]
// Built with -DFUZZ_WITH=requests|content|saves and -fsanitize=fuzzer it is a libFuzzer target instead.
#include "engine/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static dnd_content *srd;

static void fatal(const char *what)
{
    fprintf(stderr, "FAILED: %s\n", what);
    abort();
}

static dnd_session *new_game(u64 seed, enum grid_kind grid)
{
    static const char *const maps[] = {
        "{\"op\":\"map\",\"map\":1,\"width\":16,\"height\":12,\"terrain\":\"floor\",\"light\":\"bright\"}",
        "{\"op\":\"map\",\"map\":1,\"width\":16,\"height\":12,\"grid\":\"hex\"}",
        "{\"op\":\"map\",\"map\":1,\"width\":16,\"height\":12,\"grid\":\"hex_flat\"}",
        "{\"op\":\"map\",\"map\":1,\"width\":48,\"height\":40,\"grid\":\"free\"}"};
    const char *const opening[] = {
        maps[grid],
        "{\"op\":\"spawn\",\"monster\":\"mage\",\"at\":[3,3,0,1],\"team\":1}",
        "{\"op\":\"spawn\",\"monster\":\"young_red_dragon\",\"at\":[9,5,0,1],\"team\":2}",
        "{\"op\":\"spawn\",\"monster\":\"knight\",\"at\":[4,6,0,1],\"team\":1}",
        "{\"op\":\"give_item\",\"target\":1,\"item\":\"wand_of_fireballs\"}",
        "{\"op\":\"create_character\",\"class\":\"wizard\",\"name\":\"W\",\"at\":[2,8,0,1],\"team\":1}",
    };
    dnd_session *s = nullptr;
    const dnd_config cfg = {.seed = seed};
    if (dnd_session_create(srd, &cfg, &s) != DND_OK)
        fatal("no session");
    for (u32 i = 0; i < countof(opening); i++)
        (void)dnd_call(s, opening[i], strlen(opening[i]));
    while (dnd_pending(s) != nullptr) { // the wizard's choices: always the first ones
        const dnd_decision *d = dnd_pending(s);
        i64 v[64];
        u32 n = d->kind == DND_DECIDE_CONFIRM ? 1 : (u32)imax(d->min, 1);
        for (u32 i = 0; i < n && i < countof(v); i++)
            v[i] = d->kind == DND_DECIDE_NUMBER ? d->min : d->kind == DND_DECIDE_CONFIRM ? 0 : (i64)i;
        if (dnd_answer(s, v, n) < 0)
            (void)dnd_cancel(s);
    }
    return s;
}

// --- targets ---------------------------------------------------------------------------------------------------------
static void requests(const u8 *data, usize size)
{
    dnd_session *s = new_game(1, (enum grid_kind)(size % GRID_COUNT));
    for (usize at = 0; at < size;) { // one request per line
        const u8 *end = memchr(data + at, '\n', size - at);
        const usize n = end != nullptr ? (usize)(end - data) - at : size - at;
        const u64 before = dnd_state_hash(s);
        const bool waiting = dnd_pending(s) != nullptr;
        const char *response = dnd_call(s, (const char *)data + at, n);
        if (response == nullptr || response[0] != '{')
            fatal("no response");
        const bool fine = strncmp(response, "{\"status\":\"ok\"", 14) == 0 ||
                          strncmp(response, "{\"status\":\"pending\"", 19) == 0 ||
                          strstr(response, "\"status\":\"ok\"") != nullptr;
        if (!fine && !waiting && dnd_pending(s) == nullptr && dnd_state_hash(s) != before)
            fatal("a refused request changed the game");
        if (dnd_pending(s) == nullptr && world_fault(&s->w, s->db) != nullptr)
            fatal(world_fault(&s->w, s->db));
        at += n + 1;
    }
    dnd_session_destroy(s);
}

static void content(const u8 *data, usize size)
{
    dnd_content *c = nullptr;
    if (dnd_content_create(nullptr, &c) != DND_OK)
        fatal("no content");
    (void)dnd_content_add(c, "fuzz.grim", (const char *)data, size);
    const dnd_status st = dnd_content_link(c);
    for (u32 i = 0; i < dnd_content_diagnostic_count(c); i++)
        if (dnd_content_diagnostic(c, i).message == nullptr)
            fatal("a diagnostic without a message");
    if (st != DND_OK && dnd_content_diagnostic_count(c) == 0)
        fatal("refused without a diagnostic");
    dnd_content_destroy(c);
}

static void ask_everything(dnd_session *s)
{
    char text[160];
    for (u32 id = 1; id <= 6; id++) {
        static const char *const ops[] = {"sheet", "actions", "attacks", "reachable"};
        for (u32 k = 0; k < countof(ops); k++) {
            snprintf(text, sizeof text, "{\"op\":\"%s\",\"actor\":%u}", ops[k], id);
            (void)dnd_call(s, text, strlen(text));
        }
    }
    static const char *const more[] = {
        "{\"op\":\"state\"}", "{\"op\":\"map_info\",\"light\":true}", "{\"op\":\"cancel\"}", "{\"op\":\"end_turn\"}",
        "{\"op\":\"start_combat\"}", "{\"op\":\"cancel\"}", "{\"op\":\"end_turn\"}", "{\"op\":\"cancel\"}",
        "{\"op\":\"attack\",\"actor\":1,\"target\":2}", "{\"op\":\"cancel\"}", "{\"op\":\"end_combat\"}",
        "{\"op\":\"damage\",\"target\":1,\"dice\":\"200\",\"type\":\"fire\"}", "{\"op\":\"cancel\"}",
        "{\"op\":\"advance_time\",\"seconds\":90000}", "{\"op\":\"cancel\"}",
        "{\"op\":\"long_rest\",\"targets\":[1,2,3,4]}", "{\"op\":\"cancel\"}", "{\"op\":\"remove\",\"target\":2}"};
    for (u32 i = 0; i < countof(more); i++)
        (void)dnd_call(s, more[i], strlen(more[i]));
}

static void saves(const u8 *data, usize size)
{
    dnd_session *s = nullptr;
    const dnd_config cfg = {.seed = 2};
    if (dnd_session_create(srd, &cfg, &s) != DND_OK)
        fatal("no session");
    const u64 before = dnd_state_hash(s);
    if (dnd_load(s, data, size) != DND_OK) {
        if (dnd_state_hash(s) != before)
            fatal("a refused file changed the game");
    } else {
        if (world_fault(&s->base, s->db) != nullptr)
            fatal("an unsound world was accepted");
        ask_everything(s);
    }
    dnd_session_destroy(s);
}

static void prepare(bool with_srd)
{
    if (!with_srd || srd != nullptr)
        return;
    if (dnd_content_create(nullptr, &srd) != DND_OK || dnd_content_add_srd(srd) != DND_OK ||
        dnd_content_link(srd) != DND_OK)
        fatal("the SRD doesn't compile");
}

#ifdef FUZZ_WITH
static void run_target(const u8 *data, usize size) { FUZZ_WITH(data, size); }
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    prepare(true);
    run_target(data, size);
    return 0;
}
#else

// --- mutations -------------------------------------------------------------------------------------------------------
static u64 rng_state;
static u32 rnd(u32 n)
{
    rng_state = rng_state * 6'364'136'223'846'793'005u + 1'442'695'040'888'963'407u;
    return n == 0 ? 0 : (u32)((rng_state >> 33) % n);
}

static const char *const REQUESTS[] = {
    "{\"op\":\"attack\",\"actor\":1,\"target\":2,\"mode\":[\"thrown\",\"light\"]}",
    "{\"op\":\"cast\",\"actor\":1,\"spell\":\"fireball\",\"level\":3,\"at\":[9,5,0,1]}",
    "{\"op\":\"move\",\"actor\":3,\"path\":[[5,6],[6,6,0],[7,6,0,1]]}",
    "{\"op\":\"start_combat\",\"targets\":[1,2,3]}",
    "{\"op\":\"use\",\"actor\":2,\"action\":\"young_red_dragon.fire_breath\",\"direction\":[-1,0]}",
    "{\"op\":\"answer\",\"value\":[0,\"yes\",-1]}",
    "{\"op\":\"answer\",\"value\":\"#1\"}",
    "{\"op\":\"level_up\",\"actor\":4,\"force\":true,\"choices\":{\"wizard.skill\":[\"arcana\",\"history\"],\"x\":1}}",
    "{\"op\":\"damage\",\"target\":3,\"dice\":\"2d6+3\",\"type\":\"cold\"}",
    "{\"op\":\"zone\",\"zone\":\"hidden_pit\",\"at\":[4,6,0,1],\"level\":11}",
    "{\"op\":\"terrain\",\"terrain\":\"wall\",\"cells\":[[1,1,0,1],[2,1,0,1]],\"height\":2}",
    "{\"op\":\"map\",\"map\":2,\"width\":9,\"height\":7,\"grid\":\"hex_flat\"}",
    "{\"op\":\"teleport\",\"target\":3,\"to\":[4,4,0,2]}",
    "{\"op\":\"push\",\"target\":3,\"at\":[4,5,0,1],\"feet\":30}",
    "{\"op\":\"zone\",\"zone\":\"wall_of_ice.barrier\",\"at\":[8,0,0,1],\"direction\":[1,3],\"seconds\":60}",
    "{\"op\":\"damage\",\"at\":[8,0,0,1],\"dice\":\"99\",\"type\":\"force\"}",
    "{\"op\":\"set\",\"target\":1,\"property\":\"hp\",\"value\":0}",
    "{\"op\":\"give_item\",\"target\":1,\"item\":\"flame_tongue\",\"base\":\"longsword\",\"quantity\":2}",
    "{\"op\":\"apply\",\"target\":3,\"effect\":\"poisoned\",\"seconds\":60,\"dc\":12}",
    "{\"op\":\"expose\",\"target\":3,\"effect\":\"cackle_fever\",\"actor\":2}",
    "{\"op\":\"long_rest\",\"targets\":[1,3,4]}",
    "{\"op\":\"advance_time\",\"seconds\":100000}",
    "{\"op\":\"path\",\"actor\":1,\"to\":[14,10],\"within\":5,\"mode\":\"fly\"}",
    "{\"op\":\"definitions\",\"kind\":\"spell\",\"details\":true,\"from\":3,\"count\":2}",
    "{\"op\":\"end_turn\"}", "{\"op\":\"cancel\"}", "{\"op\":\"state\"}", "{\"op\":\"undo\"}",
};

static const char SAMPLE[] =
    "ability str \"Strength\"\nability con \"Constitution\"\ndamage_type fire \"Fire\"\nterrain floor \"Floor\"\n"
    "school evocation \"Evocation\"\ncreature_type beast \"Beast\"\nlanguage common \"Common\"\ntag hot \"Hot\"\n"
    "skill athletics \"Athletics\" { ability str }\n"
    "fn twice(a: int, b: ent) -> int = a * 2 + (b.hp > 3 ? 1 : 0)\n"
    "condition burning \"Burning\" (n) {\n  tags [hot]; vars m = n + 1\n  bonus attack 1d4 when with_weapon\n"
    "  on turn_start { damage(self, 1d4 fire); m += 1; if m > 3 { end } }\n  save_ends con dc 13\n}\n"
    "action torch \"Torch\" {\n  target creature other where it.hp > 0\n  range 30 60; uses 2 per short\n"
    "  use {\n    let k = roll(2d6 + 1)\n    each t in targets where !has(t, burning) {\n"
    "      if !save(t, con, 8 + pb) { damage(t, [k * 1d6 fire, 3 fire]); apply(t, burning, dur: 1 minute, var: k) }\n"
    "    }\n    while k > 0 { k -= 1; if k == 2 { break } }\n"
    "    choose \"what\" { \"a\" when k > 1 { heal(self, twice(k, self)) } \"b\" { } }\n  }\n}\n"
    "zone smoke \"Smoke\" { area sphere 20; obscured heavy; on enter|start_inside { damage(who, 1 fire) } }\n"
    "table loot \"Loot\" { dice 1d6; row 1..3 \"nothing\"; row 4..6 \"a coin\" { note(\"coin\", result) } }\n"
    "monster rat \"Rat\" {\n  size tiny; type beast; ac 10; hp 1 1d4 - 1; speed 20 climb 20\n"
    "  abilities 2 11 9 2 10 4; cr 1/8 xp 25 pb 2\n  attack bite \"Bite\" { melee +2 reach 5; hit 1 fire }\n}\n";

// Swaps, copies, drops and distorts pieces of a text.
static usize distort_text(u8 *text, usize n, usize cap)
{
    static const char *const words[] = {"{", "}", "[", "]", "(", ")", "\"", ":", ",", "-", "99999999999999999999",
                                        "0", "null",
                                        "true", "\\u0000", "\\ud800", "when", "end", "=", "..", "@", "1d0", "fn",
                                        "/*", "\n"};
    for (u32 k = 1 + rnd(6); k > 0 && n > 0; k--) {
        const usize at = rnd((u32)n), len = umin(1 + rnd(12), (u32)(n - at));
        switch (rnd(5)) {
        case 0: text[at] = (u8)rnd(256); break;
        case 1:
            memmove(text + at, text + at + len, n - at - len);
            n -= len;
            break;
        case 2: memmove(text + at, text + rnd((u32)(n - len + 1)), len); break;
        case 3: text[at] ^= (u8)(1u << rnd(8)); break;
        default: {
            const char *w = words[rnd(countof(words))];
            const usize m = strlen(w);
            if (n + m > cap)
                break;
            memmove(text + at + m, text + at, n - at);
            memcpy(text + at, w, m);
            n += m;
        }
        }
    }
    return n;
}

static void fuzz_requests(void)
{
    static u8 text[1 << 14];
    usize n = 0;
    for (u32 lines = 1 + rnd(12); lines > 0; lines--) {
        const char *q = REQUESTS[rnd(countof(REQUESTS))];
        const usize m = strlen(q);
        memcpy(text + n, q, m);
        n += rnd(3) == 0 ? distort_text(text + n, m, m + 200) : m;
        text[n++] = '\n';
    }
    requests(text, n);
}

static void fuzz_content(void)
{
    static u8 text[sizeof SAMPLE + 4096];
    memcpy(text, SAMPLE, sizeof SAMPLE - 1);
    content(text, distort_text(text, sizeof SAMPLE - 1, sizeof text));
}

static void fuzz_saves(void)
{
    static u8 *file;
    static usize size;
    static alignas(max_align_t) u8 copy[1 << 21];
    if (file == nullptr) {
        dnd_session *s = new_game(3, GRID_HEX);
        static const char *const play[] = {
            "{\"op\":\"apply\",\"target\":3,\"effect\":\"poisoned\",\"seconds\":600}", "{\"op\":\"start_combat\"}",
            "{\"op\":\"cast\",\"actor\":1,\"spell\":\"fly\",\"target\":1,\"force\":true}", "{\"op\":\"cancel\"}",
            "{\"op\":\"zone\",\"zone\":\"extreme_cold\",\"at\":[0,0,0,1]}",
            "{\"op\":\"zone\",\"zone\":\"wall_of_ice.shell\",\"at\":[8,5,0,1]}",
            "{\"op\":\"damage\",\"at\":[10,5,0,1],\"dice\":\"99\",\"type\":\"force\"}"};
        for (u32 i = 0; i < countof(play); i++)
            (void)dnd_call(s, play[i], strlen(play[i]));
        if (dnd_save(s, nullptr, 0, &size) != DND_OK || size > sizeof copy || (file = malloc(size)) == nullptr ||
            dnd_save(s, file, size, &size) != DND_OK)
            fatal("cannot save");
        dnd_session_destroy(s);
    }
    memcpy(copy, file, size);
    const usize body = 160; // most of the header stays: a wrong version is refused at once
    for (u32 k = 1 + rnd(4); k > 0; k--) {
        const usize at = body + rnd((u32)(size - body - 8));
        static const u32 odd[] = {0, 1, 2, 7, 0xFF, 0x7FFF'FFFF, 0x8000'0000, 0xFFFF'FFFF, 0x100001, 64, 1000};
        const u32 v = odd[rnd(countof(odd))];
        switch (rnd(4)) {
        case 0: copy[at] = (u8)v; break;
        case 1: copy[at] ^= (u8)(1u << rnd(8)); break;
        case 2: memcpy(copy + at / 4 * 4, &v, 4); break;
        default: memmove(copy + at, copy + body + rnd((u32)(size - body - 8)), 1 + rnd(8)); break;
        }
    }
    save_seal(copy, size);
    saves(copy, rnd(50) == 0 ? rnd((u32)size) : size);
}

int main(int argc, char **argv)
{
    u64 seed = 1;
    u32 runs = 1000;
    const char *mode = argc > 1 ? argv[1] : "";
    for (int i = 2; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--seed") == 0)
            seed = strtoull(argv[i + 1], nullptr, 10);
        else if (strcmp(argv[i], "--runs") == 0)
            runs = (u32)strtoul(argv[i + 1], nullptr, 10);
    }
    void (*one)(void) = strcmp(mode, "requests") == 0  ? fuzz_requests
                        : strcmp(mode, "content") == 0 ? fuzz_content
                        : strcmp(mode, "saves") == 0   ? fuzz_saves
                                                       : nullptr;
    if (one == nullptr) {
        fprintf(stderr, "usage: fuzz requests|content|saves [--seed N] [--runs N]\n");
        return 2;
    }
    prepare(one != fuzz_content);
    for (u32 i = 0; i < runs; i++) {
        rng_state = (seed + i) * 0x9E37'79B9'7F4A'7C15u;
        if (getenv("FUZZ_VERBOSE") != nullptr)
            fprintf(stderr, "run %llu\n", (unsigned long long)(seed + i));
        one();
    }
    printf("%s: %u runs\n", mode, runs);
    dnd_content_destroy(srd);
    return 0;
}
#endif
