// Second pass: compiles definition bodies. This file has the driver and the shared pieces.
#include "content/schema.h"

void *slice_grow_(cc *c, const void *p, u32 n, usize size, usize align, const void *item)
{
    u8 *grown = arena_alloc(&c->db->mem, size * (n + 1), align);
    if (grown == nullptr) {
        c->err = DND_E_NOMEM;
        return nullptr;
    }
    if (n > 0)
        copy_bytes(grown, p, size * n);
    memcpy(grown + size * n, item, size);
    return grown;
}

i32 word_index(sv word, const char *const *names, u32 n)
{
    for (u32 i = 0; i < n; i++)
        if (sv_is(word, names[i]))
            return (i32)i;
    return -1;
}

void parse_body(cc *c, prop_fn prop, void *data)
{
    cc_expect(c, '{');
    while (c->tok.kind == TK_NL || cc_is(c, ';'))
        cc_next(c);
    while (!cc_is(c, '}') && c->tok.kind != TK_EOF) {
        const token start = c->tok;
        const sv key = cc_ident(c);
        if (c->err == DND_OK && !common_prop(c, key) && !prop(c, key, data)) {
            c->tok = start; // that is where the message points to
            cc_error(c, "unknown property '%v'", key);
        }
        cc_end_prop(c);
    }
    cc_expect(c, '}');
}

bool common_prop(cc *c, sv key)
{
    defn *d = &c->db->defs.data[c->scope];
    if (sv_is(key, "tags")) {
        const bool list = cc_accept(c, '[');
        do {
            const str_id tag = cc_ident_id(c);
            slice_push(c, &c->db->defs.data[c->scope].tags, &tag);
            (void)cc_accept(c, ',');
        } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
        if (list)
            cc_expect(c, ']');
        return true;
    }
    if (sv_is(key, "text")) {
        d->text = cc_string(c);
        return true;
    }
    if (sv_is(key, "source")) {
        d->source = cc_string(c);
        return true;
    }
    if (sv_is(key, "narrative")) { // the engine announces the effect, the GM adjudicates it
        d->flags |= DEFF_NARRATIVE;
        if (c->tok.kind == TK_STR)
            c->db->defs.data[c->scope].text = cc_string(c);
        return true;
    }
    return false;
}

bool nested_prop(cc *c, sv key)
{
    static const char *const effects[] = {
#define X(n, s) s,
        EFFECT_CAT_LIST(X)
#undef X
    };
    const def_kind kind = sv_is(key, "zone")                                  ? K_ZONE
                          : sv_is(key, "table")                               ? K_TABLE
                          : word_index(key, effects, countof(effects)) >= 0 ? K_EFFECT
                                                                              : K_NONE;
    if (kind == K_NONE)
        return false;
    (void)parse_def_or_ref(c, kind, nullptr);
    return true;
}

def_id implicit_def(cc *c, def_kind kind, u8 cat, const char *suffix)
{
    dnd_content *db = c->db;
    const sv prefix = sv_from(db_id(db, c->scope)), tail = sv_from(suffix);
    char buf[160];
    if (prefix.n + 1 + tail.n > sizeof buf) {
        cc_error(c, "name is too long");
        return 0;
    }
    memcpy(buf, prefix.p, prefix.n);
    buf[prefix.n] = '.';
    memcpy(buf + prefix.n + 1, tail.p, tail.n);
    const str_id id = cc_intern(c, (sv){buf, prefix.n + 1 + tail.n});
    def_id made = db_lookup(db, kind, id);
    if (made != 0)
        return made;
    const status st = db_declare(db, kind, cat, id, &made);
    if (st != DND_OK) {
        c->err = st;
        return 0;
    }
    defn *d = &db->defs.data[made];
    const defn *owner = &db->defs.data[c->scope];
    d->name = owner->name;
    d->parent = c->scope;
    d->flags = DEFF_COMPILED;
    d->file = owner->file;
    d->pos = owner->pos;
    d->line = owner->line;
    if (kind == K_EFFECT)
        ((effect_def *)d->data)->cat = (effect_cat)cat;
    return made;
}

