// Script compiler: recursive descent, statically typed, straight to stack bytecode.
#include "lang/compile.h"

#include "lang/arith.h"

// --- type names ------------------------------------------------------------------------------------------------------
static const struct {
    const char *name;
    vtype type;
} TYPE_NAMES[] = {
    {"void", VT_VOID}, {"int", VT_INT}, {"bool", VT_BOOL}, {"dice", VT_DICE}, {"dmg", VT_DMG},
    {"ent", VT_ENT}, {"item", VT_ITEM}, {"eff", VT_EFF}, {"zone", VT_ZONEI}, {"point", VT_POINT},
    {"str", VT_STR}, {"ents", VT_LIST}, {"dmgs", VT_DMGS}, {"ints", VT_INTS}, {"until", VT_UNTIL},
    {"size", VT_SIZE}, {"mode", VT_MODE}, {"def", VT_ANYDEF}, {"var", VT_VAR},
    {"ability", VT_DEF + K_ABILITY}, {"skill", VT_DEF + K_SKILL}, {"damage", VT_DEF + K_DAMAGE},
    {"school", VT_DEF + K_SCHOOL}, {"ctype", VT_DEF + K_CTYPE}, {"language", VT_DEF + K_LANGUAGE},
    {"terrain", VT_DEF + K_TERRAIN}, {"mastery", VT_DEF + K_MASTERY}, {"tag", VT_DEF + K_TAG}, {"resource",
     VT_DEF + K_RESOURCE},
    {"effect", VT_DEF + K_EFFECT}, {"action", VT_DEF + K_ACTION}, {"zonedef", VT_DEF + K_ZONE},
    {"spell", VT_DEF + K_SPELL}, {"itemdef", VT_DEF + K_ITEM}, {"monster", VT_DEF + K_MONSTER},
    {"class", VT_DEF + K_CLASS}, {"species", VT_DEF + K_SPECIES}, {"table", VT_DEF + K_TABLE},
    {"option", VT_DEF + K_OPTION},
};

vtype vt_parse(sv name)
{
    for (u32 i = 0; i < countof(TYPE_NAMES); i++)
        if (sv_is(name, TYPE_NAMES[i].name))
            return TYPE_NAMES[i].type;
    return VT_VOID;
}

const char *vt_name(vtype t)
{
    for (u32 i = 0; i < countof(TYPE_NAMES); i++)
        if (TYPE_NAMES[i].type == t)
            return TYPE_NAMES[i].name;
    return "?";
}

// --- signatures ------------------------------------------------------------------------------------------------------
static sv sig_word(const char **p)
{
    while (**p == ' ' || **p == ',')
        (*p)++;
    const char *s = *p;
    while ((**p >= 'a' && **p <= 'z') || (**p >= '0' && **p <= '9') || **p == '_')
        (*p)++;
    return (sv){s, (u32)(*p - s)};
}

bool sig_parse(const char *text, signature *out)
{
    *out = (signature){};
    const char *p = text;
    for (;;) {
        while (*p == ' ' || *p == ',')
            p++;
        if (*p == '\0')
            return true;
        if (*p == '-' && p[1] == '>') {
            p += 2;
            const sv r = sig_word(&p);
            out->ret = vt_parse(r);
            return r.n > 0;
        }
        if (out->n == SIG_MAX)
            return false;
        sig_param *q = &out->params[out->n++];
        q->name = sig_word(&p);
        if (*p++ != ':')
            return false;
        q->type = vt_parse(sig_word(&p));
        if (q->type == VT_VOID)
            return false;
        if (*p == '=') {
            p++;
            q->optional = true;
            const bool neg = *p == '-';
            p += neg;
            while (*p >= '0' && *p <= '9')
                q->def = q->def * 10 + (*p++ - '0');
            if (neg)
                q->def = -q->def;
        }
    }
}

