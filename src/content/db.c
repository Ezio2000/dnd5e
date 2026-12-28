// Definition registry: declaration, lookup and linking.
#include "content/db.h"

#include "lang/compile.h"

static const struct {
    const char *keyword;
    usize size;
} KINDS[] = {
    [K_NONE] = {"", 1},
    [K_ABILITY] = {"ability", sizeof(ability_def)},
    [K_SKILL] = {"skill", sizeof(skill_def)},
    [K_DAMAGE] = {"damage_type", 1},
    [K_SCHOOL] = {"school", sizeof(school_def)},
    [K_CTYPE] = {"creature_type", 1},
    [K_LANGUAGE] = {"language", 1},
    [K_MASTERY] = {"mastery", sizeof(mastery_def)},
    [K_TERRAIN] = {"terrain", sizeof(terrain_def)},
    [K_TAG] = {"tag", 1},
    [K_RESOURCE] = {"resource", sizeof(resource_def)},
    [K_EFFECT] = {"effect", sizeof(effect_def)},
    [K_ACTION] = {"action", sizeof(action_def)},
    [K_ZONE] = {"zone", sizeof(zone_def)},
    [K_SPELL] = {"spell", sizeof(spell_def)},
    [K_ITEM] = {"item", sizeof(item_def)},
    [K_MONSTER] = {"monster", sizeof(monster_def)},
    [K_CLASS] = {"class", sizeof(class_def)},
    [K_SUBCLASS] = {"subclass", sizeof(subclass_def)},
    [K_SPECIES] = {"species", sizeof(species_def)},
    [K_BACKGROUND] = {"background", sizeof(background_def)},
    [K_TABLE] = {"table", sizeof(table_def)},
    [K_OPTION] = {"option", sizeof(option_def)},
    [K_FN] = {"fn", sizeof(fn_def)},
    [K_SERVICE] = {"service", sizeof(service_def)},
    [K_VEHICLE] = {"vehicle", sizeof(vehicle_def)},
    [K_BIOME] = {"biome", sizeof(biome_def)},
};
static_assert(countof(KINDS) == K_COUNT);

const char *kind_keyword(def_kind k) { return k < K_COUNT ? KINDS[k].keyword : "?"; }
usize kind_size(def_kind k) { return KINDS[k].size; }

static u64 symbol_key(def_kind kind, str_id id) { return (u64)kind << 32 | id; }

def_id db_lookup(const dnd_content *db, def_kind kind, str_id id)
{
    def_id found;
    return id != 0 && map64_get(&db->symbols, symbol_key(kind, id), &found) ? found : 0;
}

def_id db_find(const dnd_content *db, def_kind kind, const char *id)
{
    return db_lookup(db, kind, str_find(&db->strings, sv_from(id)));
}

status db_declare(dnd_content *db, def_kind kind, u8 cat, str_id id, def_id *out)
{
    const dnd_allocator *a = &db->alloc;
    *out = db->defs.len;
    defn d = {.kind = kind, .cat = cat, .id = id, .name = id};
    d.data = arena_alloc(&db->mem, kind_size(kind), alignof(max_align_t));
    if (d.data == nullptr)
        return DND_E_NOMEM;
    if (kind_is_enum(kind)) {
        const u32 index = db->by_kind[kind].len;
        if (index >= (kind == K_ABILITY ? MAX_ABILITIES : kind == K_SKILL ? MAX_SKILLS : 64))
            return DND_E_LIMIT;
        d.index = (u8)index;
        db->enum_def[kind][index] = *out;
    } else if (kind == K_EFFECT && cat == CAT_CONDITION) {
        if (db->n_conditions >= 64)
            return DND_E_LIMIT;
        d.index = (u8)db->n_conditions;
        db->conditions[db->n_conditions++] = *out;
    } else if (kind == K_OPTION) {
        d.index = (u8)db->n_options++;
    }
    TRY(vec_push(a, &db->defs, d));
    TRY(vec_push(a, &db->by_kind[kind], *out));
    return map64_put(a, &db->symbols, symbol_key(kind, id), *out);
}

u64 conditions_of(const dnd_content *db, def_id effect)
{
    const defn *d = db_def(db, effect);
    if (d->kind != K_EFFECT || d->data == nullptr)
        return 0;
    const u64 own = d->cat == CAT_CONDITION ? bit64(d->index) : 0;
    return own | ((const effect_def *)d->data)->conditions;
}