def_id parse_def_or_ref(cc *c, def_kind kind, i32 args[4])
{
    const sv name = cc_dotted(c);
    if (c->tok.kind == TK_STR)
        cc_next(c);
    if (args == nullptr && cc_accept(c, '(')) { // parameter names of a nested definition
        while (!cc_is(c, ')') && c->tok.kind != TK_EOF)
            cc_next(c);
        cc_expect(c, ')');
    }
    if (cc_accept(c, '(')) {
        for (u32 i = 0; !cc_is(c, ')') && c->tok.kind != TK_EOF; i++) {
            if (i == 4) {
                cc_error(c, "too many arguments");
                break;
            }
            // Arguments are numbers or names from the enum registries.
            if (c->tok.kind == TK_ID) {
                def_id d = 0;
                static const def_kind tried[] = {K_DAMAGE, K_ABILITY, K_SKILL, K_CTYPE};
                for (u32 k = 0; k < countof(tried) && d == 0; k++)
                    d = cc_resolve(c, tried[k], c->tok.text);
                if (d == 0)
                    cc_error(c, "unknown argument '%v'", c->tok.text);
                args[i] = db_index(c->db, d);
                cc_next(c);
            } else {
                args[i] = cc_int(c);
            }
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ')');
    }
    if (cc_accept_id(c, "extends"))
        (void)cc_dotted(c);
    const def_id id = cc_resolve(c, kind, name);
    if (id == 0)
        cc_error(c, "unknown %s '%v'", kind_keyword(kind), name);
    if (cc_is(c, '{')) { // nested definition: compiled on its own, here we only link it
        cc_skip_block(c);
    }
    return id;
}

// --- small kinds -----------------------------------------------------------------------------------------------------
bool resource_prop(cc *c, sv key, void *data)
{
    resource_def *r = data;
    const u32 cx = CX_EFF;
    if (sv_is(key, "max")) {
        r->max = cc_num(c, cx);
    } else if (sv_is(key, "short")) {
        if (cc_accept_id(c, "all"))
            r->short_all = true;
        else
            r->short_regain = cc_num(c, cx);
    } else if (sv_is(key, "long")) {
        if (!cc_accept_id(c, "all"))
            r->long_regain = cc_num(c, cx);
    } else if (sv_is(key, "dawn")) {
        r->dawn = true;
    } else {
        return false;
    }
    return true;
}

bool terrain_prop(cc *c, sv key, void *data)
{
    terrain_def *t = data;
    static const char *const covers[] = {"none", "half", "three_quarters", "total"};
    if (sv_is(key, "blocks_move"))
        t->blocks_move = true;
    else if (sv_is(key, "blocks_sight"))
        t->blocks_sight = true;
    else if (sv_is(key, "difficult"))
        t->difficult = true;
    else if (sv_is(key, "liquid"))
        t->liquid = true;
    else if (sv_is(key, "deep"))
        t->liquid = t->deep = true;
    else if (sv_is(key, "climb"))
        t->climb = true;
    else if (sv_is(key, "ice"))
        t->ice = true;
    else if (sv_is(key, "earth"))
        t->earth = true;
    else if (sv_is(key, "smooth"))
        t->smooth = true;
    else if (sv_is(key, "obscured"))
        t->obscured = cc_accept_id(c, "heavy") ? 2 : (cc_accept_id(c, "light"), 1);
    else if (sv_is(key, "cover")) {
        const i32 i = word_index(cc_ident(c), covers, countof(covers));
        if (i < 0)
            cc_error(c, "unknown cover '%v'", c->prev.text);
        t->cover = (u8)imax(i, 0);
    } else if (sv_is(key, "breaks")) { // breaks OBJECT TERRAIN: what is struck, and what is left of it
        t->breaks = cc_ref(c, K_MONSTER);
        t->leaves = (u8)cc_enum(c, K_TERRAIN);
    } else if (sv_is(key, "surface")) { // surface ZONE: what lies there by nature and reacts as such
        t->surface = cc_ref(c, K_ZONE);
    } else if (sv_is(key, "bottomless"))
        t->bottomless = true;
    else
        return false;
    return true;
}

