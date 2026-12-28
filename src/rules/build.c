// Characters: creation, levels, multiclassing and every choice a feature can offer.
#include "engine/session.h"

// --- recorded choices ------------------------------------------------------------------------------------------------
status record_choice(session *s, ent_id who, def_id eff, str_id key, u8 kind, u32 value)
{
    ent *e = E(s, who);
    NEW_ROW(s, TB_CHOICE, choice_rec, k);
    k->owner = who;
    k->effect = eff;
    k->key = key;
    k->kind = kind;
    k->level = e->level;
    k->value = value;
    k->next = e->choice_first;
    e->choice_first = id_index(k->h.id);
    mark_dirty(s, e);
    return DND_OK;
}

static void forget_choice(session *s, ent *e, u32 index)
{
    choice_rec *gone = row_at(&s->w, TB_CHOICE, index);
    if (e->choice_first == index) {
        e->choice_first = gone->next;
    } else {
        for (u32 row = e->choice_first; row != 0;) {
            choice_rec *k = row_at(&s->w, TB_CHOICE, row);
            if (k->next == index) {
                k->next = gone->next;
                break;
            }
            row = k->next;
        }
    }
    row_free(&s->w, TB_CHOICE, gone->h.id);
    mark_dirty(s, e);
}

bool has_tagged_effect(session *s, ent *e, const char *tag)
{
    const str_id id = str_find(&s->db->strings, sv_from(tag));
    effect *f;
    def_id def;
    const effect_def *d;
    for (eff_iter it = eff_begin(s, e); (d = eff_next(&it, &f, &def)) != nullptr;)
        if (id != 0 && db_has_tag(s->db, def, id) && (f == nullptr || !(f->state & EFS_ENDING)))
            return true;
    return false;
}

// --- options for a choice --------------------------------------------------------------------------------------------
constexpr u32 MAX_CHOICE_OPTIONS = 420;

static bool meets(session *s, ent *e, def_id def)
{
    const effect_def *d = db_effect(s->db, def);
    if (d->min_level > e->level && d->cat == CAT_FEAT)
        return false;
    rctx c = ctx_for_entity(s, e->h.id);
    return vm_test(&c, d->requires);
}

static bool knows_spell(session *s, const ent *e, def_id spell, def_id cls)
{
    for (u32 row = e->spell_first; row != 0;) {
        const known_spell *k = row_at(&s->w, TB_KNOWN, row);
        if (k->spell == spell && (cls == 0 || k->cls == cls))
            return true;
        row = k->next;
    }
    return false;
}

static void add_option(session *s, dnd_option *o, u32 *n, def_id def, i64 value)
{
    if (*n < MAX_CHOICE_OPTIONS)
        o[(*n)++] = (dnd_option){.label = db_id(s->db, def), .def = def, .value = value};
}

// `cls`: spells known through this class don't count as known. `from`: class whose features may open
// more lists.
static void spell_options(session *s, ent *e, const choice_def *ch, def_id list, i32 lo, i32 hi, def_id cls,
                          def_id from, dnd_option *o, u32 *n)
{
    const dnd_content *db = s->db;
    for (u32 i = 0; i < db->by_kind[K_SPELL].len; i++) {
        const def_id id = db->by_kind[K_SPELL].data[i];
        const spell_def *sp = db_spell(db, id);
        if (sp->level < lo || sp->level > hi || !(ch->mask & bit64(sp->school)) || (ch->ritual && !sp->ritual))
            continue;
        if (ch->from_book) { // Spell Mastery, Signature Spells
            bool in_book = false;
            for (u32 row = e->spell_first; row != 0;) {
                const known_spell *k = row_at(&s->w, TB_KNOWN, row);
                in_book |= k->spell == id && (k->flags & KN_BOOK) && !(k->flags & KN_ALWAYS);
                row = k->next;
            }
            if (in_book && (!ch->at_will || sp->act.cost == COST_ACTION)) // at will only what takes an action
                add_option(s, o, n, id, id);
            continue;
        }
        if (knows_spell(s, e, id, cls))
            continue;
        bool listed = from != 0 ? class_offers(s, e, id, list, from) : on_class_list(s, id, list);
        for (u32 k = 0; k < ch->options.n; k++) { // `lists [..]` or `from [..]`
            const def_id q = ch->options.p[k];
            listed = k == 0 ? false : listed;
            listed |= db_def(db, q)->kind == K_CLASS ? on_class_list(s, id, q) : q == id;
        }
        if (!listed)
            continue;
        add_option(s, o, n, id, id);
    }
}

static bool picked_before(session *s, const ent *e, def_id feature, u32 value)
{
    for (u32 row = e->choice_first; row != 0;) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        if (k->effect == feature && k->value == value)
            return true;
        row = k->next;
    }
    return false;
}

