// Tokenizer, diagnostics and the small parsing helpers shared by all definition schemas.
#include "lang/compile.h"

void cc_init(cc *c, dnd_content *db, u32 file, u32 pos, u32 line)
{
    *c = (cc){.db = db, .file = file, .pos = pos, .line = line, .line_start = pos};
    const source_file *f = &db->files.data[file];
    c->src = f->text;
    c->len = f->len;
    cc_next(c);
}

void cc_free(cc *c)
{
    vec_free(&c->db->alloc, &c->code);
    vec_free(&c->db->alloc, &c->lines);
    vec_free(&c->db->alloc, &c->applied);
    vec_free(&c->db->alloc, &c->saves);
}

str_id cc_intern(cc *c, sv s)
{
    str_id id;
    const status st = str_intern(&c->db->alloc, &c->db->strings, s, &id);
    if (st != DND_OK)
        c->err = st;
    return id;
}

// --- diagnostics -----------------------------------------------------------------------------------------------------
typedef struct msgbuf {
    char text[320];
    u32 n;
} msgbuf;

static void msg_put(msgbuf *m, const char *s, u32 n)
{
    for (u32 i = 0; i < n && m->n < sizeof m->text - 1; i++)
        m->text[m->n++] = s[i];
}

static void msg_int(msgbuf *m, i64 v)
{
    char digits[24];
    u32 n = 0;
    u64 u = v < 0 ? (u64)0 - (u64)v : (u64)v;
    do
        digits[n++] = (char)('0' + u % 10);
    while ((u /= 10) != 0);
    if (v < 0)
        digits[n++] = '-';
    while (n > 0)
        msg_put(m, &digits[--n], 1);
}

static void report(cc *c, bool warning, const char *fmt, va_list ap)
{
    msgbuf m = {};
    const token *where = &c->tok;
    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            msg_put(&m, p, 1);
            continue;
        }
        switch (*++p) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            msg_put(&m, s, cstr_len(s));
            break;
        }
        case 'd': msg_int(&m, va_arg(ap, i32)); break;
        case 'v': {
            const sv s = va_arg(ap, sv);
            msg_put(&m, s.p, s.n);
            if (s.p == c->prev.text.p && c->prev.line > 0)
                where = &c->prev; // the word complained about has been read already
            break;
        }
        default: msg_put(&m, p, 1); break;
        }
    }
    dnd_content *db = c->db;
    diagnostic d = {.file = db->files.data[c->file].name,
                    .line = where->line,
                    .col = where->col,
                    .warning = warning,
                    .message = cc_intern(c, (sv){m.text, m.n})};
    if (vec_push(&db->alloc, &db->diags, d) != DND_OK)
        c->err = DND_E_NOMEM;
}

void cc_error(cc *c, const char *fmt, ...)
{
    if (c->err != DND_OK) { // one message per definition; the rest of it is skipped
        c->tok.kind = TK_EOF;
        return;
    }
    va_list ap;
    va_start(ap);
    report(c, false, fmt, ap);
    va_end(ap);
    c->err = DND_E_PARSE;
    c->db->errors++;
    c->tok.kind = TK_EOF;
}

void cc_warn(cc *c, const char *fmt, ...)
{
    va_list ap;
    va_start(ap);
    report(c, true, fmt, ap);
    va_end(ap);
}

// --- character classes -----------------------------------------------------------------------------------------------
static bool is_digit(char ch) { return ch >= '0' && ch <= '9'; }
static bool is_ident0(char ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}
static bool is_ident(char ch) { return is_ident0(ch) || is_digit(ch); }

static char at(const cc *c, u32 pos) { return pos < c->len ? c->src[pos] : '\0'; }

