// The running game: command execution with replay, contexts of rules in flight, and the internal
// interface between rule modules.
//
// Execution model. A command runs as ordinary nested C calls. When a player has to choose, the
// innermost rule returns DND_PENDING, every caller propagates it (TRY), and the session keeps the
// half-finished state visible. The answer restores the snapshot taken before the command, records
// the choice, and runs the command again; the dice are part of the snapshot, so everything up to
// that point repeats exactly and the choice is found already made. Rule code can therefore be
// written in direct style, yet the game can stop, be saved or be rolled back at any decision.
#pragma once

#include "world/grid.h"

typedef struct dnd_session session;

constexpr u32 SCRATCH_SIZE = 8192;
constexpr u32 MAX_TARGETS = 64;
constexpr u32 MAX_TERMS = 24;
constexpr u32 MAX_DMG = 16;
constexpr u32 MAX_DEPTH = 40;
constexpr u32 COMMAND_FUEL = 4'000'000;

// --- contexts --------------------------------------------------------------------------------------------------------

struct rctx;

// An action or spell being performed.
constexpr u8 POTENCY_LASTING = 0xFF;

typedef struct use_ctx {
    ent_id actor;
    def_id action;
    const action_def *act;
    def_id spell;
    const spell_def *sp;
    item_id item;
    eff_id via;        // effect that grants the action
    zone_id via_zone;
    ent_id object;     // object that offers the action
    def_id cls;        // class (or feature) through which the spell is cast
    u8 slot;           // level the spell is cast at
    u8 slot_spent;     // slot level expended, 0 = none
    bool pact;
    bool ritual;
    bool free;         // no slot
    bool no_components; // cast by an item or for free
    bool subtle;        // only costly materials are needed
    bool no_material;
    bool cancelled;
    bool wasted;        // countered, but what it cost is lost all the same
    bool concentration;
    bool readied;
    bool from_item;
    bool spilled;       // whoever broke the item sees to it that it's gone
    bool self_only;
    const item_cast *how; // the spell as an item casts it, else null
    enum cost_kind cost;
    u8 ability;        // ability used for DC, attack and modifier
    i32 dc, atk, mod;
    i32 range;         // feet
    i32 area_size, area_width;
    i64 seconds;       // duration
    i32 charges;
    ent_id targets[MAX_TARGETS];
    u32 n;
    bool has_point, has_dir;
    point point;
    i32 dir_x, dir_y;
    u64 protected_mask; // targets (by position) shielded from the spell, e.g. Careful Spell
    ent_id heightened;  // target with Disadvantage on its save
    ent_id glancing;    // Potent Cantrip: avoided the spell, takes half damage and nothing else
    ent_id courier;     // familiar that delivers a touch spell in the caster's place
    ent_id from;        // somebody in whose space the spell begins, 0 = in the caster's own
    ent_id diverted_from, diverted_to; // the attack was turned against another creature
    bool doubles;       // the damage dice just rolled show some number twice (Chromatic Orb)
    u64 swap_mask;      // damage types replaced by `swap_to`
    u8 swap_to;
    u32 mark;           // effects born later were brought about by this very use
    bool finished;      // everything is resolved, listeners to its completion are being told
    bool under_way;     // perform() keeps the record of a casting it opens alive while the script runs
    bool opened;        // ... and did so
    bool lapsed;        // the spell ended before it had taken effect completely
    bool declared;      // numbers are computed and `declare` listeners have had their say
    u8 potency;         // of a potion, in halves; 0 = as usual, POTENCY_LASTING = its effects are permanent
    i32 extra_targets;
    i32 spread;           // extra targets must be within this many feet of the first
    cast_id cast;      // created on demand for lasting consequences
    const dnd_command *cmd; // who asked for it, with the aim for a spell that the action casts
    struct rctx *trigger; // event this action responds to
    struct atk_ctx *attack; // latest attack; its critical hit applies to the damage that follows
} use_ctx;

enum test_kind : u8 { TEST_ATTACK, TEST_SAVE, TEST_CHECK, TEST_INIT, TEST_DEATH };

// A D20 Test in flight.
typedef struct test_ctx {
    enum test_kind kind;
    ent_id roller, opponent;
    u8 ability, skill;      // registry indices or NO_INDEX
    def_id tool;
    i32 dc;
    i32 adv, dis;           // counts of sources
    bool no_adv, no_dis;    // sources don't count
    bool auto_fail, auto_succeed;
    bool magic, spell, concentration, sight, hearing, social, proficient;
    def_id task;            // tag telling what a check is about: climb, swim, break_down, ...
    bool quiet;             // no event
    bool dry;               // only looking: bonus dice are listed, not rolled
    def_id cause;
    u64 against;            // conditions this save avoids or ends
    i32 bonus;              // running total of modifiers
    i32 min_d20;
    i32 d20, other;         // kept and discarded die
    bool rolled;
    i32 total;
    bool success;
    bool forced;            // outcome fixed after the roll (Legendary Resistance)
    bool natural;           // a 1 or a 20 on the die decides it
    dnd_term terms[MAX_TERMS];
    u32 n_terms;
    u32 rerolls;
} test_ctx;

typedef struct dmg_roll {
    dice_t dice;
    u8 type;
    def_id from;
    i32 value;      // rolled result
    u8 *faces;      // individual dice, dice_n() of them; null if nothing was rolled
    i32 min_die;    // treat lower dice as this (Great Weapon Fighting)
} dmg_roll;

typedef struct atk_ctx atk_ctx;

// Damage being rolled or applied. Rolled once, applied to each target separately.
typedef struct dmg_ctx {
    ent_id dealer, target;
    def_id cause;
    dmg_roll t[MAX_DMG];
    u32 n;
    bool rolled;
    bool crit, magic, spell, falling;
    bool max_dice;
    atk_ctx *atk;
    // per target
    i32 amount;     // sum after adjustments; hooks may change it
    i32 by_type[64];
    i32 faced[64];  // the same before immunity
    bool negated;
    i32 reduction;
    i32 num, den;   // multiplier requested by hooks
    i32 dealt;      // hit points actually lost (including temporary ones)
    i32 overkill;
    bool knock_out;
    bool prevented; // zero_hp was averted
    bool applying;  // rolled, now being dealt to `target`
} dmg_ctx;

struct atk_ctx {
    ent_id attacker, target;
    test_ctx test;
    bool melee;
    bool weapon, spell, unarmed, extra_light, opportunity, thrown, two_hands;
    bool by_action;     // one of the attacks of the Attack action
    item_id item;
    item_id ammo;       // piece of ammunition used
    def_id ammo_def, ammo_base;
    bool ammo_lost, ammo_plain; // destroyed; no longer magical
    def_id item_def;    // weapon definition (mundane base), 0 for others
    def_id action;      // stat block attack
    u32 wprops;
    u8 ability;
    i32 ability_mod;
    i32 reach, range, range_long;
    i32 distance;       // feet
    i32 ac;
    u8 cover;
    i32 crit_min;
    bool hit, crit;
    bool cancelled;
    ent_id redirected;
    u8 mastery;         // registry index or NO_INDEX
    u8 dmg_type;
    dmg_ctx dmg;
    use_ctx *use;
};

