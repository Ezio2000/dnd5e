#include "base/json.h"

// --- parser ----------------------------------------------------------------------------------------------------------
typedef struct parser {
    arena *a;
    const char *p, *end;
    u32 depth;
} parser;

static void skip(parser *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\n' || *j->p == '\t' || *j->p == '\r'))
        j->p++;
}

static bool eat(parser *j, char c)
{
    skip(j);
    if (j->p < j->end && *j->p == c) {
        j->p++;
        return true;
    }
    return false;
}

static bool hex4(parser *j, u32 *out)
{
    u32 v = 0;
    if (j->end - j->p < 4)
        return false;
    for (u32 i = 0; i < 4; i++) {
        const char c = *j->p++;
        const u32 d = c >= '0' && c <= '9'   ? (u32)(c - '0')
                      : c >= 'a' && c <= 'f' ? (u32)(c - 'a' + 10)
                      : c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10)
                                             : 16;
        if (d == 16)
            return false;
        v = v * 16 + d;
    }
    *out = v;
    return true;
}

static u32 put_utf8(char *o, u32 c)
{
    if (c < 0x80) {
        o[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        o[0] = (char)(0xC0 | c >> 6);
        o[1] = (char)(0x80 | (c & 63));
        return 2;
    }
    if (c < 0x1'0000) {
        o[0] = (char)(0xE0 | c >> 12);
        o[1] = (char)(0x80 | (c >> 6 & 63));
        o[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    o[0] = (char)(0xF0 | c >> 18);
    o[1] = (char)(0x80 | (c >> 12 & 63));
    o[2] = (char)(0x80 | (c >> 6 & 63));
    o[3] = (char)(0x80 | (c & 63));
    return 4;
}

static bool parse_string(parser *j, sv *out)
{
    // The opening quote is consumed. Unescaping never makes a string longer.
    const char *start = j->p;
    while (j->p < j->end && *j->p != '"') {
        if ((u8)*j->p < 0x20)
            return false; // control characters have to be escaped
        if (*j->p == '\\')
            j->p++;
        j->p++;
    }
    if (j->p >= j->end)
        return false;
    const u32 raw = (u32)(j->p - start);
    char *buf = arena_alloc(j->a, raw + 1, 1);
    if (buf == nullptr)
        return false;
    const char *stop = j->p;
    u32 n = 0;
    for (j->p = start; j->p < stop;) {
        const char c = *j->p++;
        if (c != '\\') {
            buf[n++] = c;
            continue;
        }
        const char e = *j->p++;
        switch (e) {
        case 'n': buf[n++] = '\n'; break;
        case 't': buf[n++] = '\t'; break;
        case 'r': buf[n++] = '\r'; break;
        case 'b': buf[n++] = '\b'; break;
        case 'f': buf[n++] = '\f'; break;
        case 'u': {
            u32 u = 0, lo = 0;
            if (!hex4(j, &u))
                return false;
            if (u >= 0xD800 && u < 0xDC00 && stop - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
                j->p += 2;
                if (!hex4(j, &lo) || lo < 0xDC00 || lo > 0xDFFF)
                    return false;
                u = 0x1'0000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            }
            // Half a pair means nothing, and NUL would end the text for C.
            n += put_utf8(buf + n, u == 0 || (u >= 0xD800 && u < 0xE000) ? 0xFFFD : u);
            break;
        }
        case '"':
        case '\\':
        case '/': buf[n++] = e; break;
        default: return false;
        }
    }
    j->p = stop + 1;
    *out = (sv){buf, n};
    return true;
}

static bool digit(const parser *j) { return j->p < j->end && *j->p >= '0' && *j->p <= '9'; }

// v * 10 + d, false if that is too much for 64 bits. (ckd_mul() would drag 128-bit helpers into wasm.)
static bool append_digit(u64 *v, u32 d)
{
    if (*v > (UINT64_MAX - d) / 10)
        return false;
    *v = *v * 10 + d;
    return true;
}

// Whole numbers; fractions are cut off, and what doesn't fit into 64 bits becomes the nearest value that does.
static bool parse_number(parser *j, i64 *out)
{
    const bool neg = *j->p == '-';
    j->p += neg;
    if (!digit(j))
        return false;
    u64 v = 0; // the digits, without the point
    i32 scale = 0;
    bool huge = false;
    for (bool fraction = false;;) {
        if (digit(j)) {
            if (append_digit(&v, (u32)(*j->p++ - '0')))
                scale -= fraction;
            else if (!fraction)
                huge = true;
        } else if (!fraction && j->p < j->end && *j->p == '.') {
            fraction = true;
            j->p++;
            if (!digit(j))
                return false;
        } else {
            break;
        }
    }
    if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
        j->p++;
        const bool down = j->p < j->end && *j->p == '-';
        j->p += down || (j->p < j->end && *j->p == '+');
        if (!digit(j))
            return false;
        i32 e = 0;
        while (digit(j))
            e = imin(e * 10 + (*j->p++ - '0'), 10'000);
        scale += down ? -e : e;
    }
    for (; scale < 0 && v != 0; scale++)
        v /= 10;
    for (; scale > 0 && v != 0 && !huge; scale--)
        huge = !append_digit(&v, 0);
    if (huge || v > (u64)INT64_MAX + neg)
        v = (u64)INT64_MAX + neg;
    *out = neg ? (i64)(0 - v) : (i64)v;
    return true;
}

static json *parse_value(parser *j)
{
    if (++j->depth > 64)
        return nullptr;
    skip(j);
    json *v = arena_new(j->a, json);
    if (v == nullptr || j->p >= j->end)
        return nullptr;
    const char c = *j->p;
    if (c == '{' || c == '[') {
        const char close = c == '{' ? '}' : ']';
        v->type = c == '{' ? J_OBJ : J_ARR;
        j->p++;
        json **tail = &v->child;
        if (!eat(j, close)) {
            do {
                sv key = {};
                if (c == '{' && (!eat(j, '"') || !parse_string(j, &key) || !eat(j, ':')))
                    return nullptr;
                json *item = parse_value(j);
                if (item == nullptr)
                    return nullptr;
                item->key = key;
                *tail = item;
                tail = &item->next;
                v->count++;
            } while (eat(j, ','));
            if (!eat(j, close))
                return nullptr;
        }
    } else if (c == '"') {
        j->p++;
        v->type = J_STR;
        if (!parse_string(j, &v->str))
            return nullptr;
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        v->type = J_NUM;
        if (!parse_number(j, &v->num))
            return nullptr;
    } else {
        static const struct {
            const char *word;
            enum json_type type;
            i64 num;
        } words[] = {{"true", J_BOOL, 1}, {"false", J_BOOL, 0}, {"null", J_NULL, 0}};
        for (u32 i = 0; i < countof(words); i++) {
            const u32 n = cstr_len(words[i].word);
            if ((usize)(j->end - j->p) >= n && memcmp(j->p, words[i].word, n) == 0) {
                j->p += n;
                v->type = words[i].type;
                v->num = words[i].num;
                j->depth--;
                return v;
            }
        }
        return nullptr;
    }
    j->depth--;
    return v;
}

const json *json_parse(arena *a, const char *text, usize len)
{
    parser j = {.a = a, .p = text, .end = text + len};
    const json *v = parse_value(&j);
    skip(&j);
    return v != nullptr && j.p == j.end ? v : nullptr;
}

const json *json_get(const json *obj, const char *key)
{
    if (obj != nullptr && obj->type == J_OBJ)
        for (const json *c = obj->child; c != nullptr; c = c->next)
            if (sv_is(c->key, key))
                return c;
    return nullptr;
}

i64 json_int(const json *obj, const char *key, i64 fallback)
{
    const json *v = json_get(obj, key);
    return v != nullptr && (v->type == J_NUM || v->type == J_BOOL) ? v->num : fallback;
}

sv json_str(const json *obj, const char *key)
{
    const json *v = json_get(obj, key);
    return v != nullptr && v->type == J_STR ? v->str : (sv){"", 0};
}

// --- writer ----------------------------------------------------------------------------------------------------------
void jw_raw(jw *w, const char *text, u32 n)
{
    if (w->oom)
        return;
    if (w->len + n + 1 > w->cap) {
        const u32 cap = umax(pow2_ceil(w->len + n + 1), 1'024);
        char *p = mem_realloc(w->alloc, w->out, w->cap, cap);
        if (p == nullptr) {
            w->oom = true;
            return;
        }
        w->out = p;
        w->cap = cap;
    }
    copy_bytes(w->out + w->len, text, n);
    w->len += n;
    w->out[w->len] = '\0';
}

static void separate(jw *w)
{
    if (w->comma)
        jw_raw(w, ",", 1);
    w->comma = true;
}

void jw_open(jw *w, char bracket)
{
    separate(w);
    jw_raw(w, &bracket, 1);
    w->comma = false;
}

void jw_close(jw *w, char bracket)
{
    jw_raw(w, &bracket, 1);
    w->comma = true;
}

static void quoted(jw *w, sv s)
{
    static const char hex[] = "0123456789abcdef";
    jw_raw(w, "\"", 1);
    u32 from = 0;
    for (u32 i = 0; i < s.n; i++) {
        const u8 c = (u8)s.p[i];
        if (c >= 0x20 && c != '"' && c != '\\')
            continue;
        jw_raw(w, s.p + from, i - from);
        from = i + 1;
        const char *esc = c == '"' ? "\\\"" : c == '\\' ? "\\\\" : c == '\n' ? "\\n" : c == '\t' ? "\\t" : nullptr;
        if (esc != nullptr) {
            jw_raw(w, esc, 2);
        } else {
            const char u[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
            jw_raw(w, u, 6);
        }
    }
    jw_raw(w, s.p + from, s.n - from);
    jw_raw(w, "\"", 1);
}

void jw_key(jw *w, const char *key)
{
    separate(w);
    quoted(w, sv_from(key));
    jw_raw(w, ":", 1);
    w->comma = false;
}

void jw_str(jw *w, sv s)
{
    separate(w);
    quoted(w, s);
}

void jw_int(jw *w, i64 v)
{
    char buf[24];
    u32 n = sizeof buf;
    u64 u = v < 0 ? (u64)0 - (u64)v : (u64)v;
    do
        buf[--n] = (char)('0' + u % 10);
    while ((u /= 10) != 0);
    if (v < 0)
        buf[--n] = '-';
    separate(w);
    jw_raw(w, buf + n, (u32)sizeof buf - n);
}

void jw_bool(jw *w, bool v)
{
    separate(w);
    jw_raw(w, v ? "true" : "false", v ? 4 : 5);
}

void jw_null(jw *w)
{
    separate(w);
    jw_raw(w, "null", 4);
}