bool table_prop(cc *c, sv key, void *data)
{
    table_def *t = data;
    if (sv_is(key, "dice")) {
        t->dice = c->tok.value;
        if (c->tok.kind != TK_DICE)
            cc_error(c, "expected dice such as 1d100");
        cc_next(c);
        return true;
    }
    if (!sv_is(key, "row"))
        return false;
    // row 1..10 "text" [item@x | monster@x] [* 2d6] [{ script }]
    table_row row = {};
    row.lo = row.hi = cc_int(c);
    if (cc_accept(c, OP2('.', '.')))
        row.hi = cc_int(c);
    if (c->tok.kind == TK_STR)
        row.text = cc_string(c);
    if (c->tok.kind == TK_ID) {
        const sv kind = cc_ident(c);
        cc_expect(c, '@');
        for (u32 k = 1; k < K_COUNT; k++)
            if (sv_is(kind, kind_keyword((def_kind)k)))
                row.ref = cc_ref(c, (def_kind)k);
        if (row.ref == 0)
            cc_error(c, "unknown reference");
    }
    if (cc_accept(c, '*')) {
        row.qty = c->tok.kind == TK_DICE ? c->tok.value : dice_make(0, 0, (i32)c->tok.value);
        cc_next(c);
    }
    if (cc_is(c, '{'))
        row.code = cc_block_code(c, CX_USE);
    slice_push(c, &t->rows, &row);
    return true;
}

bool biome_prop(cc *c, sv key, void *data)
{
    biome_def *b = data;
    static const char *const paces[] = {"slow", "normal", "fast"};
    if (sv_is(key, "pace"))
        b->pace = (u8)imax(word_index(cc_ident(c), paces, countof(paces)), 0);
    else if (sv_is(key, "distance")) {
        b->distance = c->tok.value;
        cc_next(c);
    } else if (sv_is(key, "forage"))
        b->forage_dc = (u8)cc_range(c, 0, UINT8_MAX);
    else if (sv_is(key, "navigate"))
        b->navigate_dc = (u8)cc_range(c, 0, UINT8_MAX);
    else if (sv_is(key, "search"))
        b->search_dc = (u8)cc_range(c, 0, UINT8_MAX);
    else
        return false;
    return true;
}

bool vehicle_prop(cc *c, sv key, void *data)
{
    vehicle_def *v = data;
    if (sv_is(key, "cost"))
        v->cost_cp = cc_int(c);
    else if (sv_is(key, "speed10"))
        v->speed10 = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else if (sv_is(key, "crew"))
        v->crew = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else if (sv_is(key, "passengers"))
        v->passengers = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else if (sv_is(key, "cargo"))
        v->cargo = cc_int(c);
    else if (sv_is(key, "ac"))
        v->ac = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else if (sv_is(key, "hp"))
        v->hp = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else if (sv_is(key, "threshold"))
        v->threshold = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else
        return false;
    return true;
}

static bool skill_prop(cc *c, sv key, void *data)
{
    if (!sv_is(key, "ability"))
        return false;
    ((skill_def *)data)->ability = (u8)cc_enum(c, K_ABILITY);
    return true;
}

static bool mastery_prop(cc *c, sv key, void *data)
{
    mastery_def *m = data;
    if (m->effect == 0) {
        m->effect = implicit_def(c, K_EFFECT, CAT_FEATURE, "effect");
        if (m->effect == 0)
            return true;
    }
    return effect_prop(c, key, c->db->defs.data[m->effect].data);
}

static bool no_props(cc *, sv, void *) { return false; }