// What a `curse`, `contagion`, `poison` or `hazard` is counts as a tag of it.
bool db_has_tag(const dnd_content *db, def_id id, str_id tag)
{
    static const char *const categories[] = {
#define X(n, s) s,
        EFFECT_CAT_LIST(X)
#undef X
    };
    const defn *d = db_def(db, id);
    for (u32 i = 0; i < d->tags.n; i++)
        if (d->tags.p[i] == tag)
            return true;
    const defn *of = db_def(db, d->parent);
    if (d->kind == K_EFFECT && of->kind == K_ITEM && ((const item_def *)of->data)->effect == id)
        return db_has_tag(db, d->parent, tag); // the tags of an item hold for whoever wears it
    return d->kind == K_EFFECT && d->cat >= CAT_CURSE && sv_is(sv_from(db_str(db, tag)), categories[d->cat]);
}

i32 db_column(const dnd_content *db, def_id cls, str_id name, i32 level)
{
    const defn *d = db_def(db, cls);
    if (level < 1)
        return 0;
    const u32 row = umin((u32)level, 20) - 1;
    if (d->kind == K_SUBCLASS) {
        const subclass_def *s = d->data;
        for (u32 i = 0; i < s->columns.n; i++)
            if (s->columns.p[i].name == name)
                return s->columns.p[i].v[row];
        return db_column(db, s->cls, name, level);
    }
    if (d->kind == K_CLASS) {
        const class_def *k = d->data;
        for (u32 i = 0; i < k->columns.n; i++)
            if (k->columns.p[i].name == name)
                return k->columns.p[i].v[row];
    }
    return 0;
}

// --- first pass: find every definition, including nested ones, without compiling anything ----------------------------
static const struct {
    const char *word;
    def_kind kind;
    u8 cat;
} DEF_WORDS[] = {
    {"ability", K_ABILITY, 0}, {"skill", K_SKILL, 0}, {"damage_type", K_DAMAGE, 0},
    {"school", K_SCHOOL, 0}, {"creature_type", K_CTYPE, 0}, {"language", K_LANGUAGE, 0},
    {"mastery", K_MASTERY, 0}, {"terrain", K_TERRAIN, 0}, {"tag", K_TAG, 0},
    {"resource", K_RESOURCE, 0},
#define X(n, s) {s, K_EFFECT, CAT_##n},
    EFFECT_CAT_LIST(X)
#undef X
    {"action", K_ACTION, COST_ACTION}, {"bonus_action", K_ACTION, COST_BONUS},
    {"reaction", K_ACTION, COST_REACTION}, {"free_action", K_ACTION, COST_FREE},
    {"attack", K_ACTION, COST_ATTACK}, {"legendary_action", K_ACTION, COST_LEGENDARY},
    {"lair_action", K_ACTION, COST_LAIR},
    {"zone", K_ZONE, 0}, {"spell", K_SPELL, 0},
    {"item", K_ITEM, ITEM_GEAR}, {"weapon", K_ITEM, ITEM_WEAPON}, {"armor", K_ITEM, ITEM_ARMOR},
    {"shield", K_ITEM, ITEM_SHIELD}, {"tool", K_ITEM, ITEM_TOOL}, {"ammunition", K_ITEM, ITEM_AMMO},
    {"potion", K_ITEM, ITEM_POTION}, {"scroll", K_ITEM, ITEM_SCROLL}, {"ring", K_ITEM, ITEM_RING},
    {"rod", K_ITEM, ITEM_ROD}, {"staff", K_ITEM, ITEM_STAFF}, {"wand", K_ITEM, ITEM_WAND},
    {"wondrous", K_ITEM, ITEM_WONDROUS}, {"treasure", K_ITEM, ITEM_TREASURE},
    {"mount_gear", K_ITEM, ITEM_MOUNT_GEAR},
    {"monster", K_MONSTER, 0}, {"object", K_MONSTER, 1},
    {"class", K_CLASS, 0}, {"subclass", K_SUBCLASS, 0}, {"species", K_SPECIES, 0},
    {"background", K_BACKGROUND, 0}, {"table", K_TABLE, 0}, {"option", K_OPTION, 0},
    {"fn", K_FN, 0}, {"service", K_SERVICE, 0}, {"vehicle", K_VEHICLE, 0}, {"biome", K_BIOME, 0},
};