static void skip_space(cc *c, bool *newline)
{
    for (;;) {
        const char ch = at(c, c->pos);
        if (ch == '\n') {
            *newline = true;
            c->pos++;
            c->line++;
            c->line_start = c->pos;
        } else if (ch == ' ' || ch == '\t' || ch == '\r') {
            c->pos++;
        } else if (ch == '/' && at(c, c->pos + 1) == '/') {
            while (c->pos < c->len && c->src[c->pos] != '\n')
                c->pos++;
        } else if (ch == '/' && at(c, c->pos + 1) == '*') {
            c->pos += 2;
            while (c->pos < c->len && !(c->src[c->pos] == '*' && at(c, c->pos + 1) == '/')) {
                if (c->src[c->pos] == '\n') {
                    c->line++;
                    c->line_start = c->pos + 1;
                }
                c->pos++;
            }
            c->pos = umin(c->pos + 2, c->len);
        } else {
            return;
        }
    }
}

static i64 lex_number(cc *c)
{
    i64 v = 0;
    while (is_digit(at(c, c->pos)) || (at(c, c->pos) == '_' && is_digit(at(c, c->pos + 1)))) {
        if (c->src[c->pos] != '_')
            v = i64_min(v * 10 + (c->src[c->pos] - '0'), INT32_MAX);
        c->pos++;
    }
    return v;
}

static void lex_string(cc *c, token *t)
{
    // The token text is the raw slice; cc_string() resolves escapes and joins adjacent literals.
    const u32 start = ++c->pos;
    while (c->pos < c->len && c->src[c->pos] != '"') {
        if (c->src[c->pos] == '\\')
            c->pos++;
        else if (c->src[c->pos] == '\n') {
            c->line++;
            c->line_start = c->pos + 1;
        }
        c->pos++;
    }
    t->kind = TK_STR;
    t->text = (sv){c->src + start, umin(c->pos, c->len) - start};
    if (c->pos >= c->len)
        cc_error(c, "unterminated string");
    c->pos++;
}

static bool word_at(const cc *c, u32 pos, const char *word)
{
    u32 n = 0;
    for (; word[n] != '\0'; n++)
        if (at(c, pos + n) != word[n])
            return false;
    return !is_ident(at(c, pos + n));
}

// A property ends with its line, unless the line obviously isn't finished: it ends with an operator,
// or the next one starts with an operator, a string or a condition.
static bool line_continues(const cc *c)
{
    static const char next[] = "&|?:+-*/=<>.,\"";
    for (u32 i = 0; i + 1 < sizeof next; i++)
        if (at(c, c->pos) == next[i])
            return true;
    if (word_at(c, c->pos, "when") || word_at(c, c->pos, "where"))
        return true;
    if (c->prev.kind != TK_OP)
        return false;
    switch (c->prev.op) {
    case ')':
    case ']':
    case '{':
    case '}':
    case ';': return false;
    default: return true;
    }
}

void cc_next(cc *c)
{
    if (c->err != DND_OK) {
        c->tok.kind = TK_EOF;
        return;
    }
    if (c->tok.kind == TK_OP) {
        if (c->tok.op == '(' || c->tok.op == '[')
            c->nest++;
        else if (c->tok.op == ')' || c->tok.op == ']')
            c->nest--;
    }
    c->prev = c->tok;
    const u32 before = c->pos;
    bool newline = false;
    skip_space(c, &newline);
    token t = {.nl_before = newline, .glued = c->pos == before, .pos = c->pos, .line = c->line,
               .col = c->pos - c->line_start + 1};
    if (newline && !c->in_code && c->nest == 0 && c->prev.kind != TK_NL && !line_continues(c)) {
        t.kind = TK_NL;
        c->tok = t;
        return;
    }
    if (c->pos >= c->len) {
        t.kind = TK_EOF;
        c->tok = t;
        return;
    }
    const char ch = c->src[c->pos];
    if (is_digit(ch)) {
        t.kind = TK_INT;
        t.value = lex_number(c);
        if (at(c, c->pos) == 'd' && is_digit(at(c, c->pos + 1))) {
            c->pos++;
            const i64 sides = lex_number(c);
            t.kind = TK_DICE;
            t.value = dice_make((i32)t.value, (i32)sides, 0);
        }
        t.text = (sv){c->src + t.pos, c->pos - t.pos};
    } else if (is_ident0(ch)) {
        while (is_ident(at(c, c->pos)))
            c->pos++;
        t.kind = TK_ID;
        t.text = (sv){c->src + t.pos, c->pos - t.pos};
    } else if (ch == '"') {
        c->tok = t;
        lex_string(c, &t);
        if (c->err != DND_OK)
            return;
    } else {
        static const char pairs[][3] = {"==", "!=", "<=", ">=", "&&", "||", "+=",
                                        "-=", "*=", "..", "->", "=>"};
        t.kind = TK_OP;
        t.op = (u8)ch;
        for (u32 i = 0; i < countof(pairs); i++)
            if (pairs[i][0] == ch && pairs[i][1] == at(c, c->pos + 1))
                t.op = OP2(ch, pairs[i][1]);
        c->pos += t.op > 0xFF ? 2 : 1;
        t.text = (sv){c->src + t.pos, c->pos - t.pos};
    }
    c->tok = t;
}

