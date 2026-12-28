// World state: everything a running game remembers.
//
// The state is a set of plain-data tables in one allocation. Rows refer to each other by id, never
// by pointer, and contain only fixed-width integers, so a snapshot is a memcpy and the binary image
// is identical on every little-endian target, native or WebAssembly.
#pragma once

#include "base/rng.h"
#include "content/db.h"

// Handles: generation in the high bits, row index in the low 20. Zero is "nothing".
typedef u32 ent_id;
typedef u32 item_id;
typedef u32 eff_id;
typedef u32 zone_id;
typedef u32 cast_id;

constexpr u32 ID_INDEX_BITS = 20;
constexpr u32 ID_INDEX_MASK = (1u << ID_INDEX_BITS) - 1;
constexpr u32 ID_GEN_MASK = (1u << (32 - ID_INDEX_BITS)) - 1;
[[nodiscard]] static inline u32 id_index(u32 id) PURE_FN { return id & ID_INDEX_MASK; }

typedef struct row_hdr {
    u32 id;   // 0 while the row is free
    u32 link; // free list
    u32 gen;
} row_hdr;

typedef struct point {
    i16 x, y, z; // cells: column and row; z counts 5-foot levels above the map's zero plane. Free maps: feet, all three
    u8 map;      // 0 = no grid ("theater of the mind"): everyone there is near everyone else
    u8 corner;   // areas: the point is a corner of the cell instead of its center, see spot_of()
} point;

constexpr u8 MAP_ELSEWHERE = 0xFF; // banished, on another plane, inside a swallower...

constexpr u32 MAX_CLASSES = 6;
constexpr u32 NAME_LEN = 48;
constexpr u32 MAX_ORDER = 128;
constexpr u32 MAX_MAPS = 16;
constexpr u32 MAX_OPTIONS = 48;
constexpr u32 MAX_FORCED = 64;
constexpr u32 SPELL_LEVELS = 10;
constexpr i64 NEVER = INT64_MAX;

typedef struct class_level {
    def_id cls, sub;
    u8 level;
    u8 hd_used;
    bool exchanged; // has replaced a prepared spell since the last Long Rest
} class_level;

// Facts recomputed from a creature's effects whenever these change.
typedef struct derived {
    u64 conditions;
    flagset flags;
    u64 cond_immune;
    u64 cond_immune_magic; // conditions that magic can't impose (Freedom of Movement)
    u64 hook_mask[HOOK_WORDS];
    u64 trigger_mask[HOOK_WORDS];             // events that let the creature react
    u64 skill_prof, skill_expert, skill_half; // SEL_CHECK bits
    u64 languages;
    u8 save_prof;
    u8 armor_prof; // bits by armor_cat
    u8 exhaustion;
    bool unhindered; // magic can't reduce its Speed
    bool valid;
    bool fickle; // depends on other creatures: only as good as the count of changes it was made at
    u32 seen;
} derived;

typedef struct turn_state {
    bool action_used, bonus_used, reaction_used, object_used;
    bool attack_open;     // the Attack action is under way
    u8 attacks_left;      // further attacks of the current Attack action
    u8 attacks_made;      // attack rolls made this turn
    u8 extra_any;         // additional actions without restrictions
    u8 extra_surge;       // ... that can't be the Magic action
    bool extra_haste;     // ... limited to one attack, Dash, Disengage, Hide or Utilize
    bool haste_attack;    // the open Attack action is the limited one
    bool loaded_shot;     // a Loading weapon was fired with this action
    bool light_done, nick_done, cleave_done;
    u8 swaps;             // weapons drawn or stowed as part of attacks
    u8 spare_reactions;   // extra Reactions that only allow Opportunity Attacks
    item_id light_weapon; // Light weapon used with the Attack action this turn
    i16 moved;            // feet of Speed used
    i16 extra_move;       // Dash and similar
    i16 straight;         // feet moved in a straight line since the last turn in direction
    i8 dir_x, dir_y;
    // Free maps, where nobody moves in steps of 5 feet: what goes beyond whole feet, in parts of one (FINE)
    u16 moved_part, straight_part;
    u16 stride;           // since scripts last heard of its movement
    u16 paces;            // ... and since the last time the ground, or a zone it is in, had its say about it
    def_id multi;         // open Multiattack
    u8 multi_left[6];
    u8 magic_actions;
    bool shares;          // its turn is under way together with those of allies
} turn_state;

