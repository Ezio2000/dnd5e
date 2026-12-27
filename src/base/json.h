// Minimal JSON: a parser into an arena tree and an append-only writer.
#pragma once

#include "base/mem.h"

enum json_type : u8 { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

typedef struct json {
    enum json_type type;
    i64 num;           // J_NUM (fractions are cut off), J_BOOL
    sv str;            // J_STR, unescaped
    sv key;            // when member of an object
    struct json *child, *next;
    u32 count;
} json;

[[nodiscard]] const json *json_parse(arena *a, const char *text, usize len); // nullptr: malformed
[[nodiscard]] const json *json_get(const json *obj, const char *key);        // nullptr: absent
[[nodiscard]] i64 json_int(const json *obj, const char *key, i64 fallback);
[[nodiscard]] sv json_str(const json *obj, const char *key); // empty when absent

typedef struct jw { // writer
    const dnd_allocator *alloc;
    char *out;
    u32 len, cap;
    bool comma;
    bool oom;
} jw;

void jw_open(jw *w, char bracket);  // '{' or '['
void jw_close(jw *w, char bracket);
void jw_key(jw *w, const char *key);
void jw_int(jw *w, i64 v);
void jw_bool(jw *w, bool v);
void jw_str(jw *w, sv s);
void jw_null(jw *w);
void jw_raw(jw *w, const char *text, u32 n); // no separators, no escaping
static inline void jw_cstr(jw *w, const char *s) { jw_str(w, sv_from(s)); }
#define JW_INT(w, key, v) (jw_key((w), (key)), jw_int((w), (v)))
#define JW_BOOL(w, key, v) (jw_key((w), (key)), jw_bool((w), (v)))
#define JW_STR(w, key, v) (jw_key((w), (key)), jw_cstr((w), (v)))