// --- parsing helpers -------------------------------------------------------------------------------------------------
bool cc_is(const cc *c, u16 op) { return c->tok.kind == TK_OP && c->tok.op == op; }
bool cc_is_id(const cc *c, const char *word)
{
    return c->tok.kind == TK_ID && sv_is(c->tok.text, word);
}
bool cc_accept(cc *c, u16 op)
{
    if (!cc_is(c, op))
        return false;
    cc_next(c);
    return true;
}
bool cc_accept_id(cc *c, const char *word)
{
    if (!cc_is_id(c, word))
        return false;
    cc_next(c);
    return true;
}
void cc_expect(cc *c, u16 op)
{
    if (cc_accept(c, op))
        return;
    const char want[3] = {op > 0xFF ? (char)(op >> 8) : (char)op, op > 0xFF ? (char)op : '\0', '\0'};
    cc_error(c, "expected '%s' but found '%v'", want, c->tok.text);
}

sv cc_ident(cc *c)
{
    if (c->tok.kind != TK_ID) {
        cc_error(c, "expected a name but found '%v'", c->tok.text);
        return SV("");
    }
    const sv s = c->tok.text;
    cc_next(c);
    return s;
}
str_id cc_ident_id(cc *c) { return cc_intern(c, cc_ident(c)); }