enum ent_kind : u8 { ENT_CREATURE, ENT_OBJECT };

enum : u8 {
    FORM_KEEP_MIND = 1,     // Intelligence, Wisdom and Charisma
    FORM_KEEP_SKILLS = 2,   // proficiencies, using the better bonus
    FORM_KEEP_FEATURES = 4, // class features and traits stay active
    FORM_KEEP_SPEECH = 8,
    FORM_CAN_CAST = 16,
};

typedef struct ent {
    row_hdr h;
    char name[NAME_LEN];
    enum ent_kind kind;
    bool pc;
    bool dead;
    bool stable;
    bool inspired;    // Heroic Inspiration
    bool in_combat;
    bool surprised;
    bool flying;
    bool climbing;    // clings to a wall or cliff above the ground
    bool no_body;     // destroyed or risen as something else: only mighty magic brings it back
    bool extra_turn;  // the current turn is one of several in a row (Time Stop)
    u8 extra_turns;   // turns still to come before anybody else acts
    u8 null_magic;    // antimagic areas it stands in: its magical effects are suppressed
    u16 controller;   // who answers this creature's decisions; 0 = game master
    u16 team;
    def_id monster;   // stat block; 0 for characters
    def_id form;      // stat block currently assumed (shape-shifting)
    eff_id form_eff;
    u8 form_keep;     // FORM_KEEP_* bits
    def_id species, background;
    u8 ability[MAX_ABILITIES]; // scores before temporary modifiers
    class_level cls[MAX_CLASSES];
    u8 n_cls;
    u8 level;
    u8 size;
    u8 ctype;
    u8 alignment;     // 0 unaligned, 1..9 LG NG CG LN N CN LE NE CE
    u8 death_ok, death_fail;
    u8 monster_hd_used;
    u8 legendary_left;
    i32 xp;
    i32 hp, temp_hp;
    i32 hp_base;      // maximum from hit dice, before Constitution and effects for characters
    i32 hp_reduced;   // current reduction of the maximum
    i64 money;        // copper pieces
    // place
    point pos;
    // turn order
    i16 init, init_tie;
    turn_state turn;
    // magic
    u8 slots_used[SPELL_LEVELS];
    u8 slots_extra[SPELL_LEVELS]; // temporarily created slots
    u8 pact_used;
    cast_id concentration;
    // allegiance created by effects
    ent_id summoner;
    cast_id summon_cast;
    i16 ac_fixed;     // scaled stat blocks: computed at creation, 0 = from the stat block
    i16 dc_fixed, atk_fixed;
    i8 pb_fixed, mod_fixed;
    i8 summon_level;
    ent_id mount, rider;
    bool independent;  // as a mount: ignores its rider's control
    u32 acted_round;   // round in which it acted on its rider's turn
    ent_id carrier;   // creature this one is attached to or inside of; it moves along
    u32 section_of;   // object: the section of this wall (a zone) that somebody has struck, or of the ground
    // survival clock
    i64 stable_until;  // a Stable creature regains 1 Hit Point at this time
    u32 slot_turn;     // turn in which a spell slot was last expended to cast
    u32 spell_turn;    // ... in which it last cast a spell of level 1+
    u32 quick_turn;    // ... in which it last used Quickened Spell
    i64 ice_stamp;     // turn (or moment) in which it last kept its footing on ice
    i64 rest_broken;   // when its last Long Rest was interrupted ...
    i32 rest_left;     // ... and the seconds it takes to finish that rest, 0 = none
    i64 last_long_rest, last_short_rest;
    i64 created;
    i64 died_at;
    i64 preserved_at;  // since then decay doesn't count (Gentle Repose), 0 = it does
    item_id attuning, studying; // completed at the end of the next Short Rest
    i16 food_today, water_today; // tenths of a pound / of a gallon
    u8 hungry_days, thirsty_days;
    u8 travel_hours;
    u8 short_rests;    // since the last long one
    u16 facing;        // where it looks: FULL_TURN is a full circle, clockwise from the east
    u64 told_conditions; // the conditions that events have reported so far
    i32 breath;       // seconds of air left, -1 = not holding breath
    // intrusive lists
    eff_id eff_first, eff_last;
    item_id item_first;
    u32 spell_first, use_first, choice_first; // row indices of the per-owner lists
    derived d;
} ent;