static i32 def_word(sv word)
{
    for (u32 i = 0; i < countof(DEF_WORDS); i++)
        if (sv_is(word, DEF_WORDS[i].word))
            return (i32)i;
    return -1;
}

// From just after the keyword: does `ID ["Name"] [(params)] [of/extends ID] {` follow?
// Consumes the tokens it inspects.
static bool scan_header(cc *c, bool nested, i32 word, sv *id, sv *name)
{
    if (c->tok.kind != TK_ID || c->tok.nl_before)
        return false;
    *id = cc_dotted(c);
    *name = SV("");
    if (DEF_WORDS[word].kind == K_FN)
        return cc_is(c, '(');
    if (c->tok.kind == TK_STR && !c->tok.nl_before) {
        *name = c->tok.text;
        cc_next(c);
    }
    if (!nested)
        return true;
    if (cc_is(c, '(')) {
        while (!cc_is(c, ')') && c->tok.kind != TK_EOF)
            cc_next(c);
        cc_next(c);
    }
    if (cc_accept_id(c, "extends"))
        (void)cc_dotted(c);
    return cc_is(c, '{') && !c->tok.nl_before;
}

status db_scan(dnd_content *db, u32 file)
{
    constexpr u32 MAX_NEST = 8;
    struct {
        def_id scope;
        i32 depth;
    } stack[MAX_NEST] = {};
    u32 top = 0;
    i32 depth = 0;
    cc c;
    cc_init(&c, db, file, 0, 1);
    c.in_code = true;
    if (c.tok.kind == TK_NL)
        cc_next(&c);
    bool at_start = true, override = false;
    while (c.tok.kind != TK_EOF && c.err == DND_OK) {
        if (cc_is(&c, '{')) {
            depth++;
            at_start = true;
            cc_next(&c);
            continue;
        }
        if (cc_is(&c, '}')) {
            depth--;
            while (top > 0 && stack[top].depth > depth)
                top--;
            at_start = true;
            cc_next(&c);
            continue;
        }
        if (cc_is(&c, ';')) {
            at_start = true;
            cc_next(&c);
            continue;
        }
        const bool starts = at_start || c.tok.nl_before;
        at_start = false;
        if (depth == 0 && starts)
            top = 0; // a patch without a body, `patch option x = 1`, leaves nothing behind
        if (!starts || c.tok.kind != TK_ID) {
            if (depth == 0 && starts)
                cc_error(&c, "expected a definition but found '%v'", c.tok.text);
            cc_next(&c);
            continue;
        }
        if (depth == 0 && (cc_is_id(&c, "patch") || cc_is_id(&c, "override"))) {
            const bool patch = cc_is_id(&c, "patch");
            cc_next(&c);
            const token kw = c.tok;
            const i32 w = def_word(kw.text);
            if (w < 0) {
                cc_error(&c, "unknown definition kind '%v'", kw.text);
                break;
            }
            if (patch) {
                cc_next(&c);
                const sv id = cc_dotted(&c);
                const def_id target =
                    db_lookup(db, DEF_WORDS[w].kind, str_find(&db->strings, id));
                if (target == 0) {
                    cc_error(&c, "cannot patch unknown %s '%v'", DEF_WORDS[w].word, id);
                    break;
                }
                const patch_ref p = {target, file, kw.pos, kw.line};
                TRY(vec_push(&db->alloc, &db->patches, p));
                stack[++top].scope = target;
                stack[top].depth = depth + 1;
                continue;
            }
            override = true;
            at_start = true;
            continue;
        }
        const token kw = c.tok;
        const i32 w = def_word(kw.text);
        cc_next(&c);
        if (w < 0) {
            if (depth == 0 && sv_is(kw.text, "pack")) { // metadata block: `pack id "Title" { }`
                while (!cc_is(&c, '{') && c.tok.kind != TK_EOF && !c.tok.nl_before)
                    cc_next(&c);
                if (cc_is(&c, '{'))
                    cc_skip_block(&c);
                at_start = true;
            } else if (depth == 0) {
                c.tok = kw;
                cc_error(&c, "unknown definition kind '%v'", kw.text);
            }
            continue;
        }
        sv id, name;
        const u32 save_pos = c.pos, save_line = c.line;
        const token save_tok = c.tok;
        if (!scan_header(&c, depth > 0, w, &id, &name)) {
            if (depth == 0) {
                cc_error(&c, "expected a name after '%v'", kw.text);
                break;
            }
            c.pos = save_pos; // an ordinary property such as `action dash`
            c.line = save_line;
            c.tok = save_tok;
            continue;
        }
        const def_id scope = top > 0 ? stack[top].scope : 0;
        str_id full;
        if (scope != 0) {
            const sv prefix = sv_from(db_id(db, scope));
            char buf[160];
            if (prefix.n + 1 + id.n > sizeof buf) {
                cc_error(&c, "name is too long");
                break;
            }
            memcpy(buf, prefix.p, prefix.n);
            buf[prefix.n] = '.';
            memcpy(buf + prefix.n + 1, id.p, id.n);
            full = cc_intern(&c, (sv){buf, prefix.n + 1 + id.n});
        } else {
            full = cc_intern(&c, id);
        }
        def_id def = db_lookup(db, DEF_WORDS[w].kind, full);
        if (def != 0 && !override) {
            c.tok = kw;
            cc_error(&c, "%s '%s' is already defined (use `patch` or `override`)",
                     DEF_WORDS[w].word, db_str(db, full));
            break;
        }
        if (def == 0) {
            const status st = db_declare(db, DEF_WORDS[w].kind, DEF_WORDS[w].cat, full, &def);
            if (st == DND_E_LIMIT)
                cc_error(&c, "too many %s definitions", DEF_WORDS[w].word);
            else
                TRY(st);
        }
        override = false;
        defn *d = &db->defs.data[def];
        d->cat = DEF_WORDS[w].cat;
        d->parent = scope;
        d->file = file;
        d->pos = kw.pos;
        d->line = kw.line;
        if (name.n > 0)
            d->name = cc_intern(&c, name);
        if (top + 1 >= MAX_NEST) {
            cc_error(&c, "definitions are nested too deeply");
            break;
        }
        if (DEF_WORDS[w].kind == K_FN) { // `fn f(..) = expression` may continue on further lines
            i32 parens = 0;
            while (c.tok.kind != TK_EOF && !cc_is(&c, '{')) {
                parens += cc_is(&c, '(') || cc_is(&c, '[');
                parens -= cc_is(&c, ')') || cc_is(&c, ']');
                const bool open = parens > 0 || (c.tok.kind == TK_OP && !cc_is(&c, ')') && !cc_is(&c, ']'));
                cc_next(&c);
                if (!open && c.tok.nl_before && c.tok.kind != TK_OP)
                    break;
            }
        }
        // The scope starts at the next '{'; body-less definitions never open it.
        while (!cc_is(&c, '{') && !c.tok.nl_before && c.tok.kind != TK_EOF)
            cc_next(&c);
        if (cc_is(&c, '{') && !c.tok.nl_before) {
            stack[++top].scope = def;
            stack[top].depth = depth + 1;
        }
        at_start = true;
    }
    if (c.err == DND_OK && depth != 0)
        cc_error(&c, "unbalanced braces");
    const status st = c.err;
    cc_free(&c);
    return st == DND_E_PARSE ? DND_OK : st; // diagnostics are reported at link time
}