// --- emission --------------------------------------------------------------------------------------------------------
static u32 emit_word(cc *c, u32 word)
{
    const dnd_allocator *a = &c->db->alloc;
    if (vec_push(a, &c->code, word) != DND_OK ||
        vec_push(a, &c->lines, c->file << 20 | (c->prev.line & 0xF'FFFF)) != DND_OK)
        c->err = DND_E_NOMEM;
    return c->code.len - 1;
}

static u32 emit(cc *c, enum opcode op, i32 operand, i32 stack_delta)
{
    c->depth += stack_delta;
    if (c->depth > (i32)VM_STACK - 2)
        cc_error(c, "expression is too deeply nested");
    if (operand > 0x7F'FFFF || operand < -0x80'0000)
        cc_error(c, "script is too large");
    return emit_word(c, ins_make(op, operand));
}

static void emit_push(cc *c, i64 v)
{
    if (v >= -0x80'0000 && v <= 0x7F'FFFF) {
        emit(c, OP_PUSH, (i32)v, 1);
    } else if (v >= INT32_MIN && v <= INT32_MAX) {
        emit(c, OP_PUSH32, 0, 1);
        emit_word(c, (u32)(i32)v);
    } else {
        emit(c, OP_PUSH64, 0, 1);
        emit_word(c, (u32)(u64)v);
        emit_word(c, (u32)((u64)v >> 32));
    }
}

static void patch_here(cc *c, u32 jump)
{
    if (c->err == DND_OK)
        c->code.data[jump] =
            ins_make(ins_op(c->code.data[jump]), (i32)(c->code.len - jump - 1));
}

static void emit_jump_to(cc *c, enum opcode op, u32 target, i32 delta)
{
    emit(c, op, (i32)target - (i32)c->code.len - 1, delta);
}

static void truncate_code(cc *c, u32 len)
{
    c->code.len = umin(c->code.len, len);
    c->lines.len = c->code.len;
}

// Evaluates code[from..] if it is a pure constant expression.
static bool const_eval(const cc *c, u32 from, i64 *out)
{
    i64 st[VM_STACK];
    u32 sp = 0;
    for (u32 i = from; i < c->code.len; i++) {
        const u32 ins = c->code.data[i];
        const enum opcode op = ins_op(ins);
        const i32 arg = ins_arg(ins);
        if (sp >= VM_STACK - 1)
            return false;
        switch (op) {
        case OP_PUSH: st[sp++] = arg; break;
        case OP_PUSH32: st[sp++] = (i32)c->code.data[++i]; break;
        case OP_PUSH64:
            st[sp++] = (i64)((u64)c->code.data[i + 1] | (u64)c->code.data[i + 2] << 32);
            i += 2;
            break;
        case OP_NEG:
        case OP_NOT:
        case OP_BOOL:
        case OP_DICE:
        case OP_DNEG:
            if (sp < 1)
                return false;
            st[sp - 1] = arith_unary(op, st[sp - 1], arg);
            break;
        case OP_ADD:
        case OP_SUB:
        case OP_MUL:
        case OP_DIV:
        case OP_MOD:
        case OP_EQ:
        case OP_NE:
        case OP_LT:
        case OP_LE:
        case OP_GT:
        case OP_GE:
        case OP_TYPE:
            if (sp < 2)
                return false;
            sp--;
            st[sp - 1] = arith_binary(op, st[sp - 1], st[sp]);
            break;
        case OP_DADD: {
            if (sp < 2)
                return false;
            sp--;
            if (!arith_dice_add(st[sp - 1], st[sp], arg, &st[sp - 1]))
                return false;
            break;
        }
        default: return false;
        }
    }
    if (sp != 1)
        return false;
    *out = st[0];
    return true;
}

// --- conversions -----------------------------------------------------------------------------------------------------
static bool is_ref(vtype t)
{
    return t == VT_ENT || t == VT_ITEM || t == VT_EFF || t == VT_ZONEI || vt_is_def(t);
}

static void coerce(cc *c, vtype from, vtype want)
{
    if (c->err != DND_OK || want == VT_VOID || from == want)
        return;
    if (from == VT_VAR)
        from = want == VT_LIST ? VT_ENT
               : want == VT_BOOL || want == VT_DICE || want == VT_DMG || want == VT_DMGS || want == VT_POINT
                   ? VT_INT
                   : want;
    if (from == want || (from == VT_INT && want == VT_POINT))
        return;
    switch (want) {
    case VT_VAR:
        if (from != VT_LIST && from != VT_DMGS && from != VT_INTS && from != VT_VOID)
            return;
        break;
    case VT_INT:
        if (from == VT_BOOL || from == VT_SIZE)
            return;
        break;
    case VT_BOOL:
        if (from == VT_INT || is_ref(from)) {
            emit(c, OP_BOOL, 0, 0);
            return;
        }
        if (from == VT_LIST) {
            emit(c, OP_LEN, 0, 0);
            emit(c, OP_BOOL, 0, 0);
            return;
        }
        break;
    case VT_SIZE:
        if (from == VT_INT)
            return;
        break;
    case VT_DICE:
        if (from == VT_INT || from == VT_BOOL) {
            emit(c, OP_DICE, -1, 0);
            return;
        }
        break;
    case VT_DMG:
        if (from == VT_DICE)
            return;
        if (from == VT_INT) {
            emit(c, OP_DICE, -1, 0);
            return;
        }
        break;
    case VT_DMGS:
        if (from == VT_INT)
            emit(c, OP_DICE, -1, 0);
        if (from == VT_INT || from == VT_DICE || from == VT_DMG) {
            emit(c, OP_LIST, 1, 0);
            return;
        }
        break;
    case VT_LIST:
        if (from == VT_ENT) {
            emit(c, OP_LIST, 1, 0);
            return;
        }
        break;
    case VT_POINT:
        if (from == VT_ENT) {
            emit(c, OP_PROP, P_E_POINT, 0);
            return;
        }
        break;
    case VT_ANYDEF:
        if (vt_is_def(from) && !kind_is_enum(vt_kind(from)))
            return;
        break;
    default: break;
    }
    if (from == VT_INT && is_ref(want) && c->code.len > 0 &&
        c->code.data[c->code.len - 1] == ins_make(OP_PUSH, 0))
        return; // the literal `none`
    cc_error(c, "expected %s but this is %s", vt_name(want), vt_name(from));
}

// --- expressions -----------------------------------------------------------------------------------------------------
static vtype parse_expr(cc *c, vtype want);

static void note_applied(cc *c, def_id effect)
{
    if (c->applied.len > 0 && c->applied.data[c->applied.len - 1] == effect)
        return;
    if (c->applied.len < 0x7FF && vec_push(&c->db->alloc, &c->applied, effect) != DND_OK)
        c->err = DND_E_NOMEM;
}

static i32 find_builtin(const cc *c, sv name)
{
    const str_id id = str_find(&c->db->strings, name);
    u32 index;
    return id != 0 && map64_get(&c->db->symbols, (u64)0xFF << 32 | id, &index) ? (i32)index : -1;
}

static bool peek_is(const cc *c, char ch)
{
    u32 p = c->pos;
    while (p < c->len && (c->src[p] == ' ' || c->src[p] == '\t'))
        p++;
    return p < c->len && c->src[p] == ch;
}

// Parses `(args)` against `sig`. `given` arguments are already on the stack (method receiver).
static void parse_args(cc *c, const signature *sig, u32 given)
{
    struct {
        u32 from, len;
        bool set;
    } seg[SIG_MAX] = {};
    const u32 base = c->code.len;
    cc_expect(c, '(');
    u32 next = given;
    while (!cc_is(c, ')') && c->tok.kind != TK_EOF) {
        u32 slot = next;
        if (c->tok.kind == TK_ID && peek_is(c, ':')) {
            for (slot = 0; slot < sig->n && !sv_eq(sig->params[slot].name, c->tok.text); slot++)
                ;
            if (slot == sig->n)
                cc_error(c, "no parameter named '%v'", c->tok.text);
            cc_next(c);
            cc_next(c);
        } else {
            next++;
        }
        if (slot >= sig->n) {
            cc_error(c, "too many arguments (at most %d)", (i32)sig->n);
            return;
        }
        if (seg[slot].set)
            cc_error(c, "argument '%v' given twice", sig->params[slot].name);
        const u32 from = c->code.len;
        const vtype saved = c->elem; // pick_damage(from: [acid cold]): elements are what the call returns
        const bool same = sig->params[slot].type == VT_INTS && sv_is(sig->params[slot].name, "from");
        c->elem = same && vt_is_def(sig->ret) ? sig->ret : VT_VOID;
        coerce(c, parse_expr(c, sig->params[slot].type), sig->params[slot].type);
        c->elem = saved;
        seg[slot].from = from;
        seg[slot].len = c->code.len - from;
        seg[slot].set = true;
        if (!cc_is(c, ')'))
            cc_expect(c, ',');
    }
    cc_expect(c, ')');
    if (c->err != DND_OK)
        return;
    // Lay the arguments out in parameter order, filling in defaults. Code is position independent.
    bool ordered = true;
    for (u32 i = given; i < sig->n; i++)
        ordered &= seg[i].set && (i == given || seg[i].from == seg[i - 1].from + seg[i - 1].len);
    if (ordered)
        return;
    const dnd_allocator *a = &c->db->alloc;
    const u32 n = c->code.len - base;
    vec(u32) code = {};
    vec(u32) lines = {};
    if (vec_reserve(a, &code, n + 1) != DND_OK || vec_reserve(a, &lines, n + 1) != DND_OK) {
        c->err = DND_E_NOMEM;
        vec_free(a, &code);
        return;
    }
    if (n > 0) {
        memcpy(code.data, c->code.data + base, n * sizeof(u32));
        memcpy(lines.data, c->lines.data + base, n * sizeof(u32));
    }
    truncate_code(c, base);
    constexpr u32 MOVED = 1u << 31;
    for (u32 i = given; i < sig->n; i++) {
        if (seg[i].set) {
            for (u32 k = 0; k < c->saves.len; k++) // follow OP_VS instructions inside the arguments
                if (c->saves.data[k] - seg[i].from < seg[i].len)
                    c->saves.data[k] = (c->saves.data[k] - seg[i].from + c->code.len) | MOVED;
            for (u32 k = 0; k < seg[i].len; k++) {
                if (vec_push(a, &c->code, code.data[seg[i].from - base + k]) != DND_OK ||
                    vec_push(a, &c->lines, lines.data[seg[i].from - base + k]) != DND_OK)
                    c->err = DND_E_NOMEM;
            }
        } else if (sig->params[i].optional) {
            emit_push(c, sig->params[i].def);
        } else {
            cc_error(c, "missing argument '%v'", sig->params[i].name);
        }
    }
    for (u32 k = 0; k < c->saves.len; k++)
        c->saves.data[k] &= ~MOVED;
    vec_free(a, &code);
    vec_free(a, &lines);
}

static void require_context(cc *c, u32 cx, sv what)
{
    u32 have = c->cx;
    for (def_id s = c->scope; s != 0; s = db_def(c->db, s)->parent)
        if (db_def(c->db, s)->kind == K_ZONE)
            have |= CX_ZONE; // whatever belongs to a zone knows which one
    // Functions are not checked: outside its context a call has no effect.
    if (!c->is_fn && (have & cx) != cx)
        cc_error(c, "'%v' is not available in this event", what);
}

// Saves compiled since `first` can only be about effects applied up to here.
static void close_saves(cc *c, u32 first)
{
    for (u32 i = first; i < c->saves.len; i++)
        c->code.data[c->saves.data[i]] |= c->applied.len << 8;
    c->saves.len = umin(c->saves.len, first);
}

// Calls a builtin, host function or script function; false when `name` is none of these.
static bool parse_call(cc *c, sv name, u32 given, vtype receiver, vtype *ret)
{
    dnd_content *db = c->db;
    const i32 b = find_builtin(c, name);
    if (b >= 0) {
        signature sig;
        const builtin *def = builtin_get((u32)b);
        if (!sig_parse(def->sig, &sig))
            cc_error(c, "internal: bad signature of '%v'", name);
        require_context(c, def->cx, name);
        if (given > 0)
            coerce(c, receiver, sig.params[0].type);
        const bool saved = c->in_apply;
        c->in_apply = sv_is(name, "apply");
        parse_args(c, &sig, given);
        c->in_apply = saved;
        if (sv_is(name, "damage") || sv_is(name, "damage_all") || sv_is(name, "save_half") ||
            sv_is(name, "save_negates"))
            c->calls |= AF_DAMAGES;
        if (sv_is(name, "spell_attack"))
            c->calls |= AF_STRIKES;
        c->ends |= sv_is(name, "end_spell") || sv_is(name, "end_effect") || sv_is(name, "remove");
        if (sv_is(name, "save") || sv_is(name, "save_margin") || sv_is(name, "save_half") ||
            sv_is(name, "save_negates")) {
            c->calls |= AF_SAVES;
            const u32 at = emit(c, OP_VS, (i32)(c->applied.len << 12), 0);
            if (vec_push(&c->db->alloc, &c->saves, at) != DND_OK)
                c->err = DND_E_NOMEM;
        }
        emit(c, OP_CALL, b << 8 | (i32)sig.n, 1 - (i32)sig.n);
        *ret = sig.ret;
        return true;
    }
    for (u32 i = 0; i < db->host_fns.len; i++) {
        if (!sv_is(name, db_str(db, db->host_fns.data[i].name)))
            continue;
        signature sig;
        if (!sig_parse(db_str(db, db->host_fns.data[i].sig), &sig))
            cc_error(c, "bad signature of host function '%v'", name);
        if (given > 0)
            coerce(c, receiver, sig.params[0].type);
        parse_args(c, &sig, given);
        emit(c, OP_HOST, (i32)i << 8 | (i32)sig.n, 1 - (i32)sig.n);
        *ret = sig.ret;
        return true;
    }
    const def_id fn = cc_resolve(c, K_FN, name);
    if (fn == 0)
        return false;
    if (db_ensure(db, fn) != DND_OK) {
        cc_error(c, "function '%v' does not compile", name);
        return true;
    }
    const fn_def *f = db_def(db, fn)->data;
    signature sig = {.n = f->n_params, .ret = f->ret};
    for (u32 i = 0; i < f->n_params; i++)
        sig.params[i] = (sig_param){.name = sv_from(db_str(db, f->names[i])), .type = f->params[i],
                                    .optional = (f->optional >> i & 1) != 0, .def = f->defaults[i]};
    if (given > 0)
        coerce(c, receiver, sig.params[0].type);
    parse_args(c, &sig, given);
    if (f->code.at != 0) { // the function's effects count as applied here
        const u32 n = db->code.data[f->code.at - 1];
        for (u32 i = 0; i < n; i++)
            note_applied(c, db->code.data[f->code.at - 1 - n + i]);
    }
    emit(c, OP_FN, (i32)fn, 1 - (i32)sig.n);
    *ret = f->ret;
    return true;
}

// An optional type after the name of a variable, such as "shape: monster".
vtype cc_var_type(cc *c)
{
    if (!cc_accept(c, ':'))
        return VT_VOID;
    const sv name = cc_ident(c);
    const vtype t = vt_parse(name);
    if (t == VT_VOID)
        cc_error(c, "unknown type '%v'", name);
    if (t == VT_LIST || t == VT_INTS || t == VT_DMGS || t == VT_STR)
        cc_error(c, "a variable can't keep '%v'", name);
    return t;
}

static i32 find_local(const cc *c, str_id id)
{
    for (i32 i = (i32)c->n_locals - 1; i >= 0; i--)
        if (id != 0 && c->locals[i].name == id)
            return i;
    return -1;
}

static i32 find_var(const cc *c, str_id id)
{
    for (u32 i = 0; id != 0 && i < c->n_vars; i++)
        if (c->vars[i].name == id)
            return (i32)i;
    return -1;
}

static vtype var_type(const cc *c, i32 var) { return c->vars[var].type != 0 ? c->vars[var].type : VT_VAR; }

static bool dice_word(sv s, i32 *sides)
{
    if (s.n < 2 || s.p[0] != 'd')
        return false;
    i32 v = 0;
    for (u32 i = 1; i < s.n; i++) {
        if (s.p[i] < '0' || s.p[i] > '9')
            return false;
        v = v * 10 + (s.p[i] - '0');
    }
    *sides = v;
    return true;
}

static vtype parse_symbol(cc *c, vtype want)
{
    static const char *const sizes[] = {"tiny", "small", "medium", "large", "huge", "gargantuan"};
    static const struct {
        const char *name;
        vtype type;
        i64 value;
        enum move_mode mode;
    } constants[] = {
        {"true", VT_BOOL, 1, 0}, {"false", VT_BOOL, 0, 0}, {"none", VT_INT, 0, 0},
        {"touch", VT_INT, -1, 0}, {"unlimited", VT_INT, INT32_MAX, 0},
    };
    static const char *const modes[] = {
#define X(n, s) s,
        MOVE_MODE_LIST(X)
#undef X
    };
    const token start = c->tok;
    const sv word = c->tok.text;
    const str_id id = str_find(&c->db->strings, word);

    i32 slot = find_local(c, id);
    if (slot >= 0) {
        cc_next(c);
        emit(c, OP_LDL, slot, 1);
        return c->locals[slot].type;
    }
    slot = find_var(c, id);
    if (slot >= 0) {
        cc_next(c);
        emit(c, OP_LDV, slot, 1);
        return var_type(c, slot);
    }
    if (peek_is(c, '@')) { // kind@name spells out the namespace
        for (u32 k = 1; k < K_COUNT; k++) {
            if (sv_is(word, kind_keyword((def_kind)k))) {
                cc_next(c);
                cc_next(c);
                const def_id def = cc_ref(c, (def_kind)k);
                emit_push(c, kind_is_enum((def_kind)k) ? db_index(c->db, def) : def);
                return (vtype)(VT_DEF + k);
            }
        }
    }
    // A definition name where the context expects one.
    if (vt_is_def(want)) {
        const u32 pos = c->pos, line = c->line;
        const token prev = c->prev;
        const sv name = cc_dotted(c);
        const def_id def = cc_resolve(c, vt_kind(want), name);
        if (def != 0) {
            emit_push(c, kind_is_enum(vt_kind(want)) ? db_index(c->db, def) : def);
            if (c->in_apply && want == VT_DEF + K_EFFECT)
                note_applied(c, def);
            return want;
        }
        c->pos = pos;
        c->line = line;
        c->prev = prev;
        c->tok = start;
    }
    for (u32 f = 0; f < F_COUNT; f++) {
        static const struct {
            const char *name;
            vtype type;
            u32 cx;
        } fields[] = {
#define X(n, s, t, cx, w) {s, t, cx},
            FIELD_LIST(X)
#undef X
        };
        if (sv_is(word, fields[f].name)) {
            cc_next(c);
            require_context(c, fields[f].cx, word);
            emit(c, OP_FIELD, (i32)f, 1);
            return fields[f].type;
        }
    }
    for (u32 i = 0; i < countof(constants); i++) {
        if (sv_is(word, constants[i].name)) {
            cc_next(c);
            emit_push(c, constants[i].value);
            return constants[i].type;
        }
    }
    for (u32 i = 0; i < countof(sizes); i++) {
        if (sv_is(word, sizes[i])) {
            cc_next(c);
            emit_push(c, i);
            return VT_SIZE;
        }
    }
    if (want == VT_MODE) {
        for (u32 i = 0; i < countof(modes); i++) {
            if (sv_is(word, modes[i])) {
                cc_next(c);
                emit_push(c, i);
                return VT_MODE;
            }
        }
    }
    i32 sides;
    if (dice_word(word, &sides)) {
        cc_next(c);
        emit_push(c, dice_make(1, sides, 0));
        return VT_DICE;
    }
    if (vt_is_def(want))
        cc_error(c, "unknown %s '%v'", kind_keyword(vt_kind(want)), word);
    else
        cc_error(c, "unknown name '%v'", word);
    return VT_VOID;
}

static bool is_dice(vtype t) { return t == VT_DICE || t == VT_DMG; }

static vtype list_elem(vtype want)
{
    return want == VT_LIST ? VT_ENT : want == VT_DMGS ? VT_DMG : VT_VOID;
}

static vtype parse_list(cc *c, vtype want)
{
    cc_expect(c, '[');
    vtype elem = want == VT_INTS && c->elem != VT_VOID ? c->elem : list_elem(want);
    u32 n = 0;
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        const vtype t = parse_expr(c, elem);
        if (elem == VT_VOID)
            elem = t == VT_DICE ? VT_DMG : t;
        coerce(c, t, elem);
        n++;
        if (!cc_accept(c, ',') && !cc_is(c, ']') && !vt_is_def(elem))
            cc_expect(c, ',');
    }
    cc_expect(c, ']');
    emit(c, OP_LIST, (i32)n, 1 - (i32)n);
    return elem == VT_ENT ? VT_LIST : elem == VT_DMG ? VT_DMGS : VT_INTS;
}

static vtype parse_primary(cc *c, vtype want)
{
    const token t = c->tok;
    switch (t.kind) {
    case TK_INT:
        cc_next(c);
        emit_push(c, t.value * cc_unit(c));
        return VT_INT;
    case TK_DICE:
        cc_next(c);
        emit_push(c, t.value);
        return VT_DICE;
    case TK_STR: emit_push(c, cc_string(c)); return VT_STR;
    case TK_ID:
        if (peek_is(c, '(')) {
            vtype ret = VT_VOID;
            if (find_local(c, str_find(&c->db->strings, t.text)) < 0) {
                cc_next(c);
                if (c->tok.nl_before)
                    cc_error(c, "unexpected newline before '('");
                if (parse_call(c, t.text, 0, VT_VOID, &ret))
                    return ret;
                c->tok = t;
                cc_error(c, "unknown function '%v'", t.text);
                return VT_VOID;
            }
        }
        return parse_symbol(c, want);
    case TK_OP:
        if (cc_accept(c, '(')) {
            // (level >= 5 ? 2 : 1)d8: what looks like dice from outside may be a count inside.
            const vtype r = parse_expr(c, is_dice(want) ? VT_VOID : want);
            cc_expect(c, ')');
            return r;
        }
        if (cc_is(c, '['))
            return parse_list(c, want);
        break;
    default: break;
    }
    cc_error(c, "expected an expression but found '%v'", t.text);
    return VT_VOID;
}

static i32 add_local(cc *c, str_id name, vtype type)
{
    if (c->n_locals >= VM_LOCALS) {
        cc_error(c, "too many local variables");
        return 0;
    }
    c->locals[c->n_locals] = (local_var){name, type};
    c->n_locals++;
    c->max_locals = umax(c->max_locals, c->n_locals);
    return (i32)c->n_locals - 1;
}

// LIST where CONDITION: keeps the elements for which the condition on `it` holds.
static void parse_where(cc *c)
{
    const u32 saved = c->n_locals;
    const i32 l = add_local(c, 0, VT_LIST), i = add_local(c, 0, VT_INT);
    const i32 out = add_local(c, 0, VT_LIST);
    const i32 it = add_local(c, cc_intern(c, SV("it")), VT_ENT);
    const i32 named = c->each_name != 0 ? add_local(c, c->each_name, VT_ENT) : -1;
    emit(c, OP_DUP, 0, 1);
    emit(c, OP_STL, l, -1);
    emit(c, OP_LNEW, 0, 0);
    emit(c, OP_STL, out, -1);
    emit_push(c, 0);
    emit(c, OP_STL, i, -1);
    const u32 top = c->code.len;
    emit(c, OP_LDL, i, 1);
    emit(c, OP_LDL, l, 1);
    emit(c, OP_LEN, 0, 0);
    emit(c, OP_LT, 0, -1);
    const u32 to_end = emit(c, OP_JZ, 0, -1);
    emit(c, OP_LDL, l, 1);
    emit(c, OP_LDL, i, 1);
    emit(c, OP_AT, 0, -1);
    emit(c, OP_STL, it, -1);
    if (named >= 0) {
        emit(c, OP_LDL, it, 1);
        emit(c, OP_STL, named, -1);
    }
    emit(c, OP_LDL, i, 1);
    emit_push(c, 1);
    emit(c, OP_ADD, 0, -1);
    emit(c, OP_STL, i, -1);
    coerce(c, parse_expr(c, VT_BOOL), VT_BOOL);
    emit_jump_to(c, OP_JZ, top, -1);
    emit(c, OP_LDL, out, 1);
    emit(c, OP_LDL, it, 1);
    emit(c, OP_LADD, 0, -1);
    emit(c, OP_POP, 0, -1);
    emit_jump_to(c, OP_JMP, top, 0);
    patch_here(c, to_end);
    emit(c, OP_LDL, out, 1);
    c->n_locals = saved;
}

static vtype parse_postfix(cc *c, vtype want)
{
    static const struct {
        const char *name;
        vtype recv, type;
    } props[] = {
#define X(n, s, r, t) {s, r, t},
        PROP_LIST(X)
#undef X
    };
    vtype t = parse_primary(c, want);
    while (c->err == DND_OK) {
        if (cc_is(c, '.')) {
            cc_next(c);
            const sv name = cc_ident(c);
            const bool call = cc_is(c, '(') && !c->tok.nl_before;
            if (t == VT_VAR && !call) { // a variable of no declared type is whatever has such a property
                u32 kinds = 0;
                for (u32 p = 0; p < P_COUNT; p++)
                    if (sv_is(name, props[p].name) && kinds++ == 0)
                        t = props[p].recv;
                if (kinds > 1)
                    cc_error(c, "several things have a property '%v': declare what the variable holds, like (foe: ent)", name);
            }
            if (call) {
                vtype ret = VT_VOID;
                if (!parse_call(c, name, 1, t, &ret))
                    cc_error(c, "unknown function '%v'", name);
                t = ret;
                continue;
            }
            u32 i = 0;
            while (i < P_COUNT && !(props[i].recv == t && sv_is(name, props[i].name)))
                i++;
            if (i == P_COUNT) {
                cc_error(c, "%s has no property '%v'", vt_name(t), name);
                break;
            }
            emit(c, OP_PROP, (i32)i, 0);
            t = props[i].type;
        } else if (cc_is(c, '[') && c->tok.glued && (t == VT_LIST || t == VT_INTS)) {
            cc_next(c);
            coerce(c, parse_expr(c, VT_INT), VT_INT);
            cc_expect(c, ']');
            emit(c, OP_AT, 0, -1);
            t = t == VT_LIST ? VT_ENT : VT_VAR;
        } else if (t == VT_LIST && cc_is_id(c, "where")) {
            cc_next(c);
            parse_where(c);
        } else if (c->tok.kind == TK_ID && !c->tok.nl_before && (t == VT_INT || t == VT_DICE || t == VT_VAR)) {
            i32 sides;
            if (t != VT_DICE && c->tok.glued && dice_word(c->tok.text, &sides)) {
                cc_next(c);
                emit(c, OP_DICE, sides, 0); // (8 + up)d6
                t = VT_DICE;
                continue;
            }
            const def_id type = cc_resolve(c, K_DAMAGE, c->tok.text);
            if (type == 0)
                break;
            cc_next(c);
            if (t != VT_DICE)
                emit(c, OP_DICE, -1, 0);
            emit_push(c, db_index(c->db, type));
            emit(c, OP_TYPE, 0, -1);
            c->types |= bit64(db_index(c->db, type));
            t = VT_DMG;
        } else {
            break;
        }
    }
    return t;
}

static vtype parse_unary(cc *c, vtype want)
{
    if (cc_accept(c, '-')) {
        const vtype t = parse_unary(c, want);
        if (t == VT_DICE || t == VT_DMG) {
            emit(c, OP_DNEG, 0, 0);
            return t;
        }
        coerce(c, t, VT_INT);
        emit(c, OP_NEG, 0, 0);
        return VT_INT;
    }
    if (cc_is(c, '+')) {
        cc_next(c);
        return parse_unary(c, want);
    }
    if (cc_is(c, '!') || cc_is_id(c, "not")) {
        cc_next(c);
        coerce(c, parse_unary(c, VT_BOOL), VT_BOOL);
        emit(c, OP_NOT, 0, 0);
        return VT_BOOL;
    }
    return parse_postfix(c, want);
}

typedef struct binop {
    i32 prec;
    enum opcode op;
} binop;

static binop current_binop(const cc *c)
{
    if (c->tok.kind == TK_ID && !c->tok.nl_before) {
        if (sv_is(c->tok.text, "or"))
            return (binop){1, OP_OR};
        if (sv_is(c->tok.text, "and"))
            return (binop){2, OP_AND};
        if (sv_is(c->tok.text, "in"))
            return (binop){4, OP_HAS};
        return (binop){};
    }
    if (c->tok.kind != TK_OP)
        return (binop){};
    switch (c->tok.op) {
    case OP2('|', '|'): return (binop){1, OP_OR};
    case OP2('&', '&'): return (binop){2, OP_AND};
    case OP2('=', '='): return (binop){3, OP_EQ};
    case OP2('!', '='): return (binop){3, OP_NE};
    case '<': return (binop){4, OP_LT};
    case OP2('<', '='): return (binop){4, OP_LE};
    case '>': return (binop){4, OP_GT};
    case OP2('>', '='): return (binop){4, OP_GE};
    case '+': return (binop){5, OP_ADD};
    case '-': return (binop){5, OP_SUB};
    case '*': return (binop){6, OP_MUL};
    case '/': return (binop){6, OP_DIV};
    case '%': return (binop){6, OP_MOD};
    default: return (binop){};
    }
}

static vtype parse_binary(cc *c, i32 min_prec, vtype want)
{
    vtype left = parse_unary(c, want);
    for (;;) {
        const binop b = current_binop(c);
        if (b.prec == 0 || b.prec < min_prec || c->err != DND_OK)
            return left;
        cc_next(c);
        if (b.op == OP_AND || b.op == OP_OR) {
            coerce(c, left, VT_BOOL);
            const u32 jump = emit(c, b.op, 0, -1);
            coerce(c, parse_binary(c, b.prec + 1, VT_BOOL), VT_BOOL);
            patch_here(c, jump);
            left = VT_BOOL;
            continue;
        }
        if (b.op == OP_HAS) {
            const vtype list = left == VT_ENT ? VT_LIST : VT_INTS;
            if (cc_is(c, '[')) { // elements share the type of the left operand
                cc_next(c);
                i32 n = 0;
                while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
                    coerce(c, parse_expr(c, left), left);
                    n++;
                    (void)cc_accept(c, ',');
                }
                cc_expect(c, ']');
                emit(c, OP_LIST, n, 1 - n);
            } else {
                coerce(c, parse_binary(c, b.prec + 1, list), list);
            }
            emit(c, OP_HAS, 0, -1);
            left = VT_BOOL;
            continue;
        }
        const bool compares = b.prec == 3 || b.prec == 4;
        if (left == VT_VAR && !compares)
            left = VT_INT;
        vtype right = parse_binary(c, b.prec + 1, compares || is_dice(left) ? left : want);
        if (right == VT_VAR && !compares)
            right = VT_INT;
        if (compares) {
            if (left != right && left != VT_VAR && right != VT_VAR && !(is_ref(left) && right == VT_INT)) {
                coerce(c, right, left == VT_BOOL ? VT_INT : left);
            }
            if (is_dice(left))
                cc_error(c, "roll the dice before comparing them");
            emit(c, b.op, 0, -1);
            left = VT_BOOL;
        } else if ((b.op == OP_ADD || b.op == OP_SUB) && (is_dice(left) || is_dice(right))) {
            if (b.op == OP_SUB)
                emit(c, is_dice(right) ? OP_DNEG : OP_NEG, 0, 0);
            if ((!is_dice(left) && left != VT_INT) || (!is_dice(right) && right != VT_INT))
                cc_error(c, "cannot add %s and %s", vt_name(left), vt_name(right));
            emit(c, OP_DADD, (left == VT_INT) | (right == VT_INT) << 1, -1);
            left = left == VT_DMG || right == VT_DMG ? VT_DMG : VT_DICE;
        } else {
            if (left != VT_INT && left != VT_BOOL && left != VT_SIZE)
                cc_error(c, "arithmetic needs numbers, not %s", vt_name(left));
            coerce(c, right, VT_INT);
            emit(c, b.op, 0, -1);
            left = left == VT_SIZE ? VT_SIZE : VT_INT;
        }
    }
}

static vtype parse_expr(cc *c, vtype want)
{
    const vtype t = parse_binary(c, 1, want);
    if (!cc_is(c, '?'))
        return t;
    cc_next(c);
    coerce(c, t, VT_BOOL);
    const u32 to_else = emit(c, OP_JZ, 0, -1);
    const vtype a = parse_expr(c, want);
    if (want != VT_VOID && want != VT_BOOL)
        coerce(c, a, want);
    const u32 to_end = emit(c, OP_JMP, 0, 0);
    patch_here(c, to_else);
    c->depth--;
    cc_expect(c, ':');
    const vtype b = parse_expr(c, want == VT_VOID ? a : want);
    const vtype result = want != VT_VOID && want != VT_BOOL ? want : a;
    coerce(c, b, result);
    patch_here(c, to_end);
    return result;
}

// --- statements ------------------------------------------------------------------------------------------------------
static void parse_block(cc *c);

constexpr u32 MAX_BREAKS = 16;
typedef struct loop_save {
    u32 *breaks;
    u32 n_breaks;
    bool in_loop;
} loop_save;

static void parse_loop_body(cc *c, u32 top)
{
    // `break` jumps are collected in c->breaks; `continue` jumps back to the loop header.
    u32 breaks[MAX_BREAKS];
    const loop_save saved = {c->breaks, c->n_breaks, c->in_loop};
    const u32 saved_top = c->loop_top;
    c->breaks = breaks;
    c->n_breaks = 0;
    c->in_loop = true;
    c->loop_top = top;
    parse_block(c);
    emit_jump_to(c, OP_JMP, top, 0);
    for (u32 i = 0; i < c->n_breaks; i++)
        patch_here(c, breaks[i]);
    c->breaks = saved.breaks;
    c->n_breaks = saved.n_breaks;
    c->in_loop = saved.in_loop;
    c->loop_top = saved_top;
}

static void parse_if(cc *c)
{
    coerce(c, parse_expr(c, VT_BOOL), VT_BOOL);
    const u32 to_else = emit(c, OP_JZ, 0, -1);
    parse_block(c);
    if (!cc_accept_id(c, "else")) {
        patch_here(c, to_else);
        return;
    }
    const u32 to_end = emit(c, OP_JMP, 0, 0);
    patch_here(c, to_else);
    if (cc_accept_id(c, "if"))
        parse_if(c);
    else
        parse_block(c);
    patch_here(c, to_end);
}

static void parse_while(cc *c)
{
    const u32 top = c->code.len;
    coerce(c, parse_expr(c, VT_BOOL), VT_BOOL);
    const u32 to_end = emit(c, OP_JZ, 0, -1);
    parse_loop_body(c, top);
    patch_here(c, to_end);
}

static void parse_each(cc *c)
{
    const u32 saved = c->n_locals;
    const str_id name = cc_ident_id(c);
    if (!cc_accept_id(c, "in"))
        cc_error(c, "expected 'in'");
    const str_id outer = c->each_name;
    c->each_name = name;
    const vtype t = parse_expr(c, VT_VOID);
    c->each_name = outer;
    const vtype list = t == VT_ENT ? VT_LIST : t;
    if (list != VT_LIST && list != VT_INTS)
        cc_error(c, "'each' needs a list, not %s", vt_name(t));
    coerce(c, t, list);
    const i32 l = add_local(c, 0, list), i = add_local(c, 0, VT_INT);
    const i32 x = add_local(c, name, list == VT_LIST ? VT_ENT : VT_VAR);
    emit(c, OP_STL, l, -1);
    emit_push(c, -1);
    emit(c, OP_STL, i, -1);
    const u32 top = c->code.len;
    emit(c, OP_LDL, i, 1);
    emit_push(c, 1);
    emit(c, OP_ADD, 0, -1);
    emit(c, OP_STL, i, -1);
    emit(c, OP_LDL, i, 1);
    emit(c, OP_LDL, l, 1);
    emit(c, OP_LEN, 0, 0);
    emit(c, OP_LT, 0, -1);
    const u32 to_end = emit(c, OP_JZ, 0, -1);
    emit(c, OP_LDL, l, 1);
    emit(c, OP_LDL, i, 1);
    emit(c, OP_AT, 0, -1);
    emit(c, OP_STL, x, -1);
    parse_loop_body(c, top);
    patch_here(c, to_end);
    c->n_locals = saved;
}

static void parse_for(cc *c)
{
    const u32 saved = c->n_locals;
    const str_id name = cc_ident_id(c);
    if (!cc_accept_id(c, "in"))
        cc_error(c, "expected 'in'");
    coerce(c, parse_expr(c, VT_INT), VT_INT);
    cc_expect(c, OP2('.', '.'));
    const i32 x = add_local(c, name, VT_INT), hi = add_local(c, 0, VT_INT);
    emit_push(c, 1);
    emit(c, OP_SUB, 0, -1);
    emit(c, OP_STL, x, -1);
    coerce(c, parse_expr(c, VT_INT), VT_INT);
    emit(c, OP_STL, hi, -1);
    const u32 top = c->code.len;
    emit(c, OP_LDL, x, 1);
    emit_push(c, 1);
    emit(c, OP_ADD, 0, -1);
    emit(c, OP_STL, x, -1);
    emit(c, OP_LDL, x, 1);
    emit(c, OP_LDL, hi, 1);
    emit(c, OP_LE, 0, -1);
    const u32 to_end = emit(c, OP_JZ, 0, -1);
    parse_loop_body(c, top);
    patch_here(c, to_end);
    c->n_locals = saved;
}

static void call_named(cc *c, const char *name, i32 argc)
{
    const i32 b = find_builtin(c, sv_from(name));
    if (b < 0)
        cc_error(c, "internal: missing builtin '%s'", name);
    c->ends |= sv_is(sv_from(name), "end");
    emit(c, OP_CALL, b << 8 | argc, 1 - argc);
}

// choose "prompt" { "Label" { ... }  "Label" when cond { ... } }
// Conditions and labels are evaluated first (chained through jumps over the bodies), then the
// player is asked, then control jumps back to the selected body.
static void parse_choose(cc *c)
{
    constexpr u32 MAX_OPTIONS = 24;
    u32 body[MAX_OPTIONS], done[MAX_OPTIONS];
    u32 n = 0;
    emit_push(c, cc_string(c));
    call_named(c, "choice_begin", 1);
    emit(c, OP_POP, 0, -1);
    cc_expect(c, '{');
    while (!cc_is(c, '}') && c->tok.kind != TK_EOF) {
        if (n == MAX_OPTIONS) {
            cc_error(c, "too many options");
            return;
        }
        emit_push(c, cc_string(c));
        if (cc_accept_id(c, "when"))
            coerce(c, parse_expr(c, VT_BOOL), VT_BOOL);
        else
            emit_push(c, 1);
        call_named(c, "choice_add", 2);
        emit(c, OP_POP, 0, -1);
        const u32 over = emit(c, OP_JMP, 0, 0);
        const u32 open = c->saves.len;
        body[n] = c->code.len;
        parse_block(c);
        close_saves(c, open);
        done[n++] = emit(c, OP_JMP, 0, 0);
        patch_here(c, over);
    }
    cc_expect(c, '}');
    call_named(c, "choice_ask", 0);
    const i32 pick = add_local(c, 0, VT_INT);
    emit(c, OP_STL, pick, -1);
    for (u32 i = 0; i < n; i++) {
        emit(c, OP_LDL, pick, 1);
        emit_push(c, i);
        emit(c, OP_EQ, 0, -1);
        emit_jump_to(c, OP_JNZ, body[i], -1);
    }
    for (u32 i = 0; i < n; i++)
        patch_here(c, done[i]);
    c->n_locals--;
}

static bool parse_assignment(cc *c)
{
    const str_id id = str_find(&c->db->strings, c->tok.text);
    const i32 local = find_local(c, id);
    const i32 var = local < 0 ? find_var(c, id) : -1;
    if (local < 0 && var < 0)
        return false;
    // Only an assignment operator makes this an assignment.
    u32 p = c->pos;
    while (p < c->len && (c->src[p] == ' ' || c->src[p] == '\t'))
        p++;
    const char a = p < c->len ? c->src[p] : '\0', b = p + 1 < c->len ? c->src[p + 1] : '\0';
    const bool plain = a == '=' && b != '=';
    const bool compound = (a == '+' || a == '-' || a == '*') && b == '=';
    if (!plain && !compound)
        return false;
    cc_next(c);
    cc_next(c);
    vtype type = local >= 0 ? c->locals[local].type : var_type(c, var);
    if (type == VT_VAR)
        type = VT_INT;
    if (compound)
        emit(c, local >= 0 ? OP_LDL : OP_LDV, local >= 0 ? local : var, 1);
    const vtype t = parse_expr(c, type);
    if (compound && is_dice(type)) {
        if (a == '-')
            emit(c, is_dice(t) ? OP_DNEG : OP_NEG, 0, 0);
        emit(c, OP_DADD, (t == VT_INT) << 1, -1);
    } else {
        coerce(c, t, var >= 0 && !compound && var_type(c, var) == VT_VAR ? VT_VAR : type);
        if (compound)
            emit(c, a == '+' ? OP_ADD : a == '-' ? OP_SUB : OP_MUL, 0, -1);
    }
    emit(c, local >= 0 ? OP_STL : OP_STV, local >= 0 ? local : var, -1);
    return true;
}

static void parse_statement(cc *c)
{
    if (cc_accept(c, ';'))
        return;
    if (cc_is(c, '{')) { // names declared inside end with it
        parse_block(c);
        return;
    }
    if (c->tok.kind == TK_ID) {
        if (cc_accept_id(c, "let")) {
            const str_id name = cc_ident_id(c);
            vtype want = VT_VOID;
            if (cc_accept(c, ':')) { // let blade: item = ...
                want = vt_parse(cc_ident(c));
                if (want == VT_VOID)
                    cc_error(c, "unknown type '%v'", c->prev.text);
            }
            cc_expect(c, '=');
            const vtype t = parse_expr(c, want);
            coerce(c, t, want);
            if (t == VT_VOID)
                cc_error(c, "this expression has no value");
            emit(c, OP_STL, add_local(c, name, want != VT_VOID ? want : t), -1);
            return;
        }
        if (cc_accept_id(c, "if")) {
            parse_if(c);
            return;
        }
        if (cc_accept_id(c, "while")) {
            parse_while(c);
            return;
        }
        if (cc_accept_id(c, "each")) {
            parse_each(c);
            return;
        }
        if (cc_accept_id(c, "for")) {
            parse_for(c);
            return;
        }
        if (cc_is_id(c, "choose") && !peek_is(c, '(')) {
            cc_next(c);
            parse_choose(c);
            return;
        }
        if (cc_accept_id(c, "break") || cc_is_id(c, "continue")) {
            const bool is_break = sv_is(c->prev.text, "break");
            if (!is_break)
                cc_next(c);
            if (!c->in_loop) {
                cc_error(c, "not inside a loop");
            } else if (!is_break) {
                emit_jump_to(c, OP_JMP, c->loop_top, 0);
            } else if (c->n_breaks == MAX_BREAKS) {
                cc_error(c, "too many breaks in one loop");
            } else {
                c->breaks[c->n_breaks++] = emit(c, OP_JMP, 0, 0);
            }
            return;
        }
        if (cc_accept_id(c, "return")) {
            if (cc_is(c, '}') || cc_is(c, ';') || c->tok.nl_before) {
                emit_push(c, 0);
            } else {
                coerce(c, parse_expr(c, c->ret), c->ret);
            }
            emit(c, OP_RET, 0, -1);
            return;
        }
        if (cc_is_id(c, "end") && !peek_is(c, '(')) { // end this effect and stop
            cc_next(c);
            call_named(c, "end", 0);
            emit(c, OP_RET, 0, -1);
            return;
        }
        if (parse_assignment(c))
            return;
    }
    (void)parse_expr(c, VT_VOID);
    emit(c, OP_POP, 0, -1);
}

static void parse_block(cc *c)
{
    const u32 saved = c->n_locals;
    cc_expect(c, '{');
    while (!cc_is(c, '}') && c->tok.kind != TK_EOF)
        parse_statement(c);
    cc_expect(c, '}');
    c->n_locals = saved;
}

// --- entry points ----------------------------------------------------------------------------------------------------
static void begin_code(cc *c, u32 cx)
{
    c->cx = cx;
    c->n_locals = c->max_locals = 0;
    c->each_name = 0;
    c->depth = 0;
    c->ret = VT_VOID;
    c->in_loop = c->in_apply = c->is_fn = false;
    c->calls = 0;
    c->types = 0;
    c->applied.len = c->saves.len = 0;
    truncate_code(c, 0);
}

static code_ref finish_code(cc *c)
{
    dnd_content *db = c->db;
    if (c->err != DND_OK)
        return (code_ref){};
    close_saves(c, 0);
    const u32 n_applied = c->applied.len;
    if (vec_push(&c->db->alloc, &c->applied, n_applied) != DND_OK)
        c->err = DND_E_NOMEM;
    for (u32 i = 0; i < c->applied.len; i++)
        if (vec_push(&db->alloc, &db->code, c->applied.data[i]) != DND_OK ||
            vec_push(&db->alloc, &db->code_line, 0) != DND_OK)
            c->err = DND_E_NOMEM;
    const code_ref ref = {.at = db->code.len, .locals = (u16)c->max_locals};
    for (u32 i = 0; i < c->code.len; i++) {
        if (vec_push(&db->alloc, &db->code, c->code.data[i]) != DND_OK ||
            vec_push(&db->alloc, &db->code_line, c->lines.data[i]) != DND_OK)
            c->err = DND_E_NOMEM;
    }
    return ref;
}

value_src cc_expr_value(cc *c, vtype want, u32 cx, vtype *got)
{
    begin_code(c, cx);
    const vtype t = parse_expr(c, want);
    coerce(c, t, want);
    if (got != nullptr)
        *got = want == VT_VOID ? t : want;
    value_src v = {};
    if (c->err != DND_OK)
        return v;
    if (const_eval(c, 0, &v.k)) {
        v.is_const = true;
        return v;
    }
    emit(c, OP_RET, 0, -1);
    v.code = finish_code(c);
    return v;
}

code_ref cc_expr_code(cc *c, vtype want, u32 cx)
{
    begin_code(c, cx);
    coerce(c, parse_expr(c, want), want);
    emit(c, OP_RET, 0, -1);
    return finish_code(c);
}

num cc_num(cc *c, u32 cx)
{
    const value_src v = cc_expr_value(c, VT_INT, cx, nullptr);
    return (num){.k = v.is_const ? sat_i32(v.k) : 0, .code = v.code};
}

code_ref cc_block_code(cc *c, u32 cx)
{
    begin_code(c, cx);
    if (!cc_is(c, '{')) {
        cc_error(c, "expected '{' but found '%v'", c->tok.text);
        return (code_ref){};
    }
    // Parse the outermost braces by hand so that the token after '}' is read in property mode.
    c->in_code = true;
    cc_next(c);
    while (!cc_is(c, '}') && c->tok.kind != TK_EOF)
        parse_statement(c);
    c->in_code = false;
    cc_expect(c, '}');
    emit_push(c, 0);
    emit(c, OP_RET, 0, -1);
    return finish_code(c);
}

// fn name(a: int, b: ent) -> bool { ... }   or   fn name(a: int) -> int = expression
void cc_fn_code(cc *c, fn_def *fn)
{
    begin_code(c, 0);
    c->is_fn = true;
    cc_expect(c, '(');
    while (!cc_is(c, ')') && c->tok.kind != TK_EOF) {
        if (fn->n_params == countof(fn->params)) {
            cc_error(c, "too many parameters");
            return;
        }
        const str_id name = cc_ident_id(c);
        cc_expect(c, ':');
        const vtype t = vt_parse(cc_ident(c));
        if (t == VT_VOID)
            cc_error(c, "unknown type '%v'", c->prev.text);
        if (cc_accept(c, '=')) { // fn f(a: int, b: int = 3, c: bool = false, d: ent = none)
            fn->optional |= (u8)(1u << fn->n_params);
            fn->defaults[fn->n_params] = cc_accept_id(c, "true")                                ? 1
                                         : cc_accept_id(c, "false") || cc_accept_id(c, "none") ? 0
                                                                                                 : cc_int(c);
        } else if (fn->optional != 0) {
            cc_error(c, "parameters after an optional one must be optional, too");
        }
        fn->names[fn->n_params] = name;
        fn->params[fn->n_params++] = t;
        (void)add_local(c, name, t);
        if (!cc_is(c, ')'))
            cc_expect(c, ',');
    }
    cc_expect(c, ')');
    if (cc_accept(c, OP2('-', '>')))
        fn->ret = vt_parse(cc_ident(c));
    c->ret = fn->ret;
    if (cc_is(c, '=')) {
        c->in_code = true; // the expression may span lines
        cc_next(c);
        coerce(c, parse_expr(c, fn->ret), fn->ret);
        emit(c, OP_RET, 0, -1);
        fn->code = finish_code(c);
        return;
    }
    if (!cc_is(c, '{')) {
        cc_error(c, "expected a function body");
        return;
    }
    c->in_code = true;
    cc_next(c);
    while (!cc_is(c, '}') && c->tok.kind != TK_EOF)
        parse_statement(c);
    c->in_code = false;
    cc_expect(c, '}');
    emit_push(c, 0);
    emit(c, OP_RET, 0, -1);
    fn->code = finish_code(c);
}
