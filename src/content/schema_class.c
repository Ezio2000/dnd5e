// Character options: classes, subclasses, species and backgrounds.
#include "content/schema.h"

// level 3 [feature_a feature_b]
static void parse_level(cc *c, level_features *out)
{
    level_feature f = {.level = (u8)cc_range(c, 0, UINT8_MAX)};
    cc_expect(c, '[');
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        f.feature = cc_ref(c, K_EFFECT);
        slice_push(c, out, &f);
        (void)cc_accept(c, ',');
    }
    cc_expect(c, ']');
}

// column rages [2 2 3 ...]: 20 values; a shorter list repeats its last entry
static void parse_column(cc *c, columns *out)
{
    column k = {.name = cc_ident_id(c)};
    cc_expect(c, '[');
    u32 n = 0;
    while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
        if (n == countof(k.v)) {
            cc_error(c, "a column has at most 20 values");
            return;
        }
        k.v[n++] = (i16)cc_range(c, INT16_MIN, INT16_MAX);
        (void)cc_accept(c, ',');
    }
    cc_expect(c, ']');
    for (u32 i = n; i < countof(k.v); i++)
        k.v[i] = n > 0 ? k.v[n - 1] : 0;
    slice_push(c, out, &k);
}

static void parse_caster(cc *c, caster_spec *s)
{
    // caster full wis list cleric cantrips COL prepared COL change long_rest|level [one]
    static const char *const kinds[] = {"none", "full", "half", "pact", "third"};
    s->kind = (enum caster_kind)imax(word_index(cc_ident(c), kinds, countof(kinds)), 0);
    if (s->kind == CASTER_NONE)
        cc_error(c, "unknown caster kind '%v'", c->prev.text);
    s->ability = (u8)cc_enum(c, K_ABILITY);
    s->cantrip_when = RENEW_LEVEL;
    s->list = db_def(c->db, c->scope)->kind == K_CLASS ? c->scope : 0;
    while (!cc_at_end(c)) {
        const sv w = cc_ident(c);
        if (sv_is(w, "list"))
            s->list = cc_ref(c, K_CLASS);
        else if (sv_is(w, "cantrips"))
            s->cantrips = cc_ident_id(c);
        else if (sv_is(w, "prepared"))
            s->prepared = cc_ident_id(c);
        else if (sv_is(w, "change")) {
            s->prepare_when = cc_accept_id(c, "level") ? RENEW_LEVEL
                                                       : (cc_accept_id(c, "long_rest"), RENEW_LONG_REST);
            s->prepare_one = cc_accept_id(c, "one");
        } else if (sv_is(w, "cantrip_change")) {
            s->cantrip_when = cc_accept_id(c, "long_rest") ? RENEW_LONG_REST
                                                           : (cc_accept_id(c, "level"), RENEW_LEVEL);
        } else if (sv_is(w, "spellbook"))
            s->spellbook = s->ritual_book = true;
        else if (sv_is(w, "focus")) {
            static const char *const foci[] = {"arcane", "druidic", "holy", "instrument"};
            while (c->tok.kind == TK_ID) {
                const i32 f = word_index(c->tok.text, foci, countof(foci));
                if (f < 0)
                    break;
                s->focus |= (u8)(1u << f);
                cc_next(c);
            }
        } else
            cc_error(c, "unknown caster option '%v'", w);
    }
}

typedef struct equip_ctx {
    equip_option option;
} equip_ctx;

static bool equip_prop(cc *c, sv key, void *data)
{
    equip_option *e = &((equip_ctx *)data)->option;
    if (sv_is(key, "gp")) {
        e->cp = cc_range(c, 0, 1'000'000) * 100;
    } else if (sv_is(key, "items")) {
        parse_item_refs(c, &e->items);
    } else if (sv_is(key, "choice")) {
        cc_expect(c, '[');
        while (!cc_is(c, ']') && c->tok.kind != TK_EOF) {
            const def_id id = cc_ref(c, K_ITEM);
            slice_push(c, &e->choice, &id);
            (void)cc_accept(c, ',');
        }
        cc_expect(c, ']');
    } else {
        return false;
    }
    return true;
}

static void parse_equipment(cc *c, equip_options *out)
{
    equip_ctx x = {.option.key = cc_ident_id(c)};
    parse_body(c, equip_prop, &x);
    slice_push(c, out, &x.option);
}