// --- linking ---------------------------------------------------------------------------------------------------------
static status link_error(dnd_content *db, const char *what, const char *id)
{
    char buf[200];
    u32 n = 0;
    for (const char *s = what; *s != '\0' && n < 150; s++)
        buf[n++] = *s;
    for (const char *s = id; *s != '\0' && n < sizeof buf; s++)
        buf[n++] = *s;
    diagnostic d = {};
    TRY(str_intern(&db->alloc, &db->strings, (sv){buf, n}, &d.message));
    db->errors++;
    return vec_push(&db->alloc, &db->diags, d);
}

static void close_conditions(dnd_content *db)
{
    // Paralyzed implies Incapacitated, Unconscious implies Prone, and so on, transitively.
    for (bool changed = true; changed;) {
        changed = false;
        for (u32 i = 0; i < db->by_kind[K_EFFECT].len; i++) {
            effect_def *e = db->defs.data[db->by_kind[K_EFFECT].data[i]].data;
            u64 all = e->conditions;
            FOR_BITS(k, e->conditions)
                all |= db_effect(db, db->conditions[k])->conditions;
            changed |= all != e->conditions;
            e->conditions = all;
        }
    }
}

// Lets queries skip effects that have no say in the statistic they ask for.
static void index_stats(dnd_content *db)
{
    static_assert(ST_COUNT <= 128 && WPB_COUNT <= 32);
    for (u32 pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < db->by_kind[K_EFFECT].len; i++) {
            effect_def *d = db->defs.data[db->by_kind[K_EFFECT].data[i]].data;
            for (u32 k = 0; k < d->mods.n && pass == 0; k++)
                d->stats.w[d->mods.p[k].stat / 64] |= bit64(d->mods.p[k].stat % 64);
            if (pass == 1)
                FOR_BITS(k, d->conditions)
                    flags_merge(&d->stats, db_effect(db, db->conditions[k])->stats);
        }
    static const char *const names[] = {
#define X(n, s) s,
        WPROP_LIST(X)
#undef X
    };
    for (u32 k = 0; k < WPB_COUNT; k++)
        db->wprop_name[k] = str_find(&db->strings, sv_from(names[k]));
}

