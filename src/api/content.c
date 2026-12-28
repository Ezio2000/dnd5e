// Public API: building the content database.
#include "content/db.h"
#include "lang/compile.h"

const char *dnd_status_name(dnd_status s)
{
    switch (s) {
#define X(name, value, text)                                                                       \
    case value: return text;
        DND_STATUS_LIST(X)
#undef X
    default: return "unknown";
    }
}

const char *dnd_version(void)
{
    return STR(DND_VERSION_MAJOR) "." STR(DND_VERSION_MINOR) "." STR(DND_VERSION_PATCH);
}

extern const dnd_allocator *dnd_platform_allocator(void); // platform/*.c

dnd_status dnd_content_create(const dnd_allocator *alloc, dnd_content **out)
{
    *out = nullptr;
    if (alloc == nullptr)
        alloc = dnd_platform_allocator();
    if (alloc == nullptr)
        return DND_E_ARG;
    dnd_content *db = mem_alloc_zero(alloc, sizeof *db);
    if (db == nullptr)
        return DND_E_NOMEM;
    db->alloc = *alloc;
    arena_init(&db->mem, &db->alloc);
    *out = db;
    TRY(vec_push(&db->alloc, &db->defs, (defn){})); // definition 0 means "none"
    db->defs.data[0].data = arena_alloc(&db->mem, 4'096, alignof(max_align_t));
    if (db->defs.data[0].data == nullptr)
        return DND_E_NOMEM;
    // Script functions are found through the symbol table, in a namespace of their own.
    for (u32 i = builtin_next(UINT32_MAX); i != UINT32_MAX; i = builtin_next(i)) {
        str_id id;
        TRY(str_intern(&db->alloc, &db->strings, sv_from(builtin_get(i)->name), &id));
        TRY(map64_put(&db->alloc, &db->symbols, (u64)0xFF << 32 | id, i));
    }
    str_id ignored;
    return str_intern(&db->alloc, &db->strings, SV("subclass"), &ignored);
}

void dnd_content_destroy(dnd_content *db)
{
    if (db == nullptr)
        return;
    const dnd_allocator a = db->alloc;
    arena_free(&db->mem);
    strpool_free(&a, &db->strings);
    vec_free(&a, &db->defs);
    vec_free(&a, &db->files);
    vec_free(&a, &db->patches);
    vec_free(&a, &db->diags);
    vec_free(&a, &db->code);
    vec_free(&a, &db->code_line);
    vec_free(&a, &db->host_fns);
    map64_free(&a, &db->symbols);
    for (u32 k = 0; k < K_COUNT; k++)
        vec_free(&a, &db->by_kind[k]);
    vec_free(&a, &db->universal);
    vec_free(&a, &db->innate);
    mem_free(&a, db, sizeof *db);
}

dnd_status dnd_content_add(dnd_content *db, const char *name, const char *text, size_t len)
{
    if (db == nullptr || text == nullptr || len > UINT32_MAX || db->files.len >= 4'000)
        return DND_E_ARG;
    if (db->linked)
        return DND_E_STATE;
    source_file f = {.text = text, .len = (u32)len};
    TRY(str_intern(&db->alloc, &db->strings, sv_from(name), &f.name));
    TRY(vec_push(&db->alloc, &db->files, f));
    return db_scan(db, db->files.len - 1);
}

dnd_status dnd_content_add_function(dnd_content *db, const char *name, const char *sig_text,
                                    dnd_host_fn fn, void *user)
{
    signature sig;
    if (db == nullptr || fn == nullptr || db->linked || !sig_parse(sig_text, &sig))
        return DND_E_ARG;
    host_fn h = {.fn = fn, .user = user};
    TRY(str_intern(&db->alloc, &db->strings, sv_from(name), &h.name));
    TRY(str_intern(&db->alloc, &db->strings, sv_from(sig_text), &h.sig));
    return vec_push(&db->alloc, &db->host_fns, h);
}

dnd_status dnd_content_link(dnd_content *db) { return db == nullptr ? DND_E_ARG : db_link(db); }

uint32_t dnd_content_diagnostic_count(const dnd_content *db) { return db->diags.len; }

dnd_diagnostic dnd_content_diagnostic(const dnd_content *db, uint32_t i)
{
    if (i >= db->diags.len)
        return (dnd_diagnostic){.file = "", .message = ""};
    const diagnostic *d = &db->diags.data[i];
    return (dnd_diagnostic){.file = db_str(db, d->file), .line = d->line, .column = d->col,
                            .warning = d->warning, .message = db_str(db, d->message)};
}

static def_kind kind_of(const char *word)
{
    for (u32 k = 1; k < K_COUNT; k++)
        if (sv_is(sv_from(word), kind_keyword((def_kind)k)))
            return (def_kind)k;
    return K_NONE;
}

dnd_def dnd_content_find(const dnd_content *db, const char *kind, const char *id)
{
    const def_kind k = kind_of(kind);
    return k == K_NONE ? 0 : db_find(db, k, id);
}
uint32_t dnd_content_count(const dnd_content *db, const char *kind) { return db->by_kind[kind_of(kind)].len; }
dnd_def dnd_content_at(const dnd_content *db, const char *kind, uint32_t i)
{
    const def_kind k = kind_of(kind);
    return i < db->by_kind[k].len ? db->by_kind[k].data[i] : 0;
}
const char *dnd_def_id(const dnd_content *db, dnd_def d) { return db_id(db, d); }
const char *dnd_def_name(const dnd_content *db, dnd_def d) { return db_name(db, d); }
const char *dnd_def_kind(const dnd_content *db, dnd_def d) { return kind_keyword(db_def(db, d)->kind); }
const char *dnd_def_text(const dnd_content *db, dnd_def d) { return db_str(db, db_def(db, d)->text); }
dnd_def dnd_condition_def(const dnd_content *db, uint32_t i) { return i < 64 ? db->conditions[i] : 0; }