// --- driver ----------------------------------------------------------------------------------------------------------
static void parse_scoped(cc *c, def_id id, prop_fn prop, void *data)
{
    // Scripts see the variables of the nearest enclosing effect or zone.
    const dnd_content *db = c->db;
    for (def_id s = id; s != 0; s = db_def(db, s)->parent) {
        const defn *d = db_def(db, s);
        if (d->kind == K_EFFECT) {
            const effect_def *e = d->data;
            c->vars = e->vars;
            c->n_vars = EFFECT_VARS; // unused slots have name 0 and never match
            break;
        }
        if (d->kind == K_ZONE) {
            const zone_def *z = d->data;
            c->vars = z->vars;
            c->n_vars = EFFECT_VARS;
            break;
        }
        if (d->kind == K_ITEM && s != id && ((const item_def *)d->data)->effect != 0) { // `vars` of an item
            const effect_def *e = db_effect(db, ((const item_def *)d->data)->effect);
            c->vars = e->vars;
            c->n_vars = EFFECT_VARS;
            break;
        }
    }
    if (cc_is(c, '{'))
        parse_body(c, prop, data);
}

// What an item does to its owner needs a place to work from: in the hand, on the finger, or simply in the bag.
static void default_slot(item_def *d)
{
    if (d->slot != SLOT_NONE || d->effect == 0 || d->cat == ITEM_AMMO) // ammunition works where it hits
        return;
    switch (d->cat) {
    case ITEM_WEAPON:
    case ITEM_ROD:
    case ITEM_STAFF:
    case ITEM_WAND: d->slot = SLOT_MAIN; break;
    case ITEM_ARMOR: d->slot = SLOT_ARMOR; break;
    case ITEM_SHIELD: d->slot = SLOT_OFF; break;
    case ITEM_RING: d->slot = SLOT_RING; break;
    default: d->slot = SLOT_CARRIED; break;
    }
}

