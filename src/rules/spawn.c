// Creatures and objects from stat blocks: placing, summoning, shape-shifting, removing.
#include "engine/session.h"

status spawn(session *s, const spawn_args *a, ent_id *out)
{
    if (db_def(s->db, a->monster)->kind != K_MONSTER)
        return refuse(s, DND_E_ARG, "not_a_stat_block", a->monster, 0, 0);
    const monster_def *m = db_monster(s->db, a->monster);
    *out = 0;
    if (a->use != nullptr && (a->use->seconds != 0 || a->use->concentration)) {
        cast_id summoning = 0;
        TRY(cast_open(s, a->use, &summoning));
        if (a->use->lapsed) // the spell is over before anybody could answer it
            return DND_OK;
    }
    NEW_ROW(s, TB_ENT, ent, e);
    const ent_id who = e->h.id;
    *out = who;
    copy_name(e->name, NAME_LEN, a->name.n > 0 ? a->name : sv_from(db_name(s->db, a->monster)));
    e->kind = m->is_object ? ENT_OBJECT : ENT_CREATURE;
    e->monster = a->monster;
    e->team = a->team;
    e->controller = a->controller;
    e->size = (u8)m->size;
    e->ctype = m->ctype;
    memcpy(e->ability, m->ability, MAX_ABILITIES);
    e->created = e->last_long_rest = s->w.hdr->time;
    e->breath = -1;
    e->summoner = a->summoner;
    e->section_of = a->section_of;
    const i32 level = a->use != nullptr ? a->use->slot : a->level;
    e->summon_level = (i8)level;
    // Stat blocks that belong to a spell scale with it and borrow the caster's numbers.
    rctx c = ctx_for_entity(s, who);
    use_ctx blank = {.actor = a->summoner, .slot = (u8)level};
    c.use = a->use != nullptr ? a->use : &blank;
    i32 ac = 0, hp = 0;
    if (m->ac.code.at != 0) {
        TRY(num_eval(&c, m->ac, &ac));
        e->ac_fixed = (i16)ac;
    }
    if (a->use != nullptr) {
        e->dc_fixed = (i16)a->use->dc;
        e->atk_fixed = (i16)a->use->atk;
        e->mod_fixed = (i8)a->use->mod;
        const ent *boss = E(s, a->summoner);
        if (m->pb == 0 && boss != nullptr)
            e->pb_fixed = (i8)prof_bonus(s, E(s, a->summoner));
    }
    if (num_present(m->hp_fixed)) {
        TRY(num_eval(&c, m->hp_fixed, &hp));
    } else if (option(s, "roll_monster_hp") != 0 && !a->average_hp) {
        TRY(roll_dice(s, who, "monster_hit_points", m->hp, &hp));
    } else {
        hp = m->hp_avg != 0 ? m->hp_avg : dice_average(m->hp);
    }
    e = E(s, who);
    e->hp_base = imax(hp, 1);
    e->pos = a->at;
    if (a->at.map != 0 && a->at.map != MAP_ELSEWHERE && !a->exact)
        e->pos = nearest_free(s, e, a->at);
    for (u32 i = 0; i < m->traits.n; i++)
        TRY(grant_effect(s, who, m->traits.p[i].def, a->monster, m->traits.p[i].args, nullptr));
    if (E(s, who)->kind == ENT_CREATURE)
        TRY(grant_innate(s, who));
    item_id melee = 0, ranged = 0;
    for (u32 i = 0; i < m->gear.n; i++) {
        item_id got = 0;
        TRY(give_item(s, who, m->gear.p[i].item, 0, m->gear.p[i].qty, &got));
        const item_def *d = db_item(s->db, m->gear.p[i].item);
        item_id *first = (d->wprops & WP_MELEE) != 0 ? &melee : &ranged;
        if (d->cat == ITEM_WEAPON && *first == 0)
            *first = got;
        if (d->armor != ARMOR_NONE)
            wear_armor(s, E(s, who), got);
    }
    e = E(s, who);
    hold_weapon(s, e, melee != 0 ? melee : ranged);
    e->hp = max_hp(s, e);
    e->flying = in_the_air(s, e->pos);
    reset_turn(s, e);
    if (a->use != nullptr && (a->use->seconds != 0 || a->use->concentration)) {
        cast_id k = 0;
        TRY(cast_open(s, a->use, &k));
        E(s, who)->summon_cast = k;
        cast_rec *rec = cast_get(&s->w, k);
        if (rec != nullptr)
            rec->refs++;
    }
    e = E(s, who);
    EMIT(s, ENTITY_ADDED, entity_added, a->monster, .who = who, .name = session_text(s, sv_from(e->name)),
         .at = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0});
    TRY(zones_after_move(s, who, (point){.map = MAP_ELSEWHERE}));
    return a->summoner != 0 ? join_combat(s, who) : DND_OK;
}