static void collect_options(session *s, ent *e, const choice_def *ch, def_id feature, def_id origin,
                            dnd_option *o, u32 *n)
{
    const dnd_content *db = s->db;
    derive(s, e);
    *n = 0;
    const def_id cls = db_def(db, origin)->kind == K_SUBCLASS ? DB_GET(db, subclass, origin)->cls : origin;
    switch (ch->kind) {
    case CH_SKILL:
    case CH_EXPERTISE:
        for (u32 i = 0; i < db->by_kind[K_SKILL].len; i++) {
            const bool prof = (e->d.skill_prof & bit64(i)) != 0, expert = (e->d.skill_expert & bit64(i)) != 0;
            if ((ch->mask & bit64(i)) && (ch->kind == CH_SKILL ? !prof : prof && !expert))
                add_option(s, o, n, db->enum_def[K_SKILL][i], i);
        }
        break;
    case CH_SAVE:
    case CH_ABILITY:
        for (u32 i = 0; i < db->by_kind[K_ABILITY].len; i++) {
            if (!(ch->mask & bit64(i)) || (ch->kind == CH_SAVE && (e->d.save_prof & bit64(i))) ||
                (ch->kind == CH_ABILITY && ch->amount > 0 && e->ability[i] + ch->amount > ch->cap))
                continue;
            add_option(s, o, n, db->enum_def[K_ABILITY][i], i);
        }
        break;
    case CH_LANGUAGE:
        for (u32 i = 0; i < db->by_kind[K_LANGUAGE].len; i++)
            if ((ch->mask & bit64(i)) && !(e->d.languages & bit64(i)))
                add_option(s, o, n, db->enum_def[K_LANGUAGE][i], i);
        break;
    case CH_DAMAGE:
        for (u32 i = 0; i < db->by_kind[K_DAMAGE].len; i++)
            if (ch->mask & bit64(i))
                add_option(s, o, n, db->enum_def[K_DAMAGE][i], i);
        break;
    case CH_PROFICIENCY:
        for (u32 i = 0; i < db->by_kind[K_SKILL].len; i++)
            if (!(e->d.skill_prof & bit64(i)))
                add_option(s, o, n, db->enum_def[K_SKILL][i], i);
        [[fallthrough]];
    case CH_TOOL:
        for (u32 i = 0; i < ch->options.n; i++)
            if (!item_proficient(s, e, ch->options.p[i]))
                add_option(s, o, n, ch->options.p[i], ch->options.p[i]);
        for (u32 i = 0; ch->options.n == 0 && i < db->by_kind[K_ITEM].len; i++) {
            const def_id id = db->by_kind[K_ITEM].data[i];
            const item_def *d = db_item(db, id);
            if (d->cat == ITEM_TOOL && (ch->list == 0 || d->group == ch->list) && !item_proficient(s, e, id))
                add_option(s, o, n, id, id);
        }
        break;
    case CH_FEAT:
        for (u32 i = 0; i < db->by_kind[K_EFFECT].len; i++) {
            const def_id id = db->by_kind[K_EFFECT].data[i];
            const effect_def *d = db_effect(db, id);
            // General and Epic Boon choices include every lower category the character qualifies for.
            const bool wide = ch->feat_cat == 1 || ch->feat_cat == 3;
            if (d->cat != CAT_FEAT || (wide ? d->feat_cat > imax(ch->feat_cat, 2)
                                            : ch->feat_cat != 0xFF && d->feat_cat != ch->feat_cat))
                continue;
            if ((!d->repeatable && eff_find(s, e, id, 0) != 0) || !meets(s, e, id))
                continue;
            add_option(s, o, n, id, id);
        }
        break;
    case CH_OPTION:
        for (u32 i = 0; i < ch->options.n; i++) {
            const def_id id = ch->options.p[i];
            if ((!db_effect(db, id)->repeatable && eff_find(s, e, id, 0) != 0) || !meets(s, e, id))
                continue;
            add_option(s, o, n, id, id);
        }
        break;
    case CH_CANTRIP: spell_options(s, e, ch, ch->list != 0 ? ch->list : cls, 0, 0, 0, 0, o, n); break;
    case CH_SPELL:
    case CH_SPELLBOOK: {
        const i32 top = ch->spell_max < 9 ? ch->spell_max : imax(max_spell_level(s, e, cls), 1);
        const i32 low = ch->options.n > 0 ? ch->spell_min : imax(ch->spell_min, 1);
        spell_options(s, e, ch, ch->list != 0 ? ch->list : cls, low, top,
                      ch->kind == CH_SPELLBOOK ? cls : 0, 0, o, n);
        break;
    }
    case CH_KNOWN:
        for (u32 row = e->spell_first; row != 0;) {
            const known_spell *k = row_at(&s->w, TB_KNOWN, row);
            row = k->next;
            const spell_def *sp = db_spell(db, k->spell);
            if ((k->flags & KN_CANTRIP) && k->cls == cls && (sp->act.flags & ch->need) == ch->need &&
                !picked_before(s, e, feature, k->spell))
                add_option(s, o, n, k->spell, k->spell);
        }
        break;
    case CH_MASTERY:
        for (u32 i = 0; i < db->by_kind[K_ITEM].len; i++) {
            const def_id id = db->by_kind[K_ITEM].data[i];
            const item_def *d = db_item(db, id);
            if (d->cat != ITEM_WEAPON || d->rarity != RARITY_NONE || d->mastery == 0 ||
                (ch->wprops != 0 && (d->wprops & ch->wprops) != ch->wprops) ||
                !weapon_proficient(s, e, id, d->wprops) || has_choice(s, e->h.id, CH_MASTERY, id))
                continue;
            add_option(s, o, n, id, id);
        }
        break;
    case CH_SUBCLASS:
        for (u32 i = 0; i < db->by_kind[K_SUBCLASS].len; i++) {
            const def_id id = db->by_kind[K_SUBCLASS].data[i];
            if (DB_GET(db, subclass, id)->cls == cls)
                add_option(s, o, n, id, id);
        }
        break;
    case CH_FORM: {
        const eff_id f = eff_find(s, e, feature, 0);
        for (u32 i = 0; i < db->by_kind[K_MONSTER].len; i++) {
            const def_id id = db->by_kind[K_MONSTER].data[i];
            if (!db_monster(db, id)->has_cr) // conjured by a spell, not found in nature
                continue;
            rctx c = ctx_for_effect(s, eff_get(&s->w, f));
            c.form = id;
            if (vm_test(&c, ch->where) && !has_choice(s, e->h.id, CH_FORM, id))
                add_option(s, o, n, id, id);
        }
        break;
    }
    default: break;
    }
}

// What a pick adds to the list of known spells, and the class it counts for: features of a class
// work with the class, feats stand on their own.
static u8 spell_flags(const session *s, const choice_def *ch, def_id spell)
{
    return db_spell(s->db, spell)->level == 0 ? KN_CANTRIP | KN_ALWAYS
           : ch->kind == CH_SPELLBOOK         ? KN_BOOK
           : ch->at_will                      ? KN_ALWAYS | KN_AT_WILL
           : ch->always                       ? KN_ALWAYS
                                              : KN_PREPARED;
}
static def_id spell_owner(session *s, const ent *e, def_id feature, def_id origin)
{
    const dnd_content *db = s->db;
    const def_id cls = db_def(db, origin)->kind == K_SUBCLASS ? DB_GET(db, subclass, origin)->cls : origin;
    return db_def(db, feature)->cat != CAT_FEAT && caster_spec_of(s, e, cls) != nullptr ? cls : feature;
}