enum until_kind : u8 {
    UNTIL_NONE,
    UNTIL_TURN_START, // start of `until_ent`'s next turn
    UNTIL_TURN_END,   // end of `until_ent`'s next turn (or current, see until_skip)
    UNTIL_THIS_TURN,
    UNTIL_SHORT_REST,
    UNTIL_LONG_REST,
    UNTIL_DAWN,
};

enum effect_state : u8 {
    EFS_PERMANENT = 1,  // class features, traits, feats
    EFS_DORMANT = 2,    // its `active` condition is being evaluated
    EFS_ITEM = 4,       // from an equipped item
    EFS_ZONE = 8,       // from standing in a zone
    EFS_OUTDONE = 16,   // waits: a more potent or later casting of the same spell applies
    EFS_MAGICAL = 32,
    EFS_ENDING = 64,
};

typedef struct effect {
    row_hdr h;
    def_id def;
    ent_id owner, source;
    cast_id cast;
    item_id item;
    zone_id zone;
    eff_id parent;   // ends together with this effect
    def_id origin;   // class, species, feat or background that granted it
    u8 state;        // effect_state bits
    u8 stacks;
    u8 level;        // spell level it was created at
    u8 saves_ok;
    i16 dc, atk;
    u8 until;
    u8 until_skip;
    ent_id until_ent;
    u32 born;        // world_hdr.births when it was applied
    ent_id anchor;   // durations in combat elapse on this creature's turn
    i64 expires;
    i64 since;       // when it was applied; `on day` comes round every 24 hours from then on
    u32 once_turn, once_turn_mask, once_round, once_round_mask, once_rest_mask;
    i64 vars[EFFECT_VARS];
    eff_id next, prev;
} effect;

typedef struct item {
    row_hdr h;
    def_id def;      // magic item or mundane item
    def_id base;     // mundane base of a generic magic item (Flame Tongue *longsword*)
    ent_id owner;
    item_id container;
    item_id next;    // owner's list
    i32 qty;
    u8 slot;         // item_slot while equipped
    bool identified, lit, curse_broken, hooded;
    bool spent;        // ammunition that `thrower` has shot and may find again: out of sight, on no map
    ent_id attuned_to; // who has a bond with it, wherever it is
    i64 parted;        // when it was last near that creature, once out of its hands
    i16 charges;
    i8 bonus;        // extra enhancement from spells such as Magic Weapon
    def_id spell;    // Spell Scroll or stored spell
    u8 spell_level;
    u8 spell_ability; // of whoever stored the spell
    i8 spell_mod;
    i16 spell_dc, spell_atk;
    u32 use_first;   // uses of what the item itself can do
    bool has_vars;
    i64 vars[EFFECT_VARS]; // of the effect on its user: they stay with the item,
    u32 once_mask;         // like the hooks of that effect which must wait for a rest or the next dawn
    i32 burn_left;   // seconds
    point pos;       // lying on the ground when owner == 0
    ent_id thrower;  // for returning / recovering ammunition
} item;
[[nodiscard]] static inline bool is_attuned(const item *i) { return i->attuned_to != 0 && i->attuned_to == i->owner; }