typedef struct heal_ctx {
    ent_id healer, target;
    i32 amount;
    bool spell, magic;
    u8 slot;      // level of the spell slot expended for it, 0 = none
    def_id cause;
} heal_ctx;

// Everything a script can see. Built by value for each hook invocation.
typedef struct rctx {
    session *s;
    ent_id self, source;
    eff_id eff;
    zone_id zone;
    cast_id cast;  // the casting a hook belongs to: what the hook creates is part of it
    item_id item;
    ent_id object; // see action_src
    use_ctx *use;
    test_ctx *test;
    atk_ctx *atk;
    dmg_ctx *dmg;
    heal_ctx *heal;
    ent_id who, it, mover;
    ent_id subject; // whom the event being answered is about
    def_id form;  // stat block being considered
    eff_id that;
    i32 fallen, walked; // feet
    u64 against;  // conditions applied after the save about to be made (see OP_VS)
    bool *cancel; // set by cancel()
    bool hook;    // an effect or zone reacting to an event: `use` belongs to somebody else
    bool harmful; // ... with a script that deals damage
} rctx;

// --- session ---------------------------------------------------------------------------------------------------------
typedef struct open_stat {
    const struct open_stat *outer;
    ent_id who;
    u32 stat, sel;
} open_stat;
typedef struct running_hook {
    eff_id eff;
    const hook *hook;
    ent_id subject;
    const struct running_hook *outer;
} running_hook;

typedef struct cmd_store { // deep copy of the running command
    dnd_command c;
    u8 *asked; // how often each preset has been used in this run
    u8 *blob;
    usize cap;
} cmd_store;

typedef struct event_slot {
    dnd_event ev;
    u32 term_at, roll_at, run_at;
} event_slot;

typedef struct contact {
    u8 map;
    str_id element;
    ent_id by;     // who is to blame
    zone_id cloud; // this one, or
    u32 first, n;  // these cells
} contact;

struct dnd_session {
    dnd_allocator alloc;
    const dnd_content *db;
    world w;     // live state
    world base;  // state before the running command
    // command and replay
    cmd_store cmd;
    bool running, has_pending;
    bool resumed;          // the recorded answers come from a saved game: check them
    u32 shoving;           // > 0 while a creature is moved against its will
    u32 changes;           // counts whatever may alter derived facts
    u8 potency;            // strength of the potion being drunk, see use_ctx
    vec(i64) answers;       // all recorded answers, flattened
    vec(u32) answer_end;    // answers of decision i end here
    u32 decision_no;        // decisions met during this run
    dnd_decision pending;
    vec(dnd_option) options;
    dnd_decide_fn decide;
    void *decide_user;
    // output
    vec(event_slot) events;
    u32 stretch_event;      // free maps: from this one on, news about a creature on its way may go on; 0 = none
    u32 stretch_decision;   // ... unless somebody has decided anything since
    bool foresees;          // nothing of this really happens, see dnd_preview()
    ent_id foreseer;        // ... and everything goes well for this creature and its side
    vec(dnd_chance) chances;
    vec(contact) contacts;  // surfaces and clouds still to react to something
    vec(u32) touched;       // ... and the cells concerned, row by row
    bool reacting;
    vec(dnd_term) terms;
    vec(u8) rolls;
    vec(dnd_run) runs;
    u32 delivered;          // handed to the host already (across replays)
    // scratch
    i64 scratch[SCRATCH_SIZE];
    u32 scratch_top;
    i64 choice_key;         // `choose` statement being assembled
    u32 choice_n, choice_base;
    u32 fuel, depth;
    bool broken;            // a script failed, even if nobody noticed: the command can't succeed
    const running_hook *hooks; // whose scripts are being executed, innermost first
    const open_stat *open;  // statistics being worked out, innermost first
    enum table_id full_table;
    bool oom;               // an output buffer could not grow
    // last refusal
    status error;
    const char *err_key;
    const char *err_param; // JSON requests: which parameter is wrong
    def_id err_def;
    ent_id err_ent;
    i32 err_value;
    u32 err_line;
    u32 err_file;
    vec(char) json;         // output buffer of dnd_call()
    arena tmp;              // released when the next command starts
};

static inline ent *E(session *s, ent_id id) { return ent_get(&s->w, id); }

// The rules say no, as opposed to a pending question, a full table or a broken script. Where nobody
// asked for something in so many words, a refusal only means that it doesn't happen.
[[nodiscard]] static inline bool is_refusal(status st)
{
    return st <= DND_E_NOT_TURN || st == DND_E_ARG || st == DND_E_STATE || st == DND_E_NOT_FOUND;
}

void refuel(session *s); // before every command, every repetition of it and every question
// Refuses the command with a reason a frontend can show.
[[nodiscard]] status refuse(session *s, status code, const char *key, def_id def, ent_id who,
                            i32 value);
[[nodiscard]] void *new_row(session *s, enum table_id t); // nullptr -> return DND_E_CAPACITY
#define NEW_ROW(s, table, T, var)                                                                  \
    T *var = new_row((s), (table));                                                                \
    if (var == nullptr)                                                                            \
    return DND_E_CAPACITY