static status take_option(session *s, ent_id who, const choice_def *ch, def_id feature, def_id origin,
                          const dnd_option *o)
{
    ent *e = E(s, who);
    const dnd_content *db = s->db;
    const def_id cls = db_def(db, origin)->kind == K_SUBCLASS ? DB_GET(db, subclass, origin)->cls : origin;
    const u8 kind = ch->kind != CH_PROFICIENCY                   ? ch->kind
                    : db_def(db, o->def)->kind == K_SKILL ? CH_SKILL
                                                          : CH_TOOL;
    TRY(record_choice(s, who, feature, ch->key, kind, (u32)o->value));
    EMIT(s, CHOICE_MADE, choice_made, feature, .who = who, .prompt = db_str(db, ch->key), .chosen = o->def);
    switch (ch->kind) {
    case CH_ABILITY:
        e->ability[o->value] = (u8)imin(e->ability[o->value] + ch->amount, ch->cap);
        if (o->value == 2) // a higher Constitution counts for past levels too
            mark_dirty(s, e);
        break;
    case CH_FEAT:
    case CH_OPTION: {
        eff_id id = 0;
        TRY(grant_effect(s, who, (def_id)o->value, origin, nullptr, &id));
        EMIT(s, FEATURE_GAINED, feature_gained, feature, .who = who, .feature = o->def);
        return run_choices(s, who, (def_id)o->value, id, false, RENEW_NEVER);
    }
    case CH_CANTRIP:
    case CH_SPELL:
    case CH_SPELLBOOK: {
        const def_id owner = spell_owner(s, e, feature, origin);
        const caster_spec *k = caster_spec_of(s, e, owner);
        u8 ability = k != nullptr ? k->ability : NO_INDEX;
        for (u32 row = e->choice_first; row != 0;) { // Magic Initiate picks its own ability
            const choice_rec *q = row_at(&s->w, TB_CHOICE, row);
            if (q->effect == feature && q->kind == CH_ABILITY)
                ability = (u8)q->value;
            row = q->next;
        }
        TRY(learn_spell(s, who, (def_id)o->value, owner, spell_flags(s, ch, (def_id)o->value), ability,
                        ch->free_per));
        break;
    }
    case CH_SUBCLASS: {
        class_level *k = nullptr;
        for (u32 i = 0; i < e->n_cls; i++)
            if (e->cls[i].cls == cls)
                k = &e->cls[i];
        if (k == nullptr)
            break;
        k->sub = (def_id)o->value;
        const subclass_def *sub = DB_GET(db, subclass, k->sub);
        for (u32 i = 0; i < sub->features.n; i++)
            if (sub->features.p[i].level <= k->level)
                TRY(gain_feature(s, who, sub->features.p[i].feature, k->sub));
        break;
    }
    default: break;
    }
    return DND_OK;
}

static status make_choice(session *s, ent_id who, const choice_def *ch, def_id feature, def_id origin,
                          i32 want)
{
    dnd_option *o = arena_array(&s->tmp, dnd_option, MAX_CHOICE_OPTIONS);
    if (o == nullptr)
        return DND_E_NOMEM;
    u32 n = 0;
    collect_options(s, E(s, who), ch, feature, origin, o, &n);
    if (n == 0) {
        note(s, who, "no_options_left", feature, want);
        return DND_OK;
    }
    // Raising the same ability twice is how +2 is chosen.
    const bool repeat = ch->kind == CH_ABILITY && ch->amount > 0;
    const i32 k = repeat ? want : imin(want, (i32)n);
    i64 picks[64] = {};
    u32 got = 0;
    TRY(ask_options(s, who, db_str(s->db, ch->key), feature, o, n, k, k, repeat, picks, &got));
    for (u32 i = 0; i < got; i++)
        TRY(take_option(s, who, ch, feature, origin, &o[picks[i]]));
    return DND_OK;
}

// "You can't replace an invocation if it's a prerequisite for another invocation that you have."
static bool is_prerequisite(session *s, ent *e, def_id def)
{
    effect *f = eff_get(&s->w, eff_find(s, e, def, 0));
    if (f == nullptr)
        return false;
    bool needed = false;
    f->state |= EFS_ENDING; // as if it weren't there
    mark_dirty(s, e);
    for (u32 row = e->choice_first; row != 0 && !needed;) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        row = k->next;
        needed = (k->kind == CH_OPTION || k->kind == CH_FEAT) && k->value != def && eff_find(s, e, k->value, 0) != 0 &&
                 !meets(s, e, k->value);
    }
    f->state &= (u8)~EFS_ENDING;
    mark_dirty(s, e);
    return needed;
}