status remove_entity(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    TRY(end_concentration(s, who));
    if ((e = E(s, who)) == nullptr)
        return DND_OK;
    if (e->rider != 0)
        TRY(leave_mount(s, e->rider, false));
    if (e->mount != 0)
        TRY(leave_mount(s, who, false));
    FOR_ROWS(&s->w, TB_ENT, ent, o)
        if (o->carrier == who)
            TRY(set_down(s, o->h.id));
    // Whatever it holds, hosts or conjures goes with it.
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (z->host == who)
            TRY(zone_remove(s, z->h.id));
    FOR_ROWS(&s->w, TB_EFFECT, effect, f)
        if (f->owner != who && f->source == who && f->def == s->db->wk.grappled)
            TRY(eff_remove(s, f->h.id));
    e = E(s, who);
    if (e == nullptr)
        return DND_OK;
    e->pos.map = MAP_ELSEWHERE;
    for (eff_id id = e->eff_first; id != 0;) {
        effect *f = eff_get(&s->w, id);
        const eff_id next = f->next;
        const cast_id k = f->cast;
        row_free(&s->w, TB_EFFECT, id);
        TRY(cast_release(s, k));
        id = next;
    }
    e->eff_first = e->eff_last = 0;
    for (item_id id = e->item_first; id != 0;) {
        const item_id next = item_get(&s->w, id)->next;
        free_uses(s, item_get(&s->w, id)->use_first);
        row_free(&s->w, TB_ITEM, id);
        id = next;
    }
    forget_ammunition(s, who);
    FOR_ROWS(&s->w, TB_ITEM, item, i)
        if (i->attuned_to == who)
            i->attuned_to = 0;
    static const enum table_id lists[] = {TB_KNOWN, TB_USE, TB_CHOICE};
    const u32 heads[] = {e->spell_first, e->use_first, e->choice_first};
    for (u32 k = 0; k < countof(lists); k++)
        for (u32 row = heads[k]; row != 0;) {
            const row_hdr *h = row_at(&s->w, lists[k], row);
            const u32 next = lists[k] == TB_KNOWN  ? ((const known_spell *)(const void *)h)->next
                             : lists[k] == TB_USE ? ((const use_count *)(const void *)h)->next
                                                  : ((const choice_rec *)(const void *)h)->next;
            row_free(&s->w, lists[k], h->id);
            row = next;
        }
    const cast_id cast = e->summon_cast;
    row_free(&s->w, TB_ENT, who);
    EMIT(s, ENTITY_REMOVED, entity_removed, 0, .who = who);
    return cast_release(s, cast);
}

// Attached to or swallowed by another creature: shares its space until set down.
status carry(session *s, ent_id who, ent_id by)
{
    ent *e = E(s, who);
    const ent *b = E(s, by);
    if (e == nullptr || b == nullptr || who == by)
        return DND_OK;
    e->carrier = by;
    e->flying = false;
    return relocate(s, who, b->pos, true);
}

status set_down(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || e->carrier == 0)
        return DND_OK;
    e->carrier = 0;
    return e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE ? relocate(s, who, nearest_free(s, e, e->pos), true)
                                                          : DND_OK;
}