static i32 unit_scale(sv s)
{
    static const struct {
        const char *name;
        i32 scale;
    } units[] = {
        {"ft", 1}, {"feet", 1}, {"mile", 5'280}, {"miles", 5'280},
        {"round", 6}, {"rounds", 6}, {"second", 1}, {"seconds", 1}, {"minute", 60},
        {"minutes", 60}, {"hour", 3'600}, {"hours", 3'600}, {"day", 86'400}, {"days", 86'400},
        {"cp", 1}, {"sp", 10}, {"ep", 50}, {"gp", 100}, {"pp", 1'000},
    };
    for (u32 i = 0; i < countof(units); i++)
        if (sv_is(s, units[i].name))
            return units[i].scale;
    return 0;
}

i32 cc_unit(cc *c)
{
    if (c->tok.kind != TK_ID || c->tok.nl_before)
        return 1;
    const i32 scale = unit_scale(c->tok.text);
    if (scale == 0)
        return 1;
    cc_next(c);
    return scale;
}

i32 cc_int(cc *c)
{
    const bool neg = cc_accept(c, '-');
    if (!neg)
        (void)cc_accept(c, '+');
    if (c->tok.kind != TK_INT) {
        cc_error(c, "expected a number but found '%v'", c->tok.text);
        return 0;
    }
    i64 v = c->tok.value;
    cc_next(c);
    v *= cc_unit(c);
    return sat_i32(neg ? -v : v);
}

i32 cc_range(cc *c, i32 lo, i32 hi)
{
    const token start = c->tok;
    const i32 v = cc_int(c);
    if (v >= lo && v <= hi)
        return v;
    if (c->err == DND_OK) {
        c->tok = start;
        cc_error(c, "%d is out of range: %d to %d", v, lo, hi);
    }
    return lo;
}

str_id cc_string(cc *c)
{
    if (c->tok.kind != TK_STR) {
        cc_error(c, "expected a string but found '%v'", c->tok.text);
        return 0;
    }
    vec(char) out = {};
    const dnd_allocator *a = &c->db->alloc;
    while (c->tok.kind == TK_STR) {
        const sv s = c->tok.text;
        for (u32 i = 0; i < s.n; i++) {
            char ch = s.p[i];
            if (ch == '\\' && i + 1 < s.n) {
                ch = s.p[++i];
                ch = ch == 'n' ? '\n' : ch == 't' ? '\t' : ch;
            }
            if (vec_push(a, &out, ch) != DND_OK)
                c->err = DND_E_NOMEM;
        }
        cc_next(c);
        // Adjacent string literals concatenate, also across lines.
        if (c->tok.kind == TK_NL && at(c, c->pos) == '"')
            cc_next(c);
    }
    const str_id id = cc_intern(c, (sv){out.data, out.len});
    vec_free(a, &out);
    return id;
}

bool cc_at_end(const cc *c)
{
    return c->tok.kind == TK_EOF || c->tok.kind == TK_NL || cc_is(c, ';') || cc_is(c, '}');
}

void cc_end_prop(cc *c)
{
    if (!cc_at_end(c)) {
        cc_error(c, "unexpected '%v'", c->tok.text);
        return;
    }
    while (c->tok.kind == TK_NL || cc_is(c, ';'))
        cc_next(c);
}

void cc_skip_block(cc *c)
{
    const bool was_code = c->in_code;
    c->in_code = true;
    i32 depth = 0;
    while (c->tok.kind != TK_EOF) {
        if (cc_is(c, '{'))
            depth++;
        else if (cc_is(c, '}') && --depth == 0)
            break;
        cc_next(c);
    }
    c->in_code = was_code;
    if (c->tok.kind == TK_EOF)
        cc_error(c, "missing '}'");
    cc_next(c);
}

// --- names -----------------------------------------------------------------------------------------------------------
// Looks `name` up in the scope chain: within "a.b" the name "x" means a.b.x, then a.x, then x.
def_id cc_resolve(cc *c, def_kind kind, sv name)
{
    dnd_content *db = c->db;
    const def_id direct = db_lookup(db, kind, str_find(&db->strings, name));
    for (def_id scope = c->scope; scope != 0; scope = db_def(db, scope)->parent) {
        const sv prefix = sv_from(db_id(db, scope));
        char buf[160];
        if (prefix.n + 1 + name.n >= sizeof buf)
            continue;
        memcpy(buf, prefix.p, prefix.n);
        buf[prefix.n] = '.';
        memcpy(buf + prefix.n + 1, name.p, name.n);
        const str_id id = str_find(&db->strings, (sv){buf, prefix.n + 1 + name.n});
        const def_id found = id == 0 ? 0 : db_lookup(db, kind, id);
        if (found != 0)
            return found;
    }
    return direct;
}

// Consumes `a.b.c` as one name; returns a view into the source text.
sv cc_dotted(cc *c)
{
    const char *start = c->tok.text.p;
    sv s = cc_ident(c);
    while (cc_is(c, '.') && c->tok.glued) {
        cc_next(c);
        const sv part = cc_ident(c);
        if (c->err != DND_OK)
            break;
        s = (sv){start, (u32)(part.p + part.n - start)};
    }
    return s;
}

def_id cc_ref(cc *c, def_kind kind)
{
    if (c->err != DND_OK)
        return 0;
    const token at_tok = c->tok;
    const sv name = cc_dotted(c);
    const def_id id = cc_resolve(c, kind, name);
    if (id == 0 && c->err == DND_OK) {
        c->tok = at_tok;
        cc_error(c, "unknown %s '%v'", kind_keyword(kind), name);
    }
    return id;
}

u32 cc_enum(cc *c, def_kind kind) { return db_index(c->db, cc_ref(c, kind)); }

u64 cc_enum_mask(cc *c, def_kind kind)
{
    if (cc_accept_id(c, "all"))
        return UINT64_MAX;
    if (!cc_accept(c, '['))
        return bit64(cc_enum(c, kind));
    u64 mask = 0;
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        mask |= bit64(cc_enum(c, kind));
        (void)cc_accept(c, ',');
    }
    cc_expect(c, ']');
    return mask;
}