static status rechoose(session *s, ent_id who, const choice_def *ch, def_id feature, def_id origin,
                       bool *kept)
{
    // Swap one earlier pick for another. "Whenever you gain a level" doesn't mean this very pick.
    ent *e = E(s, who);
    dnd_option o[64];
    u32 rows[64], n = 0;
    for (u32 row = e->choice_first; row != 0 && n < 63;) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
        if (k->effect == feature && k->kind == ch->kind && (ch->renew != RENEW_LEVEL || k->level < e->level) &&
            !((k->kind == CH_OPTION || k->kind == CH_FEAT) && is_prerequisite(s, e, k->value))) {
            const def_kind kind = k->kind == CH_SKILL || k->kind == CH_EXPERTISE ? K_SKILL
                                  : k->kind == CH_DAMAGE                         ? K_DAMAGE
                                                                                 : K_NONE;
            const def_id def = kind != K_NONE ? s->db->enum_def[kind][k->value] : k->value;
            rows[n] = row;
            o[n++] = (dnd_option){.label = db_id(s->db, def), .def = def, .value = k->value};
        }
        row = k->next;
    }
    *kept = true;
    if (n == 0)
        return DND_OK;
    o[n] = (dnd_option){.label = "keep"};
    u32 pick = n;
    TRY(ask_option(s, who, "replace_choice", feature, o, n + 1, &pick));
    if (pick == n)
        return DND_OK;
    *kept = false;
    e = E(s, who);
    if (ch->kind == CH_OPTION || ch->kind == CH_FEAT) {
        const eff_id f = eff_find(s, e, (def_id)o[pick].value, 0);
        TRY(eff_remove(s, f));
    }
    if (ch->kind == CH_CANTRIP || ch->kind == CH_SPELL)
        forget_spells(s, e, spell_owner(s, e, feature, origin), (def_id)o[pick].value,
                      spell_flags(s, ch, (def_id)o[pick].value));
    forget_choice(s, E(s, who), rows[pick]);
    return make_choice(s, who, ch, feature, origin, 1);
}

status run_choices(session *s, ent_id who, def_id feature, eff_id eff, bool renewing, enum choice_renew when)
{
    const effect_def *d = db_effect(s->db, feature);
    for (u32 i = 0; i < d->choices.n; i++) {
        const choice_def *ch = &d->choices.p[i];
        const effect *f = eff_get(&s->w, eff);
        if (f == nullptr)
            return DND_OK;
        const def_id origin = f->origin;
        if (renewing) {
            for (u32 k = 0; ch->renew == when && k < ch->swap; k++) {
                bool kept = false;
                TRY(rechoose(s, who, ch, feature, origin, &kept));
                if (kept)
                    break;
            }
            continue;
        }
        i32 have = 0;
        const ent *e = E(s, who);
        for (u32 row = e->choice_first; row != 0;) {
            const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
            have += k->effect == feature && k->key == ch->key;
            row = k->next;
        }
        // Repeatable features offer their picks once per taking.
        const i32 want = num_now(s, who, eff, ch->count) * (d->repeatable ? imax(f->stacks, 1) : 1) - have;
        if (want > 0 && ch->first != 0 && have == 0) {
            const dnd_option only = {.label = db_id(s->db, ch->first), .def = ch->first, .value = ch->first};
            TRY(take_option(s, who, ch, feature, origin, &only));
        } else if (want > 0) {
            TRY(make_choice(s, who, ch, feature, origin, want));
        }
    }
    return DND_OK;
}

// --- features --------------------------------------------------------------------------------------------------------
status gain_feature(session *s, ent_id who, def_id feature, def_id origin)
{
    eff_id id = 0;
    TRY(grant_effect(s, who, feature, origin, nullptr, &id));
    EMIT(s, FEATURE_GAINED, feature_gained, origin, .who = who, .feature = feature);
    return run_choices(s, who, feature, id, false, RENEW_NEVER);
}

status review_choices(session *s, ent_id who, bool renewing, enum choice_renew when)
{
    // Features whose number of picks grows with level ask for the difference.
    const ent *e = E(s, who);
    for (eff_id id = e->eff_first; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        if (f == nullptr)
            break;
        const eff_id next = f->next;
        if (f->state & EFS_PERMANENT)
            TRY(run_choices(s, who, f->def, id, renewing, when));
        id = next;
    }
    return DND_OK;
}

// --- spells gained with levels ---------------------------------------------------------------------------------------
static i32 count_known(session *s, const ent *e, def_id cls, u8 flag)
{
    i32 n = 0;
    for (u32 row = e->spell_first; row != 0;) {
        const known_spell *k = row_at(&s->w, TB_KNOWN, row);
        n += k->cls == cls && (k->flags & flag) != 0 && !(k->flags & KN_ALWAYS);
        row = k->next;
    }
    return n;
}

static status pick_spells(session *s, ent_id who, def_id cls, const caster_spec *k, u8 flag, i32 lo, i32 hi,
                          i32 want, const char *prompt)
{
    if (want <= 0)
        return DND_OK;
    ent *e = E(s, who);
    dnd_option *o = arena_array(&s->tmp, dnd_option, MAX_CHOICE_OPTIONS);
    if (o == nullptr)
        return DND_E_NOMEM;
    u32 n = 0;
    if (flag == KN_PREPARED && k->spellbook) { // prepare from the book
        for (u32 row = e->spell_first; row != 0;) {
            const known_spell *q = row_at(&s->w, TB_KNOWN, row);
            row = q->next;
            if (q->cls == cls && (q->flags & KN_BOOK) && !(q->flags & (KN_PREPARED | KN_ALWAYS)))
                add_option(s, o, &n, q->spell, q->spell);
        }
    } else {
        const choice_def any = {.mask = UINT64_MAX};
        spell_options(s, e, &any, k->list, lo, hi, 0, flag == KN_PREPARED ? cls : 0, o, &n);
    }
    if (n == 0)
        return DND_OK;
    const i32 count = imin(want, (i32)n);
    i64 picks[64] = {};
    u32 got = 0;
    TRY(ask_options(s, who, prompt, cls, o, n, count, count, false, picks, &got));
    for (u32 i = 0; i < got; i++)
        TRY(learn_spell(s, who, (def_id)o[picks[i]].value, cls, flag, k->ability, PER_NONE));
    return DND_OK;
}

// Offers to forget one spell or cantrip of a class; the caller then fills the gap.
static status give_up_spell(session *s, ent_id who, def_id cls, u8 flag, const char *prompt)
{
    dnd_option o[64];
    u32 n = 0;
    for (u32 row = E(s, who)->spell_first; row != 0 && n < countof(o) - 1;) {
        const known_spell *q = row_at(&s->w, TB_KNOWN, row);
        if (q->cls == cls && (q->flags & flag) && !(q->flags & KN_ALWAYS))
            o[n++] = (dnd_option){.label = db_id(s->db, q->spell), .def = q->spell, .value = q->spell};
        row = q->next;
    }
    if (n == 0)
        return DND_OK;
    o[n] = (dnd_option){.label = "keep"};
    u32 pick = n;
    TRY(ask_option(s, who, prompt, cls, o, n + 1, &pick));
    if (pick < n)
        forget_spells(s, E(s, who), cls, o[pick].def, flag);
    return DND_OK;
}