// A copy with the original's statistics but without belongings, as a new creature next to its maker.
status clone_entity(session *s, ent_id of, ent_id maker, ent_id *out)
{
    *out = 0;
    const ent *o = E(s, of);
    if (o == nullptr || E(s, maker) == nullptr)
        return DND_OK;
    NEW_ROW(s, TB_ENT, ent, e);
    const row_hdr h = e->h;
    const ent_id who = h.id;
    *e = *o;
    e->h = h;
    const ent *m = E(s, maker);
    e->team = m->team;
    e->controller = m->controller;
    e->summoner = maker;
    e->summon_cast = e->concentration = 0;
    e->form = e->form_eff = 0;
    e->form_keep = 0;
    e->mount = e->rider = e->carrier = 0;
    e->pc = e->in_combat = e->inspired = false;
    e->null_magic = e->extra_turns = 0;
    e->told_conditions = 0;
    e->eff_first = e->eff_last = e->item_first = 0;
    e->attuning = e->studying = 0;
    e->spell_first = e->use_first = e->choice_first = 0;
    e->money = 0;
    e->created = s->w.hdr->time;
    e->pos.map = MAP_ELSEWHERE;
    mark_dirty(s, e);
    reset_turn(s, e);
    // What the original learned or chose, oldest first so that the lists keep their order.
    u32 rows[256], n = 0;
    for (u32 row = o->choice_first; row != 0 &&
         n < countof(rows); row = ((choice_rec *)row_at(&s->w, TB_CHOICE, row))->next)
        rows[n++] = row;
    while (n > 0) {
        const choice_rec *k = row_at(&s->w, TB_CHOICE, rows[--n]);
        TRY(record_choice(s, who, k->effect, k->key, k->kind, k->value));
    }
    for (u32 row = o->spell_first; row != 0 &&
         n < countof(rows); row = ((known_spell *)row_at(&s->w, TB_KNOWN, row))->next)
        rows[n++] = row;
    while (n > 0) {
        const known_spell *k = row_at(&s->w, TB_KNOWN, rows[--n]);
        TRY(learn_spell(s, who, k->spell, k->cls, k->flags, k->ability, k->free_per));
    }
    for (eff_id id = o->eff_first; id != 0;) {
        const effect *f = eff_get(&s->w, id);
        id = f->next;
        if (!(f->state & EFS_PERMANENT))
            continue;
        apply_args a = {.def = f->def, .source = who, .origin = f->origin, .state = EFS_PERMANENT, .stacks = f->stacks,
                        .n_vars = EFFECT_VARS};
        memcpy(a.vars, f->vars, sizeof a.vars);
        TRY(eff_apply(s, who, &a, nullptr));
    }
    e = E(s, who);
    e->pos = nearest_free(s, e, E(s, maker)->pos);
    e->hp = max_hp(s, e);
    *out = who;
    EMIT(s, ENTITY_ADDED, entity_added, e->monster, .who = who, .name = session_text(s, sv_from(e->name)),
         .at = {e->pos.x, e->pos.y, e->pos.z, e->pos.map, 0});
    TRY(zones_after_move(s, who, (point){.map = MAP_ELSEWHERE}));
    return join_combat(s, who);
}

// Adopts another stat block, or returns to the true form (monster = 0).
status assume_form(session *s, ent_id who, def_id monster, eff_id eff)
{
    ent *e = E(s, who);
    if (e == nullptr || (e->form == monster && e->form_eff == eff))
        return DND_OK;
    if (monster != 0 && has_flag(s, e, FL_NO_SHAPECHANGE)) {
        note(s, who, "cannot_change_shape", 0, 0);
        return DND_OK;
    }
    // A second transformation replaces the first.
    if (monster != 0 && e->form != 0 && e->form_eff != eff) {
        TRY(eff_remove(s, e->form_eff));
        e = E(s, who);
    }
    e->form = monster;
    e->form_eff = monster != 0 ? eff : 0;
    if (monster == 0)
        e->form_keep = 0;
    mark_dirty(s, e);
    EMIT(s, FORM_CHANGED, form_changed, 0, .who = who, .form = monster);
    if (e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE && !can_stand(s, e, e->pos, false))
        TRY(relocate(s, who, nearest_free(s, e, e->pos), true));
    e = E(s, who);
    TRY(clamp_hp(s, e));
    return settle(s, who);
}