// Routes proficiency-like properties into a hidden effect owned by the class / background.
static bool proficiency_prop(cc *c, sv key, def_id *effect, const char *suffix)
{
    static const struct {
        const char *word, *as;
    } alias[] = {{"saves", "save"}, {"weapons", "weapon"}, {"armor", "armor"}, {"tools", "tool"}};
    if (*effect == 0) {
        *effect = implicit_def(c, K_EFFECT, CAT_FEATURE, suffix);
        if (*effect == 0)
            return true;
    }
    effect_def *e = c->db->defs.data[*effect].data;
    for (u32 i = 0; i < countof(alias); i++) {
        if (sv_is(key, alias[i].word)) {
            parse_proficiency(c, sv_from(alias[i].as), e);
            return true;
        }
    }
    if (sv_is(key, "choose") || sv_is(key, "prof") || sv_is(key, "language") ||
        sv_is(key, "languages"))
        return effect_prop(c, key, e);
    return false;
}

static bool multiclass_prop(cc *c, sv key, void *data)
{
    return proficiency_prop(c, key, &((class_def *)data)->multiclass, "multiclass");
}

bool class_prop(cc *c, sv key, void *data)
{
    class_def *k = data;
    if (sv_is(key, "hit_die")) {
        k->hit_die = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "primary")) {
        k->primary_all = cc_accept_id(c, "both");
        k->primary = (u8)cc_enum_mask(c, K_ABILITY);
    } else if (sv_is(key, "level")) {
        parse_level(c, &k->features);
    } else if (sv_is(key, "column")) {
        parse_column(c, &k->columns);
    } else if (sv_is(key, "caster")) {
        parse_caster(c, &k->caster);
    } else if (sv_is(key, "equipment")) {
        parse_equipment(c, &k->equipment);
    } else if (sv_is(key, "subclass_level")) {
        k->subclass_level = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "standard_array")) {
        for (u32 i = 0; i < 6; i++)
            k->standard_array[i] = (u8)cc_range(c, 0, UINT8_MAX);
    } else if (sv_is(key, "multiclass")) {
        parse_body(c, multiclass_prop, k);
    } else if (sv_is(key, "feature") || sv_is(key, "effect") || sv_is(key, "condition")) {
        (void)parse_def_or_ref(c, K_EFFECT, nullptr);
    } else if (sv_is(key, "action") || sv_is(key, "bonus_action") || sv_is(key, "reaction")) {
        (void)parse_def_or_ref(c, K_ACTION, nullptr);
    } else if (sv_is(key, "resource")) {
        (void)parse_def_or_ref(c, K_RESOURCE, nullptr);
    } else {
        return proficiency_prop(c, key, &k->proficiencies, "proficiencies");
    }
    return true;
}

bool subclass_prop(cc *c, sv key, void *data)
{
    subclass_def *k = data;
    if (sv_is(key, "level"))
        parse_level(c, &k->features);
    else if (sv_is(key, "column"))
        parse_column(c, &k->columns);
    else if (sv_is(key, "caster"))
        parse_caster(c, &k->caster);
    else if (sv_is(key, "feature") || sv_is(key, "effect"))
        (void)parse_def_or_ref(c, K_EFFECT, nullptr);
    else
        return false;
    return true;
}

static u8 size_mask(cc *c)
{
    static const char *const sizes[] = {"tiny", "small", "medium", "large", "huge", "gargantuan"};
    u32 mask = 0;
    const bool list = cc_accept(c, '[');
    do {
        const i32 i = word_index(cc_ident(c), sizes, countof(sizes));
        if (i < 0)
            cc_error(c, "unknown size '%v'", c->prev.text);
        mask |= 1u << imax(i, 0);
        (void)cc_accept(c, ',');
    } while (list && !cc_is(c, ']') && c->tok.kind != TK_EOF);
    if (list)
        cc_expect(c, ']');
    return (u8)mask;
}

bool species_prop(cc *c, sv key, void *data)
{
    species_def *s = data;
    if (sv_is(key, "size"))
        s->size_mask = size_mask(c);
    else if (sv_is(key, "speed"))
        s->speed = (i16)cc_range(c, INT16_MIN, INT16_MAX);
    else if (sv_is(key, "type"))
        s->ctype = (u8)cc_enum(c, K_CTYPE);
    else if (sv_is(key, "level"))
        parse_level(c, &s->features);
    else if (sv_is(key, "trait") || sv_is(key, "feature") || sv_is(key, "effect"))
        (void)parse_def_or_ref(c, K_EFFECT, nullptr);
    else
        return false;
    return true;
}

bool background_prop(cc *c, sv key, void *data)
{
    background_def *b = data;
    if (sv_is(key, "abilities"))
        b->abilities = (u8)cc_enum_mask(c, K_ABILITY);
    else if (sv_is(key, "feat"))
        b->feat = cc_ref(c, K_EFFECT);
    else if (sv_is(key, "equipment"))
        parse_equipment(c, &b->equipment);
    else
        return proficiency_prop(c, key, &b->proficiencies, "proficiencies");
    return true;
}