// Whether anything can come into contact with something by that name: rain and wind, a type of damage, what some area is
// made of, or a tag that scripts strike the ground with.
static bool is_element(const dnd_content *db, str_id what)
{
    if (sv_is(sv_from(db_str(db, what)), "water") || sv_is(sv_from(db_str(db, what)), "wind") ||
        db_lookup(db, K_DAMAGE, what) != 0 || db_lookup(db, K_TAG, what) != 0)
        return true;
    for (u32 i = 0; i < db->by_kind[K_ZONE].len; i++)
        if (db_zone(db, db->by_kind[K_ZONE].data[i])->element == what)
            return true;
    return false;
}

static status link_surfaces(dnd_content *db)
{
    for (u32 i = 0; i < db->by_kind[K_ZONE].len; i++) {
        const zone_def *z = db_zone(db, db->by_kind[K_ZONE].data[i]);
        db->reactive |= z->reactions.n > 0;
        for (u32 k = 0; k < z->reactions.n; k++)
            if (!is_element(db, z->reactions.p[k].element))
                TRY(link_error(db, "an area reacts to something that doesn't exist: ",
                               db_str(db, z->reactions.p[k].element)));
    }
    for (u32 i = 0; i < db->by_kind[K_TERRAIN].len; i++) {
        const def_id lies = DB_GET(db, terrain, db->by_kind[K_TERRAIN].data[i])->surface;
        if (lies != 0 && !db_zone(db, lies)->surface)
            TRY(link_error(db, "this can't lie on the ground, it isn't a surface: ", db_id(db, lies)));
    }
    return DND_OK;
}

status db_link(dnd_content *db)
{
    if (db->linked)
        return DND_E_STATE;
    for (def_id i = 1; i < db->defs.len; i++) {
        const status st = db_ensure(db, i);
        if (st == DND_E_NOMEM)
            return st;
    }
    close_conditions(db);
    index_stats(db);
    for (u32 i = 0; i < db->by_kind[K_ACTION].len; i++) {
        const def_id id = db->by_kind[K_ACTION].data[i];
        if (db_action(db, id)->flags & AF_UNIVERSAL)
            TRY(vec_push(&db->alloc, &db->universal, id));
    }
    for (u32 i = 0; i < db->by_kind[K_EFFECT].len; i++)
        if (db_effect(db, db->by_kind[K_EFFECT].data[i])->innate)
            TRY(vec_push(&db->alloc, &db->innate, db->by_kind[K_EFFECT].data[i]));
    if (db->oom)
        return DND_E_NOMEM;
    if (db->errors > 0)
        return DND_E_LINK; // missing definitions would only be consequences
    TRY(link_surfaces(db));
#define X(kind, id)                                                                                \
    db->wk.id = db_find(db, K_##kind, #id);                                                        \
    if (db->wk.id == 0)                                                                            \
        TRY(link_error(db, "the rules kernel needs a definition for ", #id));
    WELL_KNOWN_LIST(X)
#undef X
    if (db->by_kind[K_ABILITY].len < 6)
        TRY(link_error(db, "at least six abilities must be defined", ""));
    db->fingerprint = 0;
    for (u32 i = 0; i < db->files.len; i++)
        db->fingerprint = hash_mix(db->fingerprint, hash_bytes(db->files.data[i].text,
                                                               db->files.data[i].len));
    if (db->errors > 0)
        return DND_E_LINK;
    db->linked = true;
    return DND_OK;
}