typedef struct cast_rec {
    row_hdr h;
    def_id spell;    // 0 for non-spell actions
    def_id action;
    ent_id caster;
    item_id item;
    u8 level;
    u8 ability;
    bool concentration;
    bool ritual;
    bool ended;      // only what is still unwinding refers to it
    i16 dc, atk;
    i8 mod;
    u32 refs;        // effects, zones and summons still attached
    i64 ends;        // what comes of it later doesn't outlast it; NEVER without a limit
    point pos;
} cast_rec;

constexpr u32 ZONE_HITS = 24;

// Part of an area that has been burned or broken away: a square of cells, at every height.
typedef struct opening {
    i16 x, y;
    u16 cells;
} opening;
static_assert(sizeof(opening) == 3 * sizeof(i16)); // assigned as a whole: padding would find its way into the hash
constexpr u32 ZONE_GAPS = 16;
constexpr u32 OF_THE_GROUND = UINT32_MAX; // ent.section_of: a door, a piece of a wall and the like

typedef struct zone {
    row_hdr h;
    def_id def;
    cast_id cast;
    ent_id source;
    ent_id host;     // creature or object it moves with
    eff_id parent;
    point pos;
    i16 dir_x, dir_y;
    enum area_shape shape;
    i16 size, width, thick; // feet
    u8 level;
    bool secret;     // nobody has noticed it yet
    bool ethereal;   // created on the Ethereal Plane
    u8 pool;         // a surface: the number by which its cells know it, 0 = it has a shape instead
    i16 dc, atk;
    u8 n_gaps;
    opening gaps[ZONE_GAPS];
    u8 until, until_skip;
    ent_id until_ent;
    ent_id anchor;
    i64 expires;
    i64 vars[EFFECT_VARS];
    u32 hit_turn;    // turn in which `hit` was collected
    u8 n_hit;
    ent_id hit[ZONE_HITS];
    u32 exempt_n;
    ent_id exempt[16]; // creatures the creator chose to exclude
} zone;

enum known_flag : u8 {
    KN_PREPARED = 1,
    KN_ALWAYS = 2,   // doesn't count against the prepared limit
    KN_BOOK = 4,     // in the spellbook
    KN_CANTRIP = 8,
    KN_AT_WILL = 16, // castable at its lowest level without a slot
};
typedef struct known_spell {
    row_hdr h;
    ent_id owner;
    u32 next;
    def_id spell;
    def_id cls;      // class or feature it was learned through: determines the ability
    u8 flags;
    u8 ability;
    u8 free_per;     // castable once without a slot per this period
} known_spell;

typedef struct use_count {
    row_hdr h;
    ent_id owner;    // creature, or
    item_id item;    // item with its own usage limits
    u32 next;
    def_id key;      // action, resource or spell
    i16 used;
    i64 ready;       // cooldowns: time of the next use
} use_count;

typedef struct choice_rec {
    row_hdr h;
    ent_id owner;
    u32 next;
    def_id effect;   // the feature that offered the choice
    str_id key;
    u8 kind;         // choice_kind
    u8 level;        // character level at which it was made
    u32 value;       // definition id or registry index
} choice_rec;

typedef struct cell {
    u8 terrain;      // registry index
    i8 height;       // ground elevation in 5-foot levels
    u8 light;        // 0 inherit, 1 dark, 2 dim, 3 bright
    u8 pool;         // the surface that covers it, see zone.pool; 0 = bare ground
} cell;

// What the cells of a map look like, see grid.h. Each map has its own kind.
enum grid_kind : u8 { GRID_SQUARE = DND_GRID_SQUARE, GRID_HEX, GRID_HEX_FLAT, GRID_FREE, GRID_COUNT };
static_assert((int)GRID_HEX == DND_GRID_HEX && (int)GRID_HEX_FLAT == DND_GRID_HEX_FLAT &&
              (int)GRID_FREE == DND_GRID_FREE);

typedef struct map_rec {
    u32 first;       // offset into the cell table
    u16 w, h;
    u8 light;        // ambient: 1 dark, 2 dim, 3 bright
    bool lair;
    bool strong_wind, heavy_rain, underwater, sunlit;
    u8 used;
    enum grid_kind grid;
} map_rec;
static_assert(sizeof(map_rec) == 16); // no padding, and games saved when all maps had squares still load

