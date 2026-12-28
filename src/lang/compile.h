// The Grimoire content language: lexer and single-pass script compiler.
//
// Property parsing for each definition kind lives in content/schema_*.c and is built from the
// helpers declared here. Errors are sticky: after the first one the token stream reads as EOF, so
// parsing loops terminate on their own and only the first problem of a definition is reported.
#pragma once

#include "content/db.h"
#include "lang/bytecode.h"

enum tok_kind : u8 { TK_EOF, TK_NL, TK_ID, TK_INT, TK_DICE, TK_STR, TK_OP };

// Operator tokens: single characters are themselves, pairs are combined.
#define OP2(a, b) ((u16)((a) << 8 | (b)))

typedef struct token {
    enum tok_kind kind;
    bool nl_before; // first token on its line
    bool glued;     // no whitespace before it
    u16 op;
    u32 pos, line, col;
    sv text;
    i64 value;
} token;

typedef struct local_var {
    str_id name;
    vtype type;
} local_var;

typedef struct cc {
    dnd_content *db;
    u32 file;
    const char *src;
    u32 len, pos, line, line_start;
    i32 nest;      // depth of ( and [ : newlines are insignificant inside
    bool in_code;  // newlines are insignificant in script blocks
    token tok, prev;
    status err;

    def_id scope;  // definition being compiled, for relative names
    u32 cx;        // context capabilities of the code being compiled
    const var_decl *vars; // variables of the enclosing effect / zone
    u32 n_vars;
    bool is_zone_var;

    vec(u32) code;
    vec(u32) lines;
    local_var locals[VM_LOCALS];
    u32 n_locals, max_locals;
    str_id each_name; // each NAME in ... where: filters may use it instead of `it`
    i32 depth;     // static evaluation stack depth
    u32 *breaks;   // patch lists of the innermost loop
    u32 n_breaks;
    u32 loop_top;
    bool in_loop;
    bool ends;     // some script so far may end the effect it belongs to
    vtype ret;     // function return type
    bool is_fn;    // functions may use anything; what the caller's event lacks reads as zero
    // Effects this code applies, stored in front of it; saves refer to the ones that follow them,
    // which is how "saves to avoid the Charmed condition" are recognized.
    vec(u32) applied;
    vec(u32) saves;  // OP_VS instructions whose range is still open
    bool in_apply;
    u32 calls;       // AF_SAVES, AF_DAMAGES, AF_STRIKES: what the code compiled last can do
    u64 types;       // ... and the types of damage it names
    vtype elem;      // element type of a list argument, VT_VOID = from its first element
} cc;

void cc_init(cc *c, dnd_content *db, u32 file, u32 pos, u32 line);
void cc_free(cc *c);

// --- diagnostics -----------------------------------------------------------------------------------------------------
void cc_error(cc *c, const char *fmt, ...); // %s string, %d int, %v sv
void cc_warn(cc *c, const char *fmt, ...);

// --- token stream ----------------------------------------------------------------------------------------------------
void cc_next(cc *c);
[[nodiscard]] bool cc_is(const cc *c, u16 op);
[[nodiscard]] bool cc_is_id(const cc *c, const char *word);
bool cc_accept(cc *c, u16 op);
bool cc_accept_id(cc *c, const char *word);
void cc_expect(cc *c, u16 op);
[[nodiscard]] sv cc_ident(cc *c);         // consumes an identifier
[[nodiscard]] str_id cc_ident_id(cc *c);  // ... and interns it
[[nodiscard]] i32 cc_int(cc *c);          // optional sign, units, constant arithmetic on literals
[[nodiscard]] i32 cc_range(cc *c, i32 lo, i32 hi); // complains about anything else
i32 cc_unit(cc *c);                        // `minutes`, `ft`, `gp`... -> scale, 1 when absent
[[nodiscard]] str_id cc_string(cc *c);
[[nodiscard]] bool cc_at_end(const cc *c); // end of a property: newline, ';', '}' or EOF
void cc_end_prop(cc *c);
void cc_skip_block(cc *c);                // current token is '{'
[[nodiscard]] str_id cc_intern(cc *c, sv s);

// --- names -----------------------------------------------------------------------------------------------------------
[[nodiscard]] def_id cc_resolve(cc *c, def_kind kind, sv name); // relative to scope; 0 if unknown
[[nodiscard]] sv cc_dotted(cc *c);                              // consumes `a.b.c`
[[nodiscard]] def_id cc_ref(cc *c, def_kind kind);              // consumes a (dotted) name
[[nodiscard]] u32 cc_enum(cc *c, def_kind kind);                // registry index
[[nodiscard]] u64 cc_enum_mask(cc *c, def_kind kind);           // `x` or `[x y z]`

// --- code ------------------------------------------------------------------------------------------------------------
typedef struct value_src { // constant or computed
    bool is_const;
    i64 k;
    code_ref code;
} value_src;

[[nodiscard]] code_ref cc_expr_code(cc *c, vtype want, u32 cx);
[[nodiscard]] value_src cc_expr_value(cc *c, vtype want, u32 cx, vtype *got);
[[nodiscard]] num cc_num(cc *c, u32 cx);               // integer expression, folded if constant
[[nodiscard]] code_ref cc_block_code(cc *c, u32 cx); // `{ statements }`
void cc_fn_code(cc *c, fn_def *fn);

// --- shared tables ---------------------------------------------------------------------------------------------------
[[nodiscard]] vtype vt_parse(sv name);
[[nodiscard]] vtype cc_var_type(cc *c); // `: type` after the name of a variable, VT_VOID if there is none
[[nodiscard]] const char *vt_name(vtype t);

typedef struct sig_param {
    sv name;
    vtype type;
    bool optional;
    i64 def;
} sig_param;
constexpr u32 SIG_MAX = 12;
typedef struct signature {
    sig_param params[SIG_MAX];
    u32 n;
    vtype ret;
} signature;
[[nodiscard]] bool sig_parse(const char *text, signature *out);

struct rctx;
typedef status (*builtin_fn)(struct rctx *c, const i64 *args, i64 *ret);
typedef struct builtin {
    const char *name;
    u32 cx;          // required context
    const char *sig; // "t:ent, what:effect, dur:int=-1 -> eff"
    builtin_fn fn;
    const char *doc;
} builtin;
typedef struct builtin_table {
    const builtin *at;
    u32 n;
} builtin_table;
constexpr u32 BUILTINS_PER_TABLE = 1'024;
[[nodiscard]] const builtin *builtin_get(u32 id); // nullptr when there is none
[[nodiscard]] u32 builtin_next(u32 id);            // iterates: start and end are UINT32_MAX

// Compiles a definition's body on demand (content/schema.c).
[[nodiscard]] status db_ensure(dnd_content *db, def_id id);