static status class_spells(session *s, ent_id who, def_id cls)
{
    ent *e = E(s, who);
    const caster_spec *k = caster_spec_of(s, e, cls);
    if (k == nullptr)
        return DND_OK;
    i32 level = 0;
    def_id src = cls;
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == cls) {
            level = e->cls[i].level;
            src = e->cls[i].sub != 0 ? e->cls[i].sub : cls;
        }
    const i32 top = max_spell_level(s, e, cls);
    const i32 cantrips = db_column(s->db, src, k->cantrips, level) + class_bonus(s, e, ST_CANTRIPS, cls);
    if (k->cantrip_when == RENEW_LEVEL && level > 1 && cantrips > 0)
        TRY(give_up_spell(s, who, cls, KN_CANTRIP, "replace_cantrip"));
    e = E(s, who);
    TRY(pick_spells(s, who, cls, k, KN_CANTRIP, 0, 0, cantrips - count_known(s, e, cls, KN_CANTRIP),
                    "class_cantrips"));
    if (k->spellbook && top > 0)
        TRY(pick_spells(s, who, cls, k, KN_BOOK, 1, top, level == 1 ? 6 : 2, "spellbook_spells"));
    e = E(s, who);
    if (top == 0)
        return DND_OK;
    // Known-style casters may trade one spell each level.
    if (k->prepare_when == RENEW_LEVEL && level > 1)
        TRY(give_up_spell(s, who, cls, KN_PREPARED, "replace_spell"));
    return pick_spells(s, who, cls, k, KN_PREPARED, 1, top,
                       prepared_limit(s, e, cls) - count_known(s, e, cls, KN_PREPARED), "class_spells");
}

// --- levels ----------------------------------------------------------------------------------------------------------
static bool primary_ok(session *s, const ent *e, def_id cls)
{
    const class_def *k = DB_GET(s->db, class, cls);
    bool any = false, all = true;
    FOR_BITS(a, k->primary) {
        const bool good = e->ability[a] >= 13;
        any |= good;
        all &= good;
    }
    return k->primary_all ? all : any;
}

static status advance(session *s, ent_id who, def_id cls)
{
    ent *e = E(s, who);
    const class_def *k = DB_GET(s->db, class, cls);
    class_level *entry = nullptr;
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == cls)
            entry = &e->cls[i];
    const bool first_class = e->n_cls == 0;
    const i32 old_max = e->level > 0 ? max_hp(s, e) : 0;
    if (entry == nullptr) {
        if (e->n_cls == MAX_CLASSES)
            return refuse(s, DND_E_LIMIT, "too_many_classes", cls, who, MAX_CLASSES);
        entry = &e->cls[e->n_cls++];
        *entry = (class_level){.cls = cls};
    }
    entry->level++;
    e->level++;
    i32 gain = k->hit_die;
    if (e->level > 1) {
        gain = k->hit_die / 2 + 1;
        if (option(s, "roll_hit_points") != 0)
            TRY(roll_die(s, who, "hit_points", k->hit_die, &gain));
    }
    e = E(s, who);
    // A bad roll plus a negative Constitution modifier still grants one Hit Point.
    gain = imax(gain, 1 - ability_mod(s, e, 2));
    e->hp_base += gain;
    mark_dirty(s, e);
    EMIT(s, LEVEL_GAINED, level_gained, 0, .who = who, .class_def = cls, .class_level = entry->level,
         .character_level = e->level);
    const i32 level = entry->level;
    if (level == 1 && (first_class ? k->proficiencies : k->multiclass) != 0)
        TRY(gain_feature(s, who, first_class ? k->proficiencies : k->multiclass, cls));
    for (u32 i = 0; i < k->features.n; i++)
        if (k->features.p[i].level == level)
            TRY(gain_feature(s, who, k->features.p[i].feature, cls));
    e = E(s, who);
    def_id sub = 0;
    for (u32 i = 0; i < e->n_cls; i++)
        if (e->cls[i].cls == cls)
            sub = e->cls[i].sub;
    if (sub == 0 && k->subclass_level > 0 && level >= k->subclass_level) {
        static const choice_def pick = {.kind = CH_SUBCLASS, .mask = UINT64_MAX};
        choice_def ch = pick;
        ch.key = str_find(&s->db->strings, SV("subclass"));
        TRY(make_choice(s, who, &ch, k->proficiencies, cls, 1));
    } else if (sub != 0) {
        const subclass_def *q = DB_GET(s->db, subclass, sub);
        for (u32 i = 0; i < q->features.n; i++)
            if (q->features.p[i].level == level)
                TRY(gain_feature(s, who, q->features.p[i].feature, sub));
    }
    e = E(s, who);
    if (e->species != 0 && e->level > 1) { // level 1 traits come with creation
        const species_def *q = DB_GET(s->db, species, e->species);
        for (u32 i = 0; i < q->features.n; i++)
            if (q->features.p[i].level == e->level)
                TRY(gain_feature(s, who, q->features.p[i].feature, e->species));
    }
    TRY(review_choices(s, who, false, RENEW_NEVER));
    TRY(class_spells(s, who, cls));
    e = E(s, who);
    set_hp(s, e, imin(e->hp + imax(max_hp(s, e) - old_max, 0), max_hp(s, e)));
    return DND_OK;
}

// Beyond level 20 experience may still buy feats, if the content offers the feature `bonus_feat`.
constexpr i32 BONUS_FEAT_XP = 30'000;
constexpr i32 MAX_BONUS_FEATS = 100;