enum table_id : u8 {
    TB_ENT, TB_ITEM, TB_EFFECT, TB_ZONE, TB_CAST, TB_KNOWN, TB_USE, TB_CHOICE, TB_CELL, TB_COUNT
};

typedef struct table_state {
    u32 cap, len;    // len: rows ever used; row 0 is reserved
    u32 free_head;
    u32 live;
} table_state;

typedef struct combat_state {
    bool active;
    u32 round;
    u32 n;
    u32 current;     // index into order
    ent_id order[MAX_ORDER];
    u8 extra[MAX_ORDER]; // 1: a second turn that exists only in the first round
    bool acted_legendary;
} combat_state;

typedef struct world_hdr {
    u32 magic, version;
    u64 content;     // fingerprint of the content database
    i64 time;        // seconds since the campaign began
    u32 turn_no;     // counts every turn taken; stamps once-per-turn abilities
    u32 births;      // counts every effect applied
    rng dice;
    u32 forced_n;    // queued results that replace the next dice (physical dice, tests)
    u8 forced[MAX_FORCED];
    i32 options[MAX_OPTIONS];
    map_rec maps[MAX_MAPS];
    combat_state combat;
    u32 cells_version;
    table_state t[TB_COUNT];
} world_hdr;

typedef struct world {
    world_hdr *hdr;
    u8 *block;       // start of the allocation (== hdr)
    usize size;
    u8 *rows[TB_COUNT];
} world;

// --- table access ----------------------------------------------------------------------------------------------------
[[nodiscard]] status world_create(world *w, const dnd_allocator *a, const u32 caps[TB_COUNT]);
void world_free(world *w, const dnd_allocator *a);
// Copies the used part of `src` over `dst`; both must have the same capacities.
void world_copy(world *dst, const world *src);
[[nodiscard]] status world_grow(world *w, const dnd_allocator *a, enum table_id t);

[[nodiscard]] void *row_new(world *w, enum table_id t); // nullptr when the table is full
void row_free(world *w, enum table_id t, u32 id);
[[nodiscard]] void *row_get(const world *w, enum table_id t, u32 id); // nullptr if stale
[[nodiscard]] void *row_at(const world *w, enum table_id t, u32 index);
[[nodiscard]] usize row_size(enum table_id t);
[[nodiscard]] const char *world_fault(const world *w, const dnd_content *db); // check.c: nullptr if it is sound

[[nodiscard]] static inline ent *ent_get(const world *w, ent_id id) { return row_get(w, TB_ENT, id); }
[[nodiscard]] static inline item *item_get(const world *w, item_id id)
{
    return row_get(w, TB_ITEM, id);
}
[[nodiscard]] static inline effect *eff_get(const world *w, eff_id id)
{
    return row_get(w, TB_EFFECT, id);
}
[[nodiscard]] static inline zone *zone_get(const world *w, zone_id id)
{
    return row_get(w, TB_ZONE, id);
}
[[nodiscard]] static inline cast_rec *cast_get(const world *w, cast_id id)
{
    return row_get(w, TB_CAST, id);
}

// Visits every live row of a table: FOR_ROWS(w, TB_ENT, ent, e) { ... }
#define FOR_ROWS(w, table, T, var)                                                                 \
    for (u32 i_##var = 1; i_##var < (w)->hdr->t[table].len; i_##var++)                             \
        for (T *var = row_at((w), (table), i_##var); var != nullptr && var->h.id != 0;             \
             var = nullptr)

// --- maps ------------------------------------------------------------------------------------------------------------
[[nodiscard]] status map_create(world *w, u8 map, enum grid_kind grid, u16 width, u16 height, u8 terrain, u8 light);
[[nodiscard]] const cell *map_cell(const world *w, u8 map, i32 x, i32 y); // nullptr outside
[[nodiscard]] cell *edit_cell(world *w, u8 map, i32 x, i32 y);            // the only way to change one
[[nodiscard]] const map_rec *map_info(const world *w, u8 map); // elsewhere: a featureless one