void emit_event(session *s, const dnd_event *ev);
#define EMIT(s, upper, lower, cause_, ...)                                                         \
    emit_event((s), &(dnd_event){.type = DND_EV_##upper, .cause = (cause_), .u.lower = {__VA_ARGS__}})
void note(session *s, ent_id who, const char *key, def_id rule, i32 value);

// --- decisions -------------------------------------------------------------------------------------------------------
[[nodiscard]] u32 controller_of(session *s, const ent *e);
[[nodiscard]] status ask(session *s, const dnd_decision *d, i64 *answers, u32 cap, u32 *n);
[[nodiscard]] bool answered_beforehand(const session *s, const char *prompt); // `choices` of the command
[[nodiscard]] status ask_confirm(session *s, ent_id who, const char *prompt, def_id def,
                                 ent_id subject, bool *yes);
[[nodiscard]] status ask_option(session *s, ent_id who, const char *prompt, def_id def,
                                const dnd_option *opts, u32 n, u32 *pick);
[[nodiscard]] status ask_options(session *s, ent_id who, const char *prompt, def_id def,
                                 const dnd_option *opts, u32 n, i32 min, i32 max, bool repeat,
                                 i64 *picks, u32 *n_picks);
[[nodiscard]] status ask_number(session *s, ent_id who, const char *prompt, def_id def, i32 lo,
                                i32 hi, i32 *out);
[[nodiscard]] status ask_entities(session *s, ent_id who, const char *prompt, def_id def,
                                  const ent_id *list, u32 n, i32 min, i32 max, bool repeat,
                                  ent_id *out, u32 *n_out);
[[nodiscard]] bool answer_fits(session *s, const dnd_decision *d, const i64 *v, u32 n);
[[nodiscard]] point answer_point(session *s, const dnd_decision *d, const i64 *v, u32 n);
[[nodiscard]] const char *session_text(session *s, sv text); // copy that lives as long as the events
[[nodiscard]] bool parse_answer(session *s, const dnd_decision *d, const char *text, i64 *out, u32 cap,
                                u32 *n);

// --- dice ------------------------------------------------------------------------------------------------------------
[[nodiscard]] status roll_die(session *s, ent_id who, const char *purpose, i32 sides, i32 *out);
[[nodiscard]] status roll_dice(session *s, ent_id who, const char *purpose, dice_t d, i32 *total);
[[nodiscard]] status roll_many(session *s, ent_id who, const char *purpose, i32 n, i32 sides,
                               u8 *out);

// --- scripts ---------------------------------------------------------------------------------------------------------
[[nodiscard]] status vm_run(rctx *c, code_ref code, i64 *result);
[[nodiscard]] status num_eval(rctx *c, num n, i32 *out);
[[nodiscard]] i32 num_now(session *s, ent_id self, eff_id eff, num n); // for queries: never asks
[[nodiscard]] bool vm_test(rctx *c, code_ref code); // absent = true; errors = false
[[nodiscard]] status list_new(session *s, const i64 *items, u32 n, i64 *handle);
[[nodiscard]] u32 list_get(const session *s, i64 handle, const i64 **items);
[[nodiscard]] i32 dc_in(rctx *c); // save DC of the spell, action, effect or zone at work
[[nodiscard]] i64 point_pack(point p);
[[nodiscard]] point point_unpack(i64 v);
[[nodiscard]] rctx ctx_for_effect(session *s, const effect *f);
[[nodiscard]] rctx ctx_for_entity(session *s, ent_id self);

// --- events and hooks ------------------------------------------------------------------------------------------------
typedef struct fire_args {
    ent_id role[2];  // creatures in role 0 and 1
    rctx ctx;        // template: contexts filled in, self/eff set per hook
    ent_id skip;     // creature that is not an observer (role 0 by default)
    bool unseen;     // observers have been told already
    bool unanswered; // no occasion for triggered actions this time
} fire_args;
[[nodiscard]] status fire(session *s, event_id ev, fire_args *a);
[[nodiscard]] status fire_simple(session *s, event_id ev, ent_id self);
// Runs the hooks of one effect or zone only (lifecycle events).
[[nodiscard]] status run_effect_hooks(session *s, eff_id id, u32 hook, const rctx *ctx);
[[nodiscard]] status run_zone_hooks(session *s, zone_id id, u32 hook, const rctx *ctx);
[[nodiscard]] status run_def_hooks(session *s, def_id def, u32 hook, const rctx *ctx); // no instance
void derive_triggers(session *s, ent *e);
void renew_hooks(session *s, effect *f, enum usage_per rest); // `once short|long` hooks after a rest

// --- statistics ------------------------------------------------------------------------------------------------------
void derive(session *s, ent *e);
void mark_dirty(session *s, ent *e);
[[nodiscard]] bool has_flag(session *s, ent *e, enum flag_id f);
[[nodiscard]] bool has_cond(session *s, ent *e, def_id condition);
[[nodiscard]] i32 stat_value(session *s, ent *e, stat_id st, u32 sel_bit, i32 base,
                             dnd_term *terms, u32 *n_terms);
[[nodiscard]] i32 ability_score(session *s, ent *e, u32 ability);
[[nodiscard]] i32 ability_mod(session *s, ent *e, u32 ability);
[[nodiscard]] i32 prof_bonus(session *s, ent *e);
[[nodiscard]] i32 armor_class(session *s, ent *e, dnd_term *terms, u32 *n_terms);
[[nodiscard]] i32 max_hp(session *s, ent *e);
[[nodiscard]] i32 speed_of(session *s, ent *e, enum move_mode m);
[[nodiscard]] i32 sense_range(session *s, ent *e, stat_id sense);
[[nodiscard]] i32 size_of(session *s, ent *e);
[[nodiscard]] u8 type_of(session *s, ent *e);
[[nodiscard]] i32 class_level_of(session *s, ent *e, def_id cls);
[[nodiscard]] i32 save_bonus(session *s, ent *e, u32 ability, test_ctx *t);
[[nodiscard]] i32 check_bonus(session *s, ent *e, u32 ability, u32 skill, def_id tool, test_ctx *t);
[[nodiscard]] i32 passive_score(session *s, ent *e, u32 skill);
[[nodiscard]] u64 damage_mask(session *s, ent *e, stat_id which, const rctx *how); // how: damage in flight or null
[[nodiscard]] i32 spell_dc_of(session *s, ent *e, u32 ability);
[[nodiscard]] i32 spell_attack_of(session *s, ent *e, u32 ability);
[[nodiscard]] u32 spell_ability_of(session *s, ent *e, def_id cls);
[[nodiscard]] const monster_def *stat_block(session *s, ent *e); // form or own, may be null
[[nodiscard]] i32 carry_capacity(session *s, ent *e); // pounds
[[nodiscard]] i32 item_weight(session *s, const item *i); // of one piece, hundredths of a pound
[[nodiscard]] i32 carried_weight(session *s, ent *e);     // the same unit
[[nodiscard]] bool carries_tagged(session *s, const ent *e, const char *tag);
[[nodiscard]] bool weapon_proficient(session *s, ent *e, def_id weapon, u32 wprops);
[[nodiscard]] bool item_proficient(session *s, ent *e, def_id item);
[[nodiscard]] bool skill_proficient(session *s, ent *e, u32 skill);
[[nodiscard]] bool mod_applies(session *s, const effect *f, const modifier *m, const rctx *c);
[[nodiscard]] i32 xp_for_level(i32 level);
[[nodiscard]] i32 next_level_xp(session *s, ent *e);

// Visits the effects of a creature that are currently in force, conditions included.
typedef struct eff_iter {
    session *s;
    eff_id next;
    effect *f;
    u64 conds;
    i32 stat;        // only effects that modify this statistic, -1 = all
} eff_iter;
[[nodiscard]] bool zone_still_affects(session *s, effect *f);
[[nodiscard]] eff_iter eff_begin(session *s, const ent *e);
[[nodiscard]] eff_iter eff_begin_stat(session *s, const ent *e, stat_id st);
[[nodiscard]] const effect_def *eff_next(eff_iter *it, effect **f, def_id *def);

// --- effects ---------------------------------------------------------------------------------------------------------
typedef struct apply_args {
    def_id def;
    ent_id source;
    use_ctx *use;     // links the effect to the spell being cast
    const effect *by; // ... or to the effect whose script applies it
    const zone *by_zone;
    cast_id cast;     // ... or to the casting that script belongs to; nothing happens once it is over
    item_id item;
    def_id origin;
    i64 seconds;      // -1 = from the definition or the spell
    i64 until;        // packed expiry, 0 = none
    i32 dc;           // 0 = inherited
    i32 level;        // 0 = inherited
    i32 stacks;
    i64 vars[EFFECT_VARS];
    u32 n_vars;
    u8 state;
    bool linked;      // ends when `by` ends
    eff_id parent;
    bool no_cast;     // independent of concentration
    bool on_corpse;     // the dead are affected as well
} apply_args;
[[nodiscard]] status eff_apply(session *s, ent_id target, const apply_args *a, eff_id *out);
[[nodiscard]] status eff_remove(session *s, eff_id id);
// Contact with a poison, contagion...: `by` is whom it came from (0 = nobody), a dc of 0 means the usual one.
[[nodiscard]] status expose(session *s, ent_id who, def_id def, i32 level, i32 dc, ent_id by);
[[nodiscard]] i32 dc_of_source(session *s, ent_id by); // for effects that come about without a DC of their own
[[nodiscard]] status eff_remove_def(session *s, ent_id who, def_id def, bool *removed);
[[nodiscard]] eff_id eff_find(session *s, const ent *e, def_id def, ent_id source); // source 0 = any
[[nodiscard]] status eff_expire_turn(session *s, ent_id who, bool start); // turn-bound expiry
[[nodiscard]] status eff_expire_time(session *s);                         // absolute time
[[nodiscard]] status watch_conditions(session *s); // reports conditions that changed with the circumstances
[[nodiscard]] status eff_expire_until(session *s, ent_id who, enum until_kind k);
[[nodiscard]] status eff_saves(session *s, ent_id who, enum save_timing when); // `save_ends`
[[nodiscard]] i64 until_pack(enum until_kind k, ent_id who);
[[nodiscard]] status grant_innate(session *s, ent_id who);
[[nodiscard]] status grant_effect(session *s, ent_id who, def_id def, def_id origin,
                                  const i32 args[4], eff_id *out);
[[nodiscard]] status add_exhaustion(session *s, ent_id who, i32 levels, def_id cause);

// Spell instances, concentration
[[nodiscard]] status cast_open(session *s, use_ctx *u, cast_id *out);
void cast_hold(session *s, cast_id id); // until cast_release()
[[nodiscard]] bool cast_over(session *s, cast_id id);
[[nodiscard]] status cast_release(session *s, cast_id id); // drops one reference
[[nodiscard]] status cast_end(session *s, cast_id id);     // ends everything it sustains
[[nodiscard]] status end_concentration(session *s, ent_id who);
[[nodiscard]] status start_concentration(session *s, ent_id who, cast_id id);

// --- D20 tests -------------------------------------------------------------------------------------------------------
[[nodiscard]] status run_test(session *s, test_ctx *t, atk_ctx *atk, use_ctx *use);
void settle_outcome(test_ctx *t, const atk_ctx *atk); // total and success from the die and bonuses
[[nodiscard]] i32 test_edge(const test_ctx *t);       // 1 Advantage, -1 Disadvantage, 0 neither
void test_term(test_ctx *t, def_id def, const char *label, i32 value, i32 dice, i32 sides);
typedef struct save_req {
    ent_id who;
    u32 ability;
    i32 dc;
    ent_id source;     // creature that forces the save, 0 = none
    def_id cause;
    bool magic, spell;
    use_ctx *use;      // action or spell at work, if any
    u64 against;       // conditions at stake
    i32 adv;           // > 0 Advantage, < 0 Disadvantage
    bool harmful;      // damage is at stake
    bool open;         // no DC: how high it gets is all that is asked
} save_req;
[[nodiscard]] status saving_throw(session *s, const save_req *r, bool *ok, i32 *margin);
[[nodiscard]] status give_inspiration(session *s, ent_id who, def_id cause, bool *gained);
// `tool` may also be the tag of the task at hand (climb, swim, ...).
[[nodiscard]] status ability_check(session *s, ent_id who, u32 ability, u32 skill, def_id tool,
                                   i32 dc, ent_id opponent, def_id cause, i32 adv, bool *ok,
                                   i32 *total);
[[nodiscard]] status reroll_d20(session *s, test_ctx *t, bool advantage);
void report_test(session *s, const test_ctx *t, bool revised); // tells the host about the roll
[[nodiscard]] status preview_test(session *s, test_ctx *t); // bonus, terms and Advantage, but no roll

// --- damage and healing ----------------------------------------------------------------------------------------------
void dmg_add(dmg_ctx *d, dice_t dice, u32 type, def_id from);
[[nodiscard]] status dmg_roll_all(session *s, dmg_ctx *d, use_ctx *use);
[[nodiscard]] status dmg_apply(session *s, dmg_ctx *d, ent_id target, i32 num, i32 den, use_ctx *use);
void set_hp(session *s, ent *e, i32 hp);     // by other means than damage and healing; the change is announced
void set_temp_hp(session *s, ent *e, i32 n); // likewise
[[nodiscard]] status deal_simple(session *s, ent_id target, ent_id dealer, dice_t dice, u32 type,
                                 def_id cause, bool magic, i32 *dealt);
[[nodiscard]] status heal(session *s, ent_id target, ent_id healer, i32 amount, def_id cause,
                          bool magic, i32 *healed);
[[nodiscard]] status heal_with(session *s, heal_ctx h, i32 *healed);
[[nodiscard]] status give_temp_hp(session *s, ent_id who, i32 amount, def_id cause);
[[nodiscard]] status kill_entity(session *s, ent_id who, ent_id killer, def_id cause);
[[nodiscard]] status revive_entity(session *s, ent_id who, i32 hp);
[[nodiscard]] status destroy_body(session *s, ent_id who, ent_id by, def_id cause); // nothing is left
[[nodiscard]] status stabilize(session *s, ent_id who);
[[nodiscard]] status death_save(session *s, ent_id who);
[[nodiscard]] status lower_max_hp(session *s, ent_id who, i32 amount);
[[nodiscard]] status lose_hp(session *s, ent_id who, i32 amount, def_id cause); // not damage
[[nodiscard]] status clamp_hp(session *s, ent *e);

// --- space -----------------------------------------------------------------------------------------------------------
[[nodiscard]] bool same_map(const ent *a, const ent *b);
[[nodiscard]] i32 distance_ft(session *s, ent *a, ent *b);      // INT32_MAX on different maps
[[nodiscard]] i32 distance_point(session *s, ent *a, point p);
[[nodiscard]] i32 point_distance(session *s, point a, point b);
[[nodiscard]] bool is_ally(session *s, const ent *a, const ent *b);
[[nodiscard]] bool is_enemy(session *s, const ent *a, const ent *b);
[[nodiscard]] bool line_clear(session *s, point a, point b, bool sight);
[[nodiscard]] u8 cover_between(session *s, point from, ent_id from_ent, ent *target); // 0..3
[[nodiscard]] bool can_see(session *s, ent *a, ent *b);
[[nodiscard]] bool can_see_point(session *s, ent *a, point p);
[[nodiscard]] bool can_hear(session *s, ent *a, ent *b);
[[nodiscard]] bool in_sight_line(session *s, ent *a, ent *b); // geometry only
[[nodiscard]] u8 light_at(session *s, point p);     // 1 dark, 2 dim, 3 bright; 0 magical darkness
[[nodiscard]] u8 obscurement_at(session *s, point p); // 0 none, 1 light, 2 heavy (without light)
[[nodiscard]] i32 height_at(session *s, point p);
[[nodiscard]] const terrain_def *terrain_at(session *s, point p);
[[nodiscard]] bool faces(session *s, point from, point p, bool sight); // the surface of a wall, a door
[[nodiscard]] bool can_stand(session *s, ent *e, point p, bool ignore_creatures);
[[nodiscard]] bool cuts_corner(session *s, ent *e, point to); // a diagonal step past something that fills its space
[[nodiscard]] point nearest_free(session *s, ent *e, point p);
[[nodiscard]] point to_point(session *s, dnd_point p, ent_id near); // no map given: that of the creature
[[nodiscard]] ent_id entity_at(session *s, point p, ent_id except);
[[nodiscard]] i32 space_of(session *s, ent *e); // how many cells it is wide

typedef struct area_shape_inst {
    enum area_shape shape;
    point origin;
    i32 dir_x, dir_y;
    i32 size, width, thick; // feet
    ent_id host;
    const zone *gaps;       // ... which are missing from it
    u8 pool;                // a surface: the cells with this number, wherever they are
} area_inst;
[[nodiscard]] bool area_has_cell(session *s, const area_inst *a, point p);
[[nodiscard]] bool area_has_entity(session *s, const area_inst *a, ent *e);
[[nodiscard]] bool area_gets_to(session *s, const area_inst *a, point p); // no Total Cover from the point of origin
[[nodiscard]] u32 area_entities(session *s, const area_inst *a, ent_id *out, u32 cap);

// --- movement --------------------------------------------------------------------------------------------------------
constexpr i32 FINE = 1'024; // what movement costs is reckoned in so many parts of a foot
constexpr i32 LEDGE = 5;    // feet: whoever walks can step onto something as high as that, and down again
[[nodiscard]] i32 rim_room(enum grid_kind g, u32 i); // free maps: a body may lean over a ledge with its i-th cell

// path.c
typedef struct step_info {
    bool ok;
    i32 cost;            // parts of a foot
    enum move_mode mode; // the speed that pays for the step
} step_info;
[[nodiscard]] status step_price(session *s, ent *e, point from, point to, enum move_mode mode, i32 length,
                                step_info *out);
[[nodiscard]] enum move_mode way_to(session *s, ent *e, point to, enum move_mode wish); // how it really gets there
typedef struct goal {
    point at;
    i32 within; // feet that may be left, 0 = none
    i32 n;      // the space of whoever is there, 0 = nobody
} goal;
[[nodiscard]] status find_path(session *s, ent *e, goal to, enum move_mode *mode, i32 feet, point *out, u32 cap, u32 *n,
                               i32 *cost); // feet: the most it may take, -1 = whatever it takes
typedef struct reach_map {
    i32 x0, y0, wide, deep;
    i32 *cost; // for each cell the movement it takes to end up there, -1 = out of reach
    usize bytes;
} reach_map;
[[nodiscard]] status survey_reach(session *s, ent *e, enum move_mode mode, i32 feet, reach_map *out);
void reach_free(session *s, reach_map *r);

// move.c
[[nodiscard]] i32 movement_left(session *s, ent *e, enum move_mode m);
[[nodiscard]] status move_along(session *s, ent_id who, const point *path, u32 n,
                                enum move_mode mode, bool jump);
[[nodiscard]] status move_to(session *s, ent_id who, point dest, enum move_mode mode);
[[nodiscard]] bool on_other_plane(session *s, ent *a, ent *b);
[[nodiscard]] bool in_water(session *s, ent *e);     // wading, swimming or below the surface, not above it
[[nodiscard]] bool is_underwater(session *s, ent *e); // water over its head
[[nodiscard]] bool in_the_air(session *s, point p); // above the ground with nothing but air to carry anybody
[[nodiscard]] bool map_exists(const session *s, u8 map);
// The level meant by somebody who names a cell but no height: the ground, or the height at which `mover` already is.
[[nodiscard]] i16 usual_level(session *s, const ent *mover, point p);
[[nodiscard]] status relocate(session *s, ent_id who, point to, bool forced); // no path, updates zones
[[nodiscard]] status teleport(session *s, ent_id who, point to);
[[nodiscard]] status push_entity(session *s, ent_id who, point from, i32 feet, bool toward);
void turn_toward(session *s, ent_id who, point p); // looks there
[[nodiscard]] i32 body_weight(session *s, ent *e); // pounds, with all it carries
// How well somebody who watches out can make out a creature, hidden or not: 0 not at all, 1 dimly, 2 clearly.
[[nodiscard]] i32 watches(session *s, ent *viewer, ent *t);
[[nodiscard]] status lost_in_the_depths(session *s, ent_id who, bool *lost); // over a bottomless chasm
[[nodiscard]] status fall(session *s, ent_id who, i32 feet);
[[nodiscard]] status settle(session *s, ent_id who); // falls if nothing supports the creature
[[nodiscard]] status ice_underfoot(session *s, ent_id who, bool turn_begins);
[[nodiscard]] bool has_hold(session *s, ent *e, point p); // something to climb is within reach

// environment.c
[[nodiscard]] bool in_heavy_rain(session *s, const ent *e);
[[nodiscard]] bool flame_goes_out(session *s, const ent *e, def_id what); // too much wind or rain for it
[[nodiscard]] status weather_sweep(session *s, u32 map);
[[nodiscard]] status wind_brings_down(session *s, ent_id who);
[[nodiscard]] status leave_mount(session *s, ent_id rider, bool prone);
// DC 10 Dexterity or the rider falls off; with `gone` the mount is no longer there to stay on.
[[nodiscard]] status keep_saddle(session *s, ent_id rider, bool gone, bool *stays);
[[nodiscard]] ent *steered_mount(session *s, const ent *rider); // the mount it controls, nullptr if there is none
[[nodiscard]] bool is_steered(session *s, const ent *mount);    // it acts on its rider's turn
[[nodiscard]] status ride_along(session *s, ent_id rider);      // the mount takes over its rider's Initiative

// --- zones -----------------------------------------------------------------------------------------------------------
typedef struct zone_args {
    def_id def;
    point at;
    i32 dir_x, dir_y;
    ent_id host;
    use_ctx *use;
    const effect *by;
    const zone *by_zone;
    i64 seconds;
    i64 until;
    i32 size;     // 0 = from the definition
    ent_id source;
    i64 var;      // its first variable, 0 = as the definition says
    i32 dc;       // if nothing else says so
    const struct region *cells; // surfaces: just there instead of wherever it flows
} zone_args;
[[nodiscard]] status zone_create(session *s, const zone_args *a, zone_id *out);
[[nodiscard]] status ask_wall_direction(session *s, use_ctx *u, def_id cause, i32 size, i32 width);
[[nodiscard]] status zone_remove(session *s, zone_id id);
[[nodiscard]] status zone_move(session *s, zone_id id, point to);
[[nodiscard]] status discover_zones(session *s, ent_id who, u32 skill, i32 total, i32 feet, u32 *found);
[[nodiscard]] status zones_after_move(session *s, ent_id who, point from);
[[nodiscard]] status zones_after_crossing(session *s, ent_id who); // into the Ethereal Plane or out of it
[[nodiscard]] status check_grapples(session *s, ent_id who);
[[nodiscard]] status zones_turn(session *s, ent_id who, bool start);
[[nodiscard]] bool zone_covers(session *s, const zone *z, ent *e);
[[nodiscard]] area_inst zone_area(session *s, const zone *z);
[[nodiscard]] area_inst zone_barrier(session *s, const zone *z); // the part that still stands in the way
[[nodiscard]] bool gap_has_cell(session *s, const zone *z, opening g, point p);
// Hexagons: the cells that a gap takes out of the area, one after the other. `i` starts at 0.
[[nodiscard]] bool next_in_gap(session *s, const zone *z, opening g, u32 *i, point *p);
[[nodiscard]] status open_gap(session *s, zone_id id, point at, i32 feet, bool *done); // feet = 0: a section
[[nodiscard]] status wall_section(session *s, point at, ent_id *out); // the object to strike there, 0 = none
[[nodiscard]] status section_falls(session *s, ent_id who);
// The ground turns into other terrain (-1 = as it is) or sinks, so many feet across; whoever stands there falls.
[[nodiscard]] status change_ground(session *s, point p, i32 feet, i32 terrain, i32 depth);
[[nodiscard]] status tidy_ground(session *s); // doors that aren't there any more
[[nodiscard]] bool zone_affects(session *s, zone *z, ent *e);
[[nodiscard]] status zone_exempt(session *s, zone_id id, ent_id who); // spares one creature
[[nodiscard]] status zone_turn(session *s, zone_id id, i32 dir_x, i32 dir_y);
[[nodiscard]] bool line_crosses(session *s, const zone *z, point a, point b);
[[nodiscard]] status zone_left(session *s, zone_id id, ent_id who); // it has withdrawn from under somebody

// surface.c: what lies on the ground
[[nodiscard]] zone *surface_at(session *s, point p);         // nullptr: nothing has been spilled there
[[nodiscard]] def_id surface_kind(session *s, point p);      // the water of a pond counts as well
[[nodiscard]] u32 footing(enum grid_kind g, i32 n);          // those of the cells of a space that somebody stands on
[[nodiscard]] status surface_lay(session *s, zone_id id, const struct region *chosen); // no pool: nothing of it is left
[[nodiscard]] status surface_told(session *s, zone_id id);
void surface_dries(session *s, const zone *z);
[[nodiscard]] status surface_fades(session *s, zone_id id);  // what takes its place when its time is up
[[nodiscard]] status wipe_ground(session *s, point at, i32 feet);
[[nodiscard]] status bare_walls(session *s, u8 map); // after the terrain has changed
[[nodiscard]] u32 surface_runs(session *s, const zone *z, dnd_run *out, u32 cap); // how many there are
void count_cells(session *s, u8 map, u32 by_pool[UINT8_MAX + 1]);
// Something comes into contact with fire, water, wind: what that sets off happens at the next react_now().
[[nodiscard]] status expose_area(session *s, const area_inst *a, str_id what, ent_id by);
[[nodiscard]] status expose_place(session *s, point at, i32 n, str_id what, ent_id by);
[[nodiscard]] status react_now(session *s);
[[nodiscard]] rctx ctx_for_zone(session *s, const zone *z);
// Nothing the source does gets through: a sealed sphere, antimagic (for magic), or a ward against
// spells of the given level (-1 = not a spell) cast from outside.
[[nodiscard]] bool shielded_from(session *s, ent_id source, bool magic, i32 spell_level, ent *t);
[[nodiscard]] bool proof_against(session *s, const ent *t, def_id spell); // Wish: immunity to a single spell
// Whether teleporting is possible; crossing some boundaries takes a saving throw.
[[nodiscard]] status may_teleport(session *s, ent_id who, point to, bool *ok);

// --- actions and combat ----------------------------------------------------------------------------------------------
[[nodiscard]] status perform(session *s, use_ctx *u, const dnd_command *cmd); // target, pay, resolve
[[nodiscard]] status declare_use(session *s, use_ctx *u); // numbers, then features that modify the use
[[nodiscard]] status bounce_spell(session *s, const use_ctx *spell, ent_id by, ent_id onto);
void inherit_numbers(session *s, const ent *e, use_ctx *u); // from the effect or zone behind the action
[[nodiscard]] def_id usage_key(const session *s, def_id action); // the action whose limit it counts against
[[nodiscard]] i32 action_uses_max(session *s, ent *e, def_id action, eff_id via);
[[nodiscard]] status use_action(session *s, ent_id actor, def_id action, const dnd_command *cmd);
[[nodiscard]] status cast_spell(session *s, ent_id actor, def_id spell, const dnd_command *cmd);
[[nodiscard]] status cast_free(session *s, use_ctx *parent, ent_id actor, def_id spell, i32 level,
                               const ent_id *targets, u32 n, point at, bool has_point, rctx *trigger,
                               const dnd_command *cmd, bool bare);
// Whether the creature can provide the components of a spell that an action of its own casts.
[[nodiscard]] status may_cast(session *s, ent_id who, def_id spell, bool bare);
[[nodiscard]] bool needs_no_components(const use_ctx *u); // cast by an item, or by a stat block that says so
// What an action aims at: for one that simply casts a spell, what the spell does.
[[nodiscard]] const action_def *aimed_as(const session *s, const action_def *a);
[[nodiscard]] status offer_reactions(session *s, event_id ev, u32 role, ent_id who, rctx *trigger);
[[nodiscard]] ent_id trigger_subject(ent_id who, const rctx *t); // whom a reaction responds to
[[nodiscard]] const item_cast *item_casts(const session *s, item_id id, def_id spell); // how it does, null if not
typedef struct action_src {
    def_id action;
    eff_id via;
    item_id item;
    zone_id zone;
    ent_id object;      // objects lend their actions to whoever is next to them
} action_src;
[[nodiscard]] status action_ready(session *s, ent *e, const action_src *src); // why not?
[[nodiscard]] bool action_available(session *s, ent *e, const action_src *src);
[[nodiscard]] u32 list_actions(session *s, ent *e, action_src *out, u32 cap);
[[nodiscard]] bool aims_at_creatures(const action_def *a);
[[nodiscard]] u32 possible_targets(session *s, ent *e, const action_src *src, def_id spell, ent_id *out, u32 cap);
[[nodiscard]] status perform_free(session *s, ent_id who, def_id action, ent_id target, const dnd_command *aim,
                                  bool *done);
[[nodiscard]] bool could_perform(session *s, ent *e, def_id action, ent_id target);
[[nodiscard]] ent *begins_at(session *s, const use_ctx *u, ent *actor); // whose space it is measured from
[[nodiscard]] action_src find_action(session *s, ent *e, def_id action);
[[nodiscard]] u32 list_spells(session *s, ent *e, def_id *out, u32 cap); // castable right now or later
[[nodiscard]] bool spell_available(session *s, ent *e, def_id spell);
// Performs an action or spell in response to an event; `trigger` gives it access to the event.
[[nodiscard]] status trigger_use(session *s, ent_id who, action_src src, def_id spell, rctx *trigger);

typedef struct attack_req {
    ent_id attacker, target;
    item_id item;       // weapon; 0 = unarmed strike or `action`
    item_id ammo;       // 0 = ordinary ammunition first
    def_id action;      // stat block attack
    bool opportunity, thrown, two_hands, extra_light, as_reaction;
    bool flying;        // the weapon strikes on its own, next to the target
    bool hurled;        // thrown even if it lacks the Thrown property (20/60 feet)
    bool improvised;    // wielded contrary to its design
    bool no_ability_mod;
    u32 mastery_off;
    use_ctx *use;       // spell attacks
    bool spell_melee;
    rctx *trigger;
    i32 adv;
} attack_req;
[[nodiscard]] status attack_prepare(session *s, const attack_req *r, atk_ctx *a);
[[nodiscard]] status attack_roll(session *s, atk_ctx *a); // to hit only
[[nodiscard]] status attack_resolve(session *s, atk_ctx *a); // roll, damage, consequences
[[nodiscard]] status attack_finish(session *s, atk_ctx *a);  // attack_done listeners
[[nodiscard]] status attack_command(session *s, const dnd_command *c);
[[nodiscard]] status spend_attack(session *s, ent *e); // one attack of the Attack action
[[nodiscard]] status opportunity_attack(session *s, ent_id attacker, ent_id target, bool *made);
[[nodiscard]] i32 attacks_per_action(session *s, ent *e);
[[nodiscard]] i32 reach_of(session *s, ent *e); // longest melee reach for opportunity attacks

[[nodiscard]] test_ctx initiative_test(session *s, ent *e); // before modifiers from effects
[[nodiscard]] status start_combat(session *s, const dnd_command *c);
[[nodiscard]] status end_combat(session *s);
[[nodiscard]] status join_combat(session *s, ent_id who);
[[nodiscard]] status leave_combat(session *s, ent_id who);
[[nodiscard]] status end_turn(session *s, ent_id who); // 0: of whoever is acting
void step_forward(session *s, ent_id who);
[[nodiscard]] bool is_turn_of(const session *s, ent_id who);
[[nodiscard]] ent_id current_turn(const session *s);
[[nodiscard]] status set_initiative(session *s, ent_id who, i32 total);
void reset_turn(session *s, ent *e);
[[nodiscard]] status pay_cost(session *s, ent *e, enum cost_kind k, i32 n, bool magic, u32 flags,
                              def_id action);
[[nodiscard]] status check_cost(session *s, ent *e, enum cost_kind k, i32 n, bool magic, u32 flags,
                                def_id action);

// --- spellcasting ----------------------------------------------------------------------------------------------------
[[nodiscard]] i32 slots_max(session *s, ent *e, u32 level);
[[nodiscard]] i32 slots_left(session *s, ent *e, u32 level);
[[nodiscard]] i32 pact_level(session *s, ent *e);
[[nodiscard]] i32 pact_max(session *s, ent *e);
[[nodiscard]] status spend_slot(session *s, ent *e, u32 level, bool pact);
[[nodiscard]] status check_slot(session *s, ent *e, const use_ctx *u);
[[nodiscard]] status take_slot(session *s, use_ctx *u);
void regain_slot(session *s, ent *e, u32 level, i32 n);
[[nodiscard]] status prepare_spells(session *s, const dnd_command *c);
[[nodiscard]] status learn_spell(session *s, ent_id who, def_id spell, def_id cls, u8 flags,
                                 u8 ability, u8 free_per);
void forget_spells(session *s, ent *e, def_id cls, def_id spell, u8 flags);
typedef struct spell_access {
    bool ok;
    def_id cls;
    u8 ability;
    bool with_slots, at_will, ritual;
    i32 free_left;      // free castings remaining
    def_id grant_key;   // usage counter of the free castings
    u8 free_level;
    i32 dc, atk;        // fixed by stat blocks, 0 = computed
    bool self_only;
    const monster_spell *ms;
    def_id ms_action;
} spell_access;
[[nodiscard]] spell_access find_spell(session *s, ent *e, def_id spell);
[[nodiscard]] i32 stored_levels(session *s, item_id box); // of the spells kept in an item
[[nodiscard]] status store_spell(session *s, item_id box, ent_id by, i32 most, bool *ok);
[[nodiscard]] bool grant_active(session *s, ent *e, const effect *f, const spell_grant *g); // `grant_spell`
[[nodiscard]] bool on_class_list(session *s, def_id spell, def_id cls); // cls 0 = any
// The same for a creature whose features open further lists to one of its classes.
[[nodiscard]] bool class_offers(session *s, ent *e, def_id spell, def_id list, def_id cls);
[[nodiscard]] bool on_spell_list(session *s, ent *e, def_id spell);
[[nodiscard]] const caster_spec *caster_spec_of(session *s, const ent *e, def_id cls);
[[nodiscard]] i32 prepared_limit(session *s, ent *e, def_id cls);
[[nodiscard]] i32 class_bonus(session *s, ent *e, stat_id st, def_id cls); // from the class's features
[[nodiscard]] status ready_command(session *s, const dnd_command *c);
[[nodiscard]] status release_ready(session *s, ent_id who, const dnd_command *cmd, rctx *trigger);
[[nodiscard]] status monster_cast_cost(session *s, ent *e, def_id spellcasting);
[[nodiscard]] i32 max_spell_level(session *s, ent *e, def_id cls);

// --- resources -------------------------------------------------------------------------------------------------------
[[nodiscard]] i32 uses_spent(session *s, ent_id owner, item_id item, def_id key);
[[nodiscard]] status uses_add(session *s, ent_id owner, item_id item, def_id key, i32 delta);
[[nodiscard]] item_id usage_item(session *s, def_id action, item_id thing); // `thing` if it counts the uses itself
[[nodiscard]] i64 ready_at(session *s, ent_id owner, item_id item, def_id key); // end of a cooldown
[[nodiscard]] status cool_down(session *s, ent_id owner, item_id item, def_id key, i64 seconds);
void free_uses(session *s, u32 first);
[[nodiscard]] i32 resource_max(session *s, ent *e, def_id res);
[[nodiscard]] i32 resource_left(session *s, ent *e, def_id res);
[[nodiscard]] status resource_change(session *s, ent *e, def_id res, i32 delta);
[[nodiscard]] status recharge_uses(session *s, ent *e, enum usage_per per);

// --- items -----------------------------------------------------------------------------------------------------------
[[nodiscard]] status give_item(session *s, ent_id who, def_id def, def_id base, i32 qty, item_id *out);
void inscribe(session *s, item_id id, def_id spell); // makes it a scroll of this spell
void put_inside(session *s, item *i, item_id box); // 0 = out of its container
[[nodiscard]] status take_item(session *s, item_id id, i32 qty); // consumes or destroys
[[nodiscard]] status spend_charges(session *s, item_id id, i32 n);
[[nodiscard]] status equip_item(session *s, ent_id who, item_id id, enum item_slot slot);
[[nodiscard]] status equip_now(session *s, ent_id who, item_id id, enum item_slot slot); // no time passes
[[nodiscard]] status unequip_item(session *s, ent_id who, item_id id);
[[nodiscard]] status item_command(session *s, const dnd_command *c);
[[nodiscard]] item_id equipped(session *s, const ent *e, enum item_slot slot);
[[nodiscard]] enum armor_cat armor_worn(session *s, const ent *e, bool shield);
[[nodiscard]] item_id find_item(session *s, const ent *e, def_id def);
[[nodiscard]] def_id gear_for(session *s, const ent *e, def_id action); // weapon a stat block's attack is made with
[[nodiscard]] bool lacks_weapon(session *s, const ent *e, def_id action); // ... and it is gone
void hold_weapon(session *s, ent *e, item_id id); // monsters: no hands are counted, nothing is paid
void wear_armor(session *s, ent *e, item_id id);
[[nodiscard]] bool shield_hovers(session *s, ent *e); // the Shield on the arm needs no hand
[[nodiscard]] const item_def *weapon_of(session *s, const item *i, def_id *def); // mundane base
[[nodiscard]] bool item_works(session *s, const item *i); // equipped and attuned as needed
[[nodiscard]] status end_bonds(session *s, ent_id who);
[[nodiscard]] status bonds_fade(session *s);
[[nodiscard]] i32 item_bonus(session *s, const item *i);
[[nodiscard]] i32 free_hands(session *s, ent *e);
[[nodiscard]] status change_money(session *s, ent_id who, i64 cp);
[[nodiscard]] i32 item_value(session *s, def_id def, def_id base); // copper pieces, -1 = not for sale
[[nodiscard]] status drop_held(session *s, ent_id who);
[[nodiscard]] status drop_item(session *s, item_id id, point at, i32 qty);
// Ammunition shot in a fight can be searched for afterwards: half of it turns up, the rest is lost.
[[nodiscard]] status leave_ammunition(session *s, ent_id who, def_id def, def_id base);
[[nodiscard]] i32 spent_ammunition(session *s, ent_id who);
[[nodiscard]] status gather_ammunition(session *s, ent_id who);
void forget_ammunition(session *s, ent_id who); // 0 = everybody's
[[nodiscard]] status burn_items(session *s, i64 seconds);
[[nodiscard]] status put_out(session *s, item_id id); // a light goes out
[[nodiscard]] status recharge_items(session *s, enum usage_per when);
[[nodiscard]] status recharge_item(session *s, const item *i, enum usage_per when); // limited uses of one
[[nodiscard]] status turn_into(session *s, item_id id, def_id def, i32 n, item_id *out);
[[nodiscard]] status take_up_item(session *s, ent_id who, item_id id); // from the ground, wherever it lies
[[nodiscard]] status attune_now(session *s, ent_id who, item_id id);
[[nodiscard]] status identify_now(session *s, ent_id who, item_id id);

// --- creatures -------------------------------------------------------------------------------------------------------
typedef struct spawn_args {
    def_id monster;
    sv name;
    point at;
    u16 team, controller;
    use_ctx *use;     // summoned by a spell
    ent_id summoner;
    const effect *by;
    i32 level;
    bool average_hp;
    bool exact;       // right there, even in the middle of a wall ...
    zone_id section_of; // ... of which it stands for a section
} spawn_args;
[[nodiscard]] status spawn(session *s, const spawn_args *a, ent_id *out);
[[nodiscard]] status remove_entity(session *s, ent_id who);
[[nodiscard]] status assume_form(session *s, ent_id who, def_id monster, eff_id eff);
[[nodiscard]] status carry(session *s, ent_id who, ent_id by); // attached or swallowed: moves along
[[nodiscard]] status set_down(session *s, ent_id who);
[[nodiscard]] status clone_entity(session *s, ent_id of, ent_id maker, ent_id *out); // Simulacrum
[[nodiscard]] status change_species(session *s, ent_id who, def_id species); // Reincarnate
[[nodiscard]] status create_character(session *s, const dnd_command *c);
[[nodiscard]] status level_up(session *s, ent_id who, def_id cls, bool ignore_xp);
[[nodiscard]] status gain_feature(session *s, ent_id who, def_id feature, def_id origin);
[[nodiscard]] status award_xp(session *s, const dnd_command *c);
[[nodiscard]] status run_choices(session *s, ent_id who, def_id feature, eff_id eff, bool renewing,
                                 enum choice_renew when);
// Makes outstanding picks, or offers to exchange earlier ones (renewing).
[[nodiscard]] status review_choices(session *s, ent_id who, bool renewing, enum choice_renew when);
[[nodiscard]] i32 choice_count(session *s, ent_id who, def_id effect, u8 kind);
[[nodiscard]] status record_choice(session *s, ent_id who, def_id effect, str_id key, u8 kind, u32 value);
[[nodiscard]] bool has_tagged_effect(session *s, ent *e, const char *tag);
[[nodiscard]] bool has_choice(session *s, ent_id who, u8 kind, u32 value);

// --- time, rest, exploration -----------------------------------------------------------------------------------------
[[nodiscard]] status pass_time(session *s, i64 seconds);
[[nodiscard]] status breathe(session *s, ent_id who, i64 seconds); // drowning and suffocation
[[nodiscard]] bool in_sunlight(session *s, ent *e);
[[nodiscard]] i32 effect_glow(session *s, const effect *f, i32 *bright, i32 *dim); // feet, both together
[[nodiscard]] status short_rest(session *s, const dnd_command *c);
[[nodiscard]] status rest_benefits(session *s, ent_id who); // those of a finished Short Rest
[[nodiscard]] i32 food_needed(session *s, ent *e);          // tenths of a pound per day
[[nodiscard]] status long_rest(session *s, const dnd_command *c);
[[nodiscard]] status travel(session *s, const dnd_command *c);
[[nodiscard]] status consume(session *s, const dnd_command *c);
[[nodiscard]] status craft(session *s, const dnd_command *c);
[[nodiscard]] status roll_table(session *s, ent_id who, def_id table, rctx *ctx, i32 *result,
                                const table_row **row);
[[nodiscard]] i32 option(session *s, const char *id);

[[nodiscard]] status execute(session *s, const dnd_command *c); // command dispatcher
void save_seal(u8 *file, usize size);                          // puts the checksum into a saved game
// Continues a command from a saved game: DND_OK once it waits for the same decision again.
[[nodiscard]] status resume_command(session *s, const dnd_command *c, const i64 *answers, u32 n_answers,
                                    const u32 *ends, u32 n_ends);
[[nodiscard]] bool parse_dice(const char *text, dice_t *out); // "2d6+3"