static i32 bonus_feats(session *s, ent *e, def_id *feature)
{
    *feature = db_find(s->db, K_EFFECT, "bonus_feat");
    const effect *f = *feature != 0 ? eff_get(&s->w, eff_find(s, e, *feature, 0)) : nullptr;
    return f != nullptr ? f->stacks : 0;
}

// Experience at which something new is due; 0 if there is nothing left to gain.
i32 next_level_xp(session *s, ent *e)
{
    if (e->level < 20)
        return xp_for_level(e->level + 1);
    def_id feature = 0;
    const i32 have = bonus_feats(s, e, &feature);
    return feature != 0 && have < MAX_BONUS_FEATS ? xp_for_level(20) + BONUS_FEAT_XP * (have + 1) : 0;
}

status level_up(session *s, ent_id who, def_id cls, bool ignore_xp)
{
    ent *e = E(s, who);
    if (e == nullptr || e->monster != 0)
        return refuse(s, DND_E_TARGET, "not_a_character", 0, who, 0);
    if (s->w.hdr->combat.active && e->in_combat)
        return refuse(s, DND_E_STATE, "not_during_combat", 0, who, 0);
    const i32 due = next_level_xp(s, e);
    if (due == 0)
        return refuse(s, DND_E_LIMIT, "maximum_level", 0, who, 20);
    if (!ignore_xp && e->xp < due)
        return refuse(s, DND_E_REQUIREMENT, "not_enough_experience", 0, who, due);
    if (e->level >= 20) {
        e->xp = imax(e->xp, due);
        def_id feature = 0;
        (void)bonus_feats(s, e, &feature);
        return gain_feature(s, who, feature, e->cls[0].cls);
    }
    if (cls == 0)
        cls = e->cls[0].cls;
    if (db_def(s->db, cls)->kind != K_CLASS)
        return refuse(s, DND_E_ARG, "not_a_class", cls, who, 0);
    bool known = false;
    for (u32 i = 0; i < e->n_cls; i++)
        known |= e->cls[i].cls == cls;
    if (!known) { // multiclassing: 13 in the primary abilities of the new and all current classes
        bool ok = primary_ok(s, e, cls);
        for (u32 i = 0; i < e->n_cls; i++)
            ok &= primary_ok(s, e, e->cls[i].cls);
        if (!ok)
            return refuse(s, DND_E_REQUIREMENT, "multiclass_prerequisite", cls, who, 13);
    }
    e->xp = imax(e->xp, due);
    TRY(advance(s, who, cls));
    // Replacing earlier picks is offered after the new level is complete.
    return review_choices(s, who, true, RENEW_LEVEL);
}

// A new body: the old species' traits are lost, those of the new one gained.
status change_species(session *s, ent_id who, def_id species)
{
    ent *e = E(s, who);
    if (e == nullptr || e->species == 0 || db_def(s->db, species)->kind != K_SPECIES)
        return DND_OK;
    const def_id old = e->species;
    for (bool again = true; again;) {
        again = false;
        for (eff_id id = E(s, who)->eff_first; id != 0 && !again;) {
            const effect *f = eff_get(&s->w, id);
            const eff_id next = f->next;
            if ((f->state & EFS_PERMANENT) && f->origin == old) {
                for (u32 row = E(s, who)->choice_first; row != 0;) {
                    const choice_rec *k = row_at(&s->w, TB_CHOICE, row);
                    const u32 after = k->next;
                    if (k->effect == f->def)
                        forget_choice(s, E(s, who), row);
                    row = after;
                }
                TRY(eff_remove(s, id));
                again = true;
            }
            id = next;
        }
    }
    e = E(s, who);
    e->species = species;
    const species_def *d = DB_GET(s->db, species, species);
    e->ctype = d->ctype;
    if (!(d->size_mask & (1u << e->size)))
        e->size = (u8)lowest_bit(d->size_mask);
    mark_dirty(s, e);
    for (u32 i = 0; i < d->features.n; i++)
        if (d->features.p[i].level <= e->level)
            TRY(gain_feature(s, who, d->features.p[i].feature, species));
    e = E(s, who);
    set_hp(s, e, imin(e->hp, max_hp(s, e)));
    note(s, who, "reborn_as", species, 0);
    return DND_OK;
}

status award_xp(session *s, const dnd_command *c)
{
    const u32 n = c->target_count > 0 ? c->target_count : 1;
    for (u32 i = 0; i < n; i++) {
        const ent_id who = c->target_count > 0 ? c->targets[i] : c->target;
        ent *e = E(s, who);
        if (e == nullptr || e->monster != 0)
            return refuse(s, DND_E_TARGET, "not_a_character", 0, who, 0);
        const i32 share = c->a / (i32)n;
        e->xp += share;
        EMIT(s, XP_GAINED, xp_gained, 0, .who = who, .amount = share, .total = e->xp,
             .can_level_up = next_level_xp(s, e) > 0 && e->xp >= next_level_xp(s, e));
    }
    return DND_OK;
}

// --- creation --------------------------------------------------------------------------------------------------------
static status choose_def(session *s, ent_id who, def_kind kind, const char *prompt, def_id given, def_id *out)
{
    if (given != 0) {
        *out = given;
        return db_def(s->db, given)->kind == kind ? DND_OK
                                                  : refuse(s, DND_E_ARG, "wrong_definition", given, who, 0);
    }
    dnd_option o[64];
    u32 n = 0;
    for (u32 i = 0; i < s->db->by_kind[kind].len && n < countof(o); i++) {
        const def_id id = s->db->by_kind[kind].data[i];
        o[n++] = (dnd_option){.label = db_id(s->db, id), .def = id};
    }
    u32 pick = 0;
    TRY(ask_option(s, who, prompt, 0, o, n, &pick));
    *out = o[pick].def;
    return DND_OK;
}