static void compile_def(cc *c, def_id id, bool is_patch)
{
    dnd_content *db = c->db;
    const def_kind kind = db->defs.data[id].kind;
    const u8 cat = db->defs.data[id].cat;
    void *data = db->defs.data[id].data;
    c->scope = id;
    cc_next(c); // keyword
    (void)cc_dotted(c);
    if (kind == K_FN) {
        c->scope = db->defs.data[id].parent;
        cc_fn_code(c, data);
        return;
    }
    if (c->tok.kind == TK_STR)
        cc_next(c);
    effect_def *effect = kind == K_EFFECT ? data : nullptr;
    if (cc_accept(c, '(')) { // effect parameters: trait regeneration(amount)
        while (!cc_is(c, ')') && c->tok.kind != TK_EOF) {
            const str_id name = cc_ident_id(c);
            if (effect == nullptr || effect->n_vars == EFFECT_VARS) {
                cc_error(c, "too many parameters");
                break;
            }
            effect->vars[effect->n_vars++] = (var_decl){.name = name, .type = cc_var_type(c)};
            effect->n_params++;
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ')');
    }
    if (cc_accept_id(c, "extends")) {
        const def_id base = cc_ref(c, kind);
        if (base != 0 && db_ensure(db, base) == DND_OK)
            memcpy(data, db->defs.data[base].data, kind_size(kind));
        db->defs.data[id].extends = base;
    } else if (kind == K_SUBCLASS && cc_accept_id(c, "of")) {
        ((subclass_def *)data)->cls = cc_ref(c, K_CLASS);
    } else if (!is_patch) {
        switch (kind) {
        case K_ACTION: action_defaults(data, (enum cost_kind)cat); break;
        case K_SPELL: action_defaults(&((spell_def *)data)->act, COST_ACTION); break;
        case K_ITEM: {
            item_def *it = data;
            it->cost_cp = -1;
            it->dex_cap = 127;
            it->bundle = 1;
            break;
        }
        case K_MONSTER: {
            monster_def *m = data;
            memset(m->save, INT8_MIN, sizeof m->save);
            memset(m->ability, 10, sizeof m->ability);
            m->size = SZ_MEDIUM;
            m->hp_fixed.k = NUM_ABSENT;
            m->is_object = cat != 0;
            break;
        }
        case K_TERRAIN: ((terrain_def *)data)->light = -1; break;
        case K_RESOURCE:
            ((resource_def *)data)->short_regain.k = NUM_ABSENT;
            ((resource_def *)data)->long_regain.k = NUM_ABSENT;
            break;
        default: break;
        }
    }
    if (kind == K_ITEM)
        ((item_def *)data)->cat = (enum item_cat)cat;
    if (effect != nullptr) {
        effect->cat = (effect_cat)cat;
        effect->cond_index = db->defs.data[id].index;
        if (effect->cat == CAT_CONDITION)
            effect->conditions |= bit64(effect->cond_index);
    }
    if (kind == K_ABILITY)
        ((ability_def *)data)->index = db->defs.data[id].index;

    static const prop_fn props[K_COUNT] = {
        [K_ABILITY] = no_props, [K_SKILL] = skill_prop, [K_DAMAGE] = no_props,
        [K_SCHOOL] = no_props, [K_CTYPE] = no_props, [K_LANGUAGE] = no_props,
        [K_MASTERY] = mastery_prop, [K_TERRAIN] = terrain_prop, [K_TAG] = no_props,
        [K_RESOURCE] = resource_prop, [K_EFFECT] = effect_prop, [K_ACTION] = action_prop,
        [K_ZONE] = zone_prop, [K_SPELL] = spell_prop, [K_ITEM] = item_prop,
        [K_MONSTER] = monster_prop, [K_CLASS] = class_prop, [K_SUBCLASS] = subclass_prop,
        [K_SPECIES] = species_prop, [K_BACKGROUND] = background_prop, [K_TABLE] = table_prop,
        [K_VEHICLE] = vehicle_prop, [K_BIOME] = biome_prop,
    };
    if (kind == K_OPTION) { // option name = 5
        cc_expect(c, '=');
        ((option_def *)data)->value = cc_accept_id(c, "true")    ? 1
                                      : cc_accept_id(c, "false") ? 0
                                                                 : cc_int(c);
        ((option_def *)data)->index = db->defs.data[id].index;
        return;
    }
    if (kind == K_SERVICE) { // service messenger "Messenger" 2 cp per mile
        service_def *s = data;
        s->cost_cp = cc_int(c);
        if (cc_accept_id(c, "per"))
            s->unit = cc_ident_id(c);
        return;
    }
    c->ends = false;
    parse_scoped(c, id, props[kind], data);
    if (kind == K_ITEM) {
        default_slot(data);
        item_def *it = data;
        if (db->defs.data[id].tags.n > 0 && it->effect == 0 && it->rarity != RARITY_NONE && it->slot != SLOT_NONE) {
            const def_id saved = c->scope; // tags alone make a difference to the wearer, too
            c->scope = id;
            it->effect = implicit_def(c, K_EFFECT, CAT_EFFECT, "magic");
            c->scope = saved;
            if (it->effect != 0)
                ((effect_def *)db->defs.data[it->effect].data)->magical = true;
        }
    }
    if (effect != nullptr)
        effect->fleeting |= c->ends;
}

status db_ensure(dnd_content *db, def_id id)
{
    if (db->defs.data[id].flags & (DEFF_COMPILED | DEFF_BUSY))
        return DND_OK;
    db->defs.data[id].flags |= DEFF_BUSY;
    if (db->defs.data[id].parent != 0)
        TRY(db_ensure(db, db->defs.data[id].parent));
    status st;
    {
        const defn d = db->defs.data[id];
        cc c;
        cc_init(&c, db, d.file, d.pos, d.line);
        compile_def(&c, id, false);
        st = c.err;
        db->oom |= st == DND_E_NOMEM;
        cc_free(&c);
    }
    for (u32 i = 0; i < db->patches.len && st == DND_OK; i++) {
        const patch_ref p = db->patches.data[i];
        if (p.target != id)
            continue;
        cc c;
        cc_init(&c, db, p.file, p.pos, p.line);
        compile_def(&c, id, true);
        st = c.err;
        db->oom |= st == DND_E_NOMEM;
        cc_free(&c);
    }
    defn *d = &db->defs.data[id];
    d->flags = (u8)((d->flags & ~DEFF_BUSY) | DEFF_COMPILED);
    return st;
}