static status assign_scores(session *s, ent_id who, i32 pool[6])
{
    static const char *const prompts[] = {"abilities.str", "abilities.dex", "abilities.con",
                                          "abilities.int", "abilities.wis", "abilities.cha"};
    bool used[6] = {};
    for (u32 a = 0; a < 6; a++) {
        dnd_option o[6];
        u32 from[6], n = 0;
        for (u32 i = 0; i < 6; i++) {
            bool dup = used[i];
            for (u32 k = 0; k < i; k++)
                dup |= !used[k] && pool[k] == pool[i];
            if (dup)
                continue;
            static const char *const digits[] = {"3", "4", "5", "6", "7", "8", "9", "10", "11",
                                                 "12", "13", "14", "15", "16", "17", "18"};
            from[n] = i;
            o[n++] = (dnd_option){.label = digits[iclamp(pool[i], 3, 18) - 3], .value = pool[i]};
        }
        u32 pick = 0;
        TRY(ask_option(s, who, prompts[a], s->db->enum_def[K_ABILITY][a], o, n, &pick));
        used[from[pick]] = true;
        E(s, who)->ability[a] = (u8)pool[from[pick]];
    }
    return DND_OK;
}

static status ability_scores(session *s, ent_id who, def_id cls)
{
    static const dnd_option methods[] = {{.label = "standard_array"}, {.label = "recommended_array"},
                                         {.label = "point_buy"}, {.label = "roll"}, {.label = "manual"}};
    static const char *const prompts[] = {"abilities.str", "abilities.dex", "abilities.con",
                                          "abilities.int", "abilities.wis", "abilities.cha"};
    static const u8 cost[] = {0, 1, 2, 3, 4, 5, 7, 9}; // scores 8..15
    u32 method = 0;
    TRY(ask_option(s, who, "ability_method", 0, methods, countof(methods), &method));
    ent *e = E(s, who);
    switch (method) {
    case 0: {
        i32 pool[] = {15, 14, 13, 12, 10, 8};
        return assign_scores(s, who, pool);
    }
    case 1: memcpy(e->ability, DB_GET(s->db, class, cls)->standard_array, 6); return DND_OK;
    case 2: {
        i32 left = 27;
        for (u32 a = 0; a < 6; a++) {
            i32 best = 8;
            while (best < 15 && cost[best + 1 - 8] <= left)
                best++;
            i32 v = 8;
            TRY(ask_number(s, who, prompts[a], s->db->enum_def[K_ABILITY][a], 8, best, &v));
            left -= cost[v - 8];
            E(s, who)->ability[a] = (u8)v;
        }
        return DND_OK;
    }
    case 3: {
        i32 pool[6];
        for (u32 i = 0; i < 6; i++) {
            u8 r[4];
            TRY(roll_many(s, who, "ability_score", 4, 6, r));
            i32 low = 6, sum = 0;
            for (u32 k = 0; k < 4; k++) {
                sum += r[k];
                low = imin(low, r[k]);
            }
            pool[i] = sum - low;
        }
        return assign_scores(s, who, pool);
    }
    default:
        for (u32 a = 0; a < 6; a++) {
            i32 v = 10;
            TRY(ask_number(s, who, prompts[a], s->db->enum_def[K_ABILITY][a], 1, 20, &v));
            E(s, who)->ability[a] = (u8)v;
        }
        return DND_OK;
    }
}

static status background_scores(session *s, ent_id who, def_id bg)
{
    static const dnd_option spreads[] = {{.label = "two_and_one"}, {.label = "one_each"}};
    const background_def *b = DB_GET(s->db, background, bg);
    dnd_option o[8];
    u32 n = 0;
    FOR_BITS(a, b->abilities)
        o[n++] = (dnd_option){.label = db_id(s->db, s->db->enum_def[K_ABILITY][a]),
                              .def = s->db->enum_def[K_ABILITY][a], .value = a};
    if (n == 0)
        return DND_OK;
    u32 spread = 0;
    TRY(ask_option(s, who, "background_increase", bg, spreads, 2, &spread));
    ent *e = E(s, who);
    if (spread == 1) {
        for (u32 i = 0; i < n; i++)
            e->ability[o[i].value] = (u8)imin(e->ability[o[i].value] + 1, 20);
        return DND_OK;
    }
    u32 two = 0, one = 0;
    TRY(ask_option(s, who, "increase_by_two", bg, o, n, &two));
    const dnd_option first = o[two];
    for (u32 i = two; i + 1 < n; i++)
        o[i] = o[i + 1];
    TRY(ask_option(s, who, "increase_by_one", bg, o, n - 1, &one));
    e = E(s, who);
    e->ability[first.value] = (u8)imin(e->ability[first.value] + 2, 20);
    e->ability[o[one].value] = (u8)imin(e->ability[o[one].value] + 1, 20);
    return DND_OK;
}

static status starting_equipment(session *s, ent_id who, const equip_option *opts, u32 n, const char *prompt,
                                 def_id cause)
{
    if (n == 0)
        return DND_OK;
    dnd_option o[8];
    for (u32 i = 0; i < n && i < countof(o); i++)
        o[i] = (dnd_option){.label = db_str(s->db, opts[i].key)};
    u32 pick = 0;
    TRY(ask_option(s, who, prompt, cause, o, umin(n, countof(o)), &pick));
    const equip_option *q = &opts[pick];
    for (u32 i = 0; i < q->items.n; i++)
        TRY(give_item(s, who, q->items.p[i].item, 0, q->items.p[i].qty, nullptr));
    if (q->choice.n > 0) {
        for (u32 i = 0; i < q->choice.n; i++) // the kind already chosen as a proficiency
            if (has_choice(s, who, CH_TOOL, q->choice.p[i])) {
                TRY(give_item(s, who, q->choice.p[i], 0, 1, nullptr));
                return change_money(s, who, q->cp);
            }
        dnd_option c[32];
        const u32 k = umin(q->choice.n, countof(c));
        for (u32 i = 0; i < k; i++)
            c[i] = (dnd_option){.label = db_id(s->db, q->choice.p[i]), .def = q->choice.p[i]};
        u32 which = 0;
        TRY(ask_option(s, who, "equipment_item", cause, c, k, &which));
        TRY(give_item(s, who, c[which].def, 0, 1, nullptr));
    }
    return change_money(s, who, q->cp);
}

static status wear_gear(session *s, ent_id who)
{
    // Put on armor and shield and take the first weapon in hand, as any adventurer would.
    for (u32 pass = 0; pass < 3; pass++) {
        const ent *e = E(s, who);
        for (item_id id = e->item_first; id != 0;) {
            const item *i = item_get(&s->w, id);
            const item_id next = i->next;
            const item_def *d = db_item(s->db, i->def);
            const bool armor = d->armor != ARMOR_NONE && d->armor != ARMOR_SHIELD;
            const bool fits = pass == 0   ? armor && equipped(s, e, SLOT_ARMOR) == 0
                              : pass == 1 ? d->cat == ITEM_WEAPON && equipped(s, e, SLOT_MAIN) == 0 &&
                                                equipped(s, e, SLOT_BOTH) == 0
                                          : d->armor == ARMOR_SHIELD && equipped(s, e, SLOT_BOTH) == 0;
            derive(s, E(s, who));
            if (fits && (d->armor == ARMOR_NONE || (E(s, who)->d.armor_prof & (1u << d->armor)))) {
                const i64 now = s->w.hdr->time;
                TRY(equip_now(s, who, id, SLOT_NONE));
                s->w.hdr->time = now; // dressing before the story starts takes no time
                break;
            }
            id = next;
        }
    }
    return DND_OK;
}

status create_character(session *s, const dnd_command *c)
{
    NEW_ROW(s, TB_ENT, ent, e);
    const ent_id who = e->h.id;
    copy_name(e->name, NAME_LEN, sv_from(c->text != nullptr ? c->text : "Hero"));
    e->pc = true;
    e->team = (u16)c->a;
    e->controller = (u16)c->b;
    e->alignment = (u8)iclamp(c->d, 0, 9);
    e->size = SZ_MEDIUM;
    memset(e->ability, 10, sizeof e->ability);
    e->created = s->w.hdr->time;
    e->last_long_rest = s->w.hdr->time;
    e->breath = -1;
    e->pos.map = MAP_ELSEWHERE;
    def_id cls = 0, bg = 0;
    TRY(choose_def(s, who, K_CLASS, "class", c->def, &cls));
    TRY(choose_def(s, who, K_BACKGROUND, "background", 0, &bg));
    TRY(choose_def(s, who, K_SPECIES, "species", c->def2, &E(s, who)->species));
    e = E(s, who);
    e->background = bg;
    const species_def *sp = DB_GET(s->db, species, e->species);
    e->ctype = sp->ctype;
    if (popcount64(sp->size_mask) > 1) {
        static const char *const sizes[] = {"tiny", "small", "medium", "large", "huge", "gargantuan"};
        dnd_option o[6];
        u32 n = 0;
        FOR_BITS(z, sp->size_mask)
            o[n++] = (dnd_option){.label = sizes[z], .value = z};
        u32 pick = 0;
        TRY(ask_option(s, who, "size", e->species, o, n, &pick));
        E(s, who)->size = (u8)o[pick].value;
    } else {
        e->size = (u8)lowest_bit(sp->size_mask != 0 ? sp->size_mask : 1u << SZ_MEDIUM);
    }
    TRY(grant_innate(s, who));
    TRY(ability_scores(s, who, cls));
    TRY(background_scores(s, who, bg));
    // Everyone speaks Common and two more languages.
    const def_id tongues = db_find(s->db, K_EFFECT, "starting_languages");
    if (tongues != 0)
        TRY(gain_feature(s, who, tongues, bg));
    const background_def *b = DB_GET(s->db, background, bg);
    if (b->proficiencies != 0)
        TRY(gain_feature(s, who, b->proficiencies, bg));
    for (u32 i = 0; i < sp->features.n; i++)
        if (sp->features.p[i].level <= 1)
            TRY(gain_feature(s, who, sp->features.p[i].feature, E(s, who)->species));
    TRY(advance(s, who, cls));
    if (b->feat != 0)
        TRY(gain_feature(s, who, b->feat, bg));
    const class_def *k = DB_GET(s->db, class, cls);
    TRY(starting_equipment(s, who, k->equipment.p, k->equipment.n, "class_equipment", cls));
    TRY(starting_equipment(s, who, b->equipment.p, b->equipment.n, "background_equipment", bg));
    e = E(s, who);
    e->pos = (point){};
    if (c->has_point || c->point.map != 0) {
        const point p = {.x = c->point.x, .y = c->point.y, .z = c->point.z, .map = c->point.map != 0 ? c->point.map
                         : 1};
        if (!map_exists(s, p.map))
            return refuse(s, DND_E_NOT_FOUND, "no_such_map", 0, 0, p.map);
        e->pos = nearest_free(s, e, p);
    }
    TRY(wear_gear(s, who));
    e = E(s, who);
    e->hp = max_hp(s, e);
    const i32 start = imax(c->c, 1);
    if (c->dir_x != 0 && start >= 5) { // a generous game master: "Starting Equipment at Higher Levels"
        i32 roll = 0;
        TRY(roll_die(s, who, "starting_wealth", 10, &roll));
        const i32 gold = start >= 17 ? 20'000 + 250 * roll : start >= 11 ? 5'000 + 250 * roll : 500 + 25 * roll;
        TRY(change_money(s, who, (i64)gold * 100));
    }
    for (i32 lv = 2; lv <= imin(start, 20); lv++) {
        E(s, who)->xp = xp_for_level(lv);
        TRY(advance(s, who, cls));
    }
    e = E(s, who);
    EMIT(s, ENTITY_ADDED, entity_added, cls, .who = who, .name = session_text(s, sv_from(e->name)),
         .at = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0});
    return zones_after_move(s, who, (point){.map = MAP_ELSEWHERE});
}
