// Content database: every rule element (spell, monster, class, condition...) as linked data.
//
// A `dnd_content` is built once from any number of source packs, linked, and is immutable from then
// on. Sessions only hold definition ids, so one database can serve many games on many threads.
#pragma once

#include "base/dice.h"
#include "base/mem.h"
#include "content/enums.h"
#include "lang/vocab.h"

typedef u32 def_id; // index into dnd_content.defs; 0 = none

constexpr u32 MAX_ABILITIES = 8;
constexpr u32 MAX_SKILLS = 48;
constexpr u32 EFFECT_VARS = 6;
constexpr u8 NO_INDEX = 0xFF;
constexpr u32 CHECK_ABILITY_SHIFT = 48; // SEL_CHECK masks: bits 0..47 skills, 48..55 abilities
constexpr u32 CHECK_TOOL_BIT = 56;      // ... and any tool check

#define SLICE(T)                                                                                   \
    struct {                                                                                       \
        T *p;                                                                                      \
        u32 n;                                                                                     \
    }

// Reference to compiled bytecode; at == 0 means "absent".
typedef struct code_ref {
    u32 at;
    u16 locals;
} code_ref;

// A number that is either constant (`k`) or computed by a script (`code`).
typedef struct num {
    i32 k;
    code_ref code;
} num;
constexpr i32 NUM_ABSENT = INT32_MIN;
[[nodiscard]] static inline bool num_present(num n) { return n.code.at != 0 || n.k != NUM_ABSENT; }

typedef struct modifier {
    stat_id stat;
    mod_op op;
    u8 role;        // for rolls: 0 = own rolls, 1 = rolls made against the owner
    bool is_dice;   // value is a dice expression
    u64 sel;        // sub-selector, all ones = everything
    i32 a, b;       // constant value; numerator / denominator for MOP_MUL
    code_ref value; // computed value, overrides `a`
    code_ref when;
} modifier;

typedef struct hook {
    u8 id;      // hook_id(event, role)
    u8 once;    // usage_per: at most once per turn / round / rest
    bool ask;   // optional benefit: ask the controller (policy may auto-answer)
    str_id prompt;
    code_ref when, body;
    bool damages;   // the script deals damage
} hook;

enum duration_kind : u8 {
    DUR_INSTANT,
    DUR_TIME,      // `seconds`
    DUR_DISPELLED, // until dispelled / removed
    DUR_SPECIAL,
};
typedef struct duration {
    enum duration_kind kind;
    bool concentration;
    i32 seconds;
} duration;

typedef struct var_decl { // variable of an effect or zone
    str_id name;
    u8 type; // vtype, 0 = anything
} var_decl;

enum save_timing : u8 { SAVE_TURN_END = 1, SAVE_TURN_START = 2, SAVE_DAMAGED = 4, SAVE_LONG_REST = 8,
                        SAVE_DAY = 16 };

typedef struct spell_grant {
    def_id spell;
    u8 min_level;  // character level at which the grant starts
    u8 ability;    // spellcasting ability index, 0xFF = the granting feature's default
    u8 per;        // recharge of the free castings
    u8 cast_level; // level of the free casting, 0 = lowest
    bool slots;    // may also be cast with spell slots
    bool at_will;
    num uses;      // number of free castings
    def_id pool;   // ... or the resource they are taken from
    bool self_only;
    code_ref when; // the grant works only while this holds
} spell_grant;

enum choice_kind : u8 {
    CH_SKILL, CH_EXPERTISE, CH_TOOL, CH_LANGUAGE, CH_FEAT, CH_OPTION, CH_CANTRIP, CH_SPELL,
    CH_ABILITY, CH_MASTERY, CH_DAMAGE, CH_SAVE, CH_SUBCLASS, CH_SPELLBOOK,
    CH_PROFICIENCY, // skills and tools in any combination; recorded as CH_SKILL or CH_TOOL
    CH_FORM,        // stat blocks to change into
    CH_KNOWN,       // one of the cantrips already known through the class
    CH_COMPONENT = 32, // not a choice: a durable costly spell component the caster has bought
};
enum choice_renew : u8 { RENEW_NEVER, RENEW_LEVEL, RENEW_LONG_REST, RENEW_REST };

typedef struct choice_def {
    enum choice_kind kind;
    enum choice_renew renew;
    u8 feat_cat;            // CH_FEAT: feat category, 0xFF = any
    u8 spell_min, spell_max; // CH_SPELL: level range
    bool always;            // chosen spells are always prepared
    bool at_will;           // ... and need no slot at their lowest level
    bool from_book;         // only spells in the class's spellbook
    bool ritual;            // only rituals
    u32 need;               // CH_KNOWN: action_flag bits the cantrip must have
    u8 free_per;            // ... and can be cast once without a slot per this period
    u8 amount;              // CH_ABILITY: increase per pick
    u8 cap;                 // CH_ABILITY: maximum score, default 20
    u8 swap;                // picks that may be exchanged at each renewal
    u32 wprops;             // CH_MASTERY: required weapon properties
    str_id key;             // stable identifier, also the decision prompt
    num count;              // how many picks the character should have at the current level
    u64 mask;               // enum kinds: allowed indices
    SLICE(def_id) options;  // definition kinds: allowed entries
    def_id list;            // CH_SPELL / CH_CANTRIP: class spell list, 0 = any
    def_id first;           // taken without asking; only later replacements are a choice
    code_ref where;         // CH_FORM: which stat blocks qualify, tested on `form`
} choice_def;

typedef struct effect_def {
    effect_cat cat;
    u8 cond_index;  // conditions: registry index
    u8 max_stacks;  // > 0: cumulative levels (Exhaustion)
    u8 n_params, n_vars;
    u8 min_level;   // features/feats: required level
    u8 feat_cat;    // feats: category
    bool magical;
    bool repeatable;
    bool multi;     // several instances may coexist and all apply
    bool keep;      // reapplying keeps the older instance
    bool endures;   // a spell sustained for its full duration goes on until it is dispelled
    bool fleeting;  // its own scripts may end it
    bool secret;    // not shown to players
    bool innate;    // every creature has it: a rule of the world rather than a feature
    u8 save_when;   // save_timing bits
    u8 save_abilities;
    u8 save_needed;  // successes needed to end (default 1)
    code_ref save_dc;
    code_ref exposure; // what happens to a creature that comes into contact: poisons, contagions
    u64 conditions; // conferred while active (closure over implied conditions)
    u8 lead;        // 1 + index of the condition that all the rest hangs on: "while Charmed, ..."; 0 = none
    flagset flags;
    u64 hook_mask[HOOK_WORDS];
    SLICE(modifier) mods;
    SLICE(hook) hooks;
    duration dur;
    flagset stats;      // statistics that it or its conditions modify: bits by stat_id
    code_ref active;    // the whole effect is dormant while this is false
    bool fickle;        // ... which may happen at any time
    code_ref requires;  // prerequisite (feats, invocations)
    code_ref var_init[EFFECT_VARS];
    var_decl vars[EFFECT_VARS];
    SLICE(def_id) actions;
    SLICE(def_id) resources;
    SLICE(def_id) grants; // further effects that come with this one
    SLICE(spell_grant) spells;
    SLICE(choice_def) choices;
    SLICE(def_id) lists; // class lists that also count as the list of the class granting this
    bool shines;
    num light_bright, light_dim; // radius in feet
    str_id requires_text;
} effect_def;

typedef struct area_spec {
    enum area_shape shape;
    bool from_self;     // origin is the actor
    num size;           // radius / side / length in feet
    num width;          // line width, cylinder/wall height
    i16 thick;          // wall thickness
} area_spec;

typedef struct target_spec {
    enum target_kind kind;
    enum relation rel;   // who qualifies / who is affected inside an area
    bool repeat;         // one target may be chosen several times
    bool must_see;
    bool held_inside;    // creatures inside another one can be reached as well
    bool unlimited;      // any number of targets
    bool optional;       // nobody at all will do as well
    bool or_point;       // a point in space will do as well
    bool exact;          // that very point, even if something is in the way
    bool ground;         // points: on a surface
    bool include_self;   // areas: the actor may be affected
    bool not_self;       // somebody else, besides what `rel` demands
    u8 max_size;         // largest size affected, 0xFF = any
    i16 spread;          // targets must be within this many feet of each other, 0 = no limit
    num count;
    code_ref filter;     // with `it`
    area_spec area;
} target_spec;

typedef struct dmg_term {
    dice_t dice;
    code_ref code;
} dmg_term;

typedef struct extra_damage {
    dmg_term what;
    code_ref when;
} extra_damage;

typedef struct multi_group {
    SLICE(def_id) options;
    num count;
} multi_group;

typedef struct monster_spell {
    def_id spell;
    u8 uses;  // per day, 0 = at will
    u8 level; // 0 = lowest
    bool self_only;
} monster_spell;

enum action_flag : u32 {
    AF_MAGIC = 1u << 0,     // is a Magic action
    AF_UTILIZE = 1u << 1,
    AF_UNIVERSAL = 1u << 2, // available to every creature
    AF_ATTACK = 1u << 3,    // part of the Attack action (monster attacks)
    AF_MULTI = 1u << 4,     // Multiattack
    AF_NO_ACT_CHECK = 1u << 5, // usable while Incapacitated
    AF_VERBAL = 1u << 6,
    AF_HAND = 1u << 7,      // needs a free hand
    AF_HIDDEN = 1u << 8,    // not offered, only invoked by scripts
    AF_LAIR_ONLY = 1u << 9,
    AF_TURN_ONLY = 1u << 10,
    AF_BARE = 1u << 11,     // casts without any spell components
    AF_NO_COVER = 1u << 12,
    AF_SAVES = 1u << 13,     // its script calls for saving throws
    AF_DAMAGES = 1u << 14,   // ... deals damage
    AF_STRIKES = 1u << 15,   // ... makes attack rolls
    AF_OFFERED = 1u << 16,   // of a zone: anybody next to it may take it
};

typedef struct trigger_spec { // event a Reaction answers
    u8 hook;       // hook_id(event, role)
    code_ref when;
} trigger_spec;

enum attack_form : u8 { ATKF_NONE = 0, ATKF_MELEE = 1, ATKF_RANGED = 2, ATKF_BOTH = 3 };

constexpr i32 RANGE_TOUCH = -1;
constexpr i32 RANGE_UNLIMITED = INT32_MAX;

typedef struct action_def {
    enum cost_kind cost;
    u8 cost_n;       // legendary uses / feet of movement
    i32 minutes;     // COST_TIME
    u32 flags;       // action_flag
    enum usage_per per;
    u8 recharge;     // PER_RECHARGE: regained on d6 >= recharge
    num uses;        // PER_COOLDOWN: seconds until the next use
    u8 uses_lair;
    def_id shared_use; // usage is counted on this action instead
    def_id resource;
    num spend;
    num charges;       // item charges spent
    u8 charges_max;    // user may spend up to this many (0 = fixed)
    num range;         // feet; RANGE_TOUCH, RANGE_UNLIMITED
    i32 range_long;
    target_spec tgt;
    num dc;
    num to_hit;        // attack bonus of the use, instead of the user's spell attack bonus
    SLICE(trigger_spec) triggers;
    code_ref requires;
    str_id requires_text;
    code_ref use;
    u64 elements;      // types of damage its script names: what they do to the ground, whoever is hit
    // attacks
    enum attack_form form;
    num atk;           // attack bonus; absent = from ability and proficiency
    i16 reach;
    u32 wprops;
    SLICE(dmg_term) damage;
    SLICE(extra_damage) extra; // added to a hit when circumstances allow
    code_ref edge;     // Advantage while this holds
    code_ref on_hit, on_miss;
    // composites
    SLICE(multi_group) multi;
    SLICE(monster_spell) spells; // Spellcasting action
    u8 cast_ability;
    i8 cast_attack;
    def_id casts;       // the action casts this spell
    num cast_level;
} action_def;

enum component : u8 { COMP_V = 1, COMP_S = 2, COMP_M = 4 };

typedef struct spell_def {
    u8 level;
    u8 school;
    u8 components;
    bool ritual;
    bool consumed;
    str_id material;
    i32 material_cp;       // cost of the material component in copper
    SLICE(def_id) classes;
    duration dur;
    code_ref dur_up;       // duration in seconds as a function of slot level
    u8 no_conc_from;       // slot level from which concentration isn't needed, 0 = never
    action_def act;
} spell_def;

// What becomes of a surface or a cloud when something comes into contact with it.
typedef struct reaction {
    str_id element;   // fire, cold, water...
    bool stays;       // it doesn't change, only the script runs
    bool spreads;     // all of it that hangs together reacts, not only where it was touched
    def_id becomes;   // takes its place; 0 = nothing does
    def_id releases;  // rises above it
    i32 lasts;        // seconds; 0 = as long as what comes of it does by itself
    code_ref code;
} reaction;

typedef struct zone_def {
    area_spec area;
    enum relation rel;
    code_ref filter;       // which creatures it affects, with `who`
    bool fickle;           // ... which may change while they stay where they are
    u64 hook_mask[HOOK_WORDS];
    SLICE(hook) hooks;
    def_id inside;         // effect on creatures while inside
    u8 obscured;           // 0 none, 1 lightly, 2 heavily
    u8 difficult;          // feet of movement per foot: 2 = Difficult Terrain, 0 = no effect
    bool magic_dark;
    bool silence;
    bool blocks_move, blocks_sight, blocks_line;
    bool confines;         // the boundary can't be crossed in either direction
    bool expels;           // whoever doesn't fit inside completely is moved out when it appears
    bool stops_missiles;   // projectiles that cross it miss
    num wards;             // spells of this level or lower cast from outside have no effect inside
    bool bars_teleport;    // nothing teleports in (or out, if it confines)
    u8 teleport_save;      // ... unless this save succeeds: ability index + 1
    bool attached;         // moves with its creator
    bool antimagic;
    bool once_per_turn;    // each creature is affected at most once per turn
    bool dispel_dark;
    bool secret;           // unknown to the players until somebody discovers it
    u8 detect_skill;       // registry index of the skill that finds it with
    u8 detect_dc;          // ... a Search or Study action
    u8 cover;              // cover granted to creatures behind/inside
    i16 light_bright, light_dim; // radius around the zone's point
    u8 lit;                // the whole area is 2 dimly / 3 brightly lit
    u8 n_vars;
    code_ref var_init[EFFECT_VARS];
    var_decl vars[EFFECT_VARS];
    SLICE(def_id) actions; // actions the creator gains while it exists
    bool surface;          // covers the ground, wherever it has been spilled, instead of having a shape
    bool hazard;           // whoever looks for a way on its own keeps out of it
    str_id element;        // what it is made of, as far as others react to that
    i32 lasts;             // seconds, unless whoever makes it says something else
    def_id leaves;         // takes its place when its time is up
    SLICE(reaction) reactions;
    def_id section;        // a wall that can be breached: the object that stands for each of its sections
    u8 section_cells;      // ... and how many cells wide they are
    bool endures;          // a spell sustained for its full duration leaves it standing for good
} zone_def;

typedef struct trait_ref {
    def_id def;
    i32 args[4];
} trait_ref;

typedef struct skill_bonus {
    u8 skill;
    i8 bonus;
} skill_bonus;

typedef struct item_ref {
    def_id item;
    def_id base;
    i32 qty;
} item_ref;

typedef SLICE(item_ref) item_refs;

typedef struct monster_def {
    i8 size;
    u8 size_mask;     // sizes the stat block may be used with
    u8 ctype;
    SLICE(def_id) tags;
    str_id alignment;
    num ac;           // expressions let summoned creatures scale with the spell
    num hp_fixed;     // absent = roll or average `hp`
    dice_t hp;
    i16 hp_avg;
    i32 weight;       // pounds; 0 = as usual for its size
    i8 init_bonus;
    i8 init_score_bonus;
    bool hover;
    bool has_cr;
    i16 speed[MM_COUNT];
    u8 ability[MAX_ABILITIES];
    i8 save[MAX_ABILITIES]; // INT8_MIN = plain ability modifier
    SLICE(skill_bonus) skills;
    u64 resist, immune, vulnerable; // damage type masks
    u64 cond_immune;
    i16 darkvision, blindsight, tremorsense, truesight, telepathy;
    bool blind_beyond;
    i16 passive;
    u64 languages, understands;
    str_id language_note;
    i32 cr8;          // challenge rating times 8, so that 1/8 is representable
    i32 xp, xp_lair;
    i8 pb;
    u8 legendary, legendary_lair;
    bool is_object;
    i16 threshold;    // damage threshold
    SLICE(trait_ref) traits;
    SLICE(def_id) actions;
    item_refs gear;
} monster_def;

typedef struct item_cast {
    def_id spell;
    u8 level;      // 0 = lowest
    u8 charges;    // charges spent
    u8 charges_per_level; // extra charges per level above
    u8 max_level;
    i8 dc, attack; // 0 = the user's own
    u8 per;        // own usage limit instead of charges
    u8 uses;
    u8 area;       // feet, if the item changes the size of the spell's area
    bool self_only;
    code_ref filter; // only these creatures can be its targets
} item_cast;

typedef struct tool_use {
    str_id name;
    u8 dc;
} tool_use;

typedef struct item_def {
    enum item_cat cat;
    enum item_slot slot;
    enum rarity rarity;
    bool attune;
    bool cursed;
    bool consumable;
    bool stackable;
    bool two_items;  // pairs
    u8 supplies;     // what it is worth when a party makes camp, see the option rest_supplies
    bool focus_arcane, focus_druid, focus_holy, component_pouch;
    code_ref attune_req;
    str_id attune_text;
    i32 cost_cp;      // -1 = not for sale
    i32 weight;       // hundredths of a pound
    i32 bundle;       // units per purchase
    u8 base_cost, base_weight; // barding: multiples of the cost and weight of its base, 0 = not derived from it
    // weapon
    u32 wprops;
    dice_t damage, versatile;
    i16 range, range_long;
    u8 mastery;       // registry index + 1
    def_id ammo;
    i8 bonus;         // +1/+2/+3 to attack and damage, or AC
    // armor
    enum armor_cat armor;
    i8 ac, dex_cap;   // dex_cap: maximum Dexterity bonus, 127 = unlimited
    u8 str_req;
    bool stealth_dis;
    bool mithral;     // no Strength requirement, no Disadvantage on Stealth
    i32 don_s, doff_s;
    // magic-item base constraints
    u32 base_all, base_any;     // weapon property masks
    u8 base_armor;              // mask of armor_cat
    SLICE(def_id) base_items;
    // use
    i16 light_bright, light_dim;
    i16 hood;                   // Dim Light it sheds while its hood is down
    i32 burn_s;
    def_id fuel;                // what a lamp burns
    bool while_lit;             // works only while it burns
    i16 charges;                // the most it can hold
    dice_t charges_dice;        // charges of a newly found one, if random
    dice_t recharge;
    u8 recharge_per;
    bool recharge_all;
    bool destroy_on_empty;      // roll a d20 when the last charge is spent; destroyed on a 1
    bool used_up;               // destroyed with the last charge
    code_ref on_empty;          // anything else that happens then
    def_id effect; // active while equipped (and attuned, if required); slot `carried`: while owned
    def_id burden; // on whoever carries it, attuned or not
    SLICE(def_id) actions;
    SLICE(item_cast) casts;
    item_refs contents;
    i32 capacity;               // containers: hundredths of a pound
    // tools
    SLICE(tool_use) tool_uses;
    u8 tool_ability;
    def_id group;               // variants share a proficiency group
    SLICE(def_id) crafts;       // items this tool can make
    def_id mount;               // stat block for purchasable animals
} item_def;

typedef struct level_feature {
    u8 level;
    def_id feature;
} level_feature;

typedef struct column {
    str_id name;
    i16 v[20];
} column;

typedef struct equip_option {
    str_id key;
    i32 cp;
    item_refs items;
    SLICE(def_id) choice; // one of these as well (e.g. a chosen instrument)
} equip_option;

typedef SLICE(level_feature) level_features;
typedef SLICE(column) columns;
typedef SLICE(equip_option) equip_options;

typedef struct caster_spec {
    enum caster_kind kind;
    u8 ability;
    u8 prepare_when;   // choice_renew
    bool prepare_one;  // only one spell may be exchanged
    bool spellbook;
    bool ritual_book;  // may cast rituals from the book without preparing
    u8 cantrip_when;   // choice_renew: when one cantrip may be exchanged, by default with each level
    u8 focus;          // bit 0 arcane, 1 druidic, 2 holy, 3 instrument
    def_id list;       // class whose spell list is used
    str_id cantrips, prepared; // column names
} caster_spec;

typedef struct class_def {
    u8 hit_die;
    u8 primary;        // ability mask
    bool primary_all;  // every primary ability is needed to multiclass (otherwise any)
    u8 subclass_level;
    def_id proficiencies; // effect granting armor/weapon/save/tool proficiencies and skill picks
    def_id multiclass;    // reduced set for multiclassing into the class
    caster_spec caster;
    level_features features;
    columns columns;
    equip_options equipment;
    u8 standard_array[MAX_ABILITIES];
} class_def;

typedef struct subclass_def {
    def_id cls;
    level_features features;
    columns columns;
    caster_spec caster;
} subclass_def;

typedef struct species_def {
    u8 size_mask;
    i16 speed;
    u8 ctype;
    level_features features;
} species_def;

typedef struct background_def {
    u8 abilities;   // mask of the three abilities
    def_id feat;
    def_id proficiencies; // effect granting the skill and tool proficiencies
    equip_options equipment;
} background_def;

typedef struct table_row {
    i32 lo, hi;
    str_id text;
    def_id ref;
    dice_t qty;
    code_ref code;
} table_row;

typedef struct table_def {
    dice_t dice;
    SLICE(table_row) rows;
} table_def;

typedef struct terrain_def {
    bool blocks_move, blocks_sight, difficult, liquid, deep, climb, ice;
    bool smooth;      // the walls around it offer no holds
    bool earth;       // rubble, rock or dirt
    u8 cover;
    u8 obscured;
    i16 light;       // -1 inherits the map's ambient light
    def_id breaks;   // the object to strike in its place, 0 = nothing can break it
    u8 leaves;       // ... and the terrain that remains
    def_id surface;  // what lies there by nature: the water of a pond
    bool bottomless; // whoever falls in there is gone
} terrain_def;

typedef struct biome_def {
    u8 pace;         // 0 slow, 1 normal, 2 fast
    dice_t distance; // encounter distance in feet = roll * 10
    u8 forage_dc, navigate_dc, search_dc;
} biome_def;

typedef struct option_def {
    i32 value;       // default
    u8 index;        // position in the session option table
} option_def;

typedef struct resource_def {
    num max;
    num short_regain, long_regain; // absent = nothing on a Short / everything on a Long Rest
    bool short_all;
    bool dawn;
} resource_def;

typedef struct fn_def {
    code_ref code;
    vtype ret;
    u8 n_params;
    vtype params[8];
    str_id names[8];
    u8 optional;      // bit n: parameter n may be left out
    i64 defaults[8];
} fn_def;

typedef struct service_def {
    i32 cost_cp;
    str_id unit;
} service_def;

typedef struct vehicle_def {
    i32 cost_cp;
    i16 speed10;   // miles per hour times ten
    i16 crew, passengers;
    i32 cargo;     // pounds
    i16 ac, hp, threshold;
} vehicle_def;

typedef struct ability_def { u8 index; } ability_def;
typedef struct skill_def { u8 ability; } skill_def;

typedef struct school_def { u8 unused; } school_def;

typedef struct mastery_def {
    def_id effect; // hooks run while attacking with a weapon whose mastery is unlocked
} mastery_def;

// ---------------------------------------------------------------------------------------------
enum def_flag : u8 {
    DEFF_COMPILED = 1,
    DEFF_BUSY = 2,       // being compiled: detects inheritance cycles
    DEFF_NARRATIVE = 4,  // has effects the engine reports but the GM adjudicates
    DEFF_REPLACED = 8,
};

typedef struct defn {
    def_kind kind;
    u8 cat;         // effect_cat for K_EFFECT
    u8 flags;
    u8 index;       // enum kinds: registry index
    str_id id;      // fully qualified: "hold_person.held"
    str_id name;    // display name
    str_id text;    // optional description
    str_id source;  // where the rule comes from ("SRD 5.2.1 p. 131")
    def_id parent;  // enclosing definition
    void *data;     // <kind>_def
    SLICE(str_id) tags;
    // where the body lives, for the second compilation pass
    u32 file, pos, line;
    def_id extends;
} defn;

typedef struct source_file {
    str_id name;
    const char *text;
    u32 len;
} source_file;

typedef struct patch_ref { // `patch kind id { ... }`: applied on top of the definition
    def_id target;
    u32 file, pos, line;
} patch_ref;

typedef struct diagnostic {
    str_id file;
    u32 line, col;
    bool warning;
    str_id message;
} diagnostic;

typedef struct host_fn {
    str_id name, sig;
    dnd_host_fn fn;
    void *user;
} host_fn;

// Definitions the kernel itself needs to talk about; resolved once at link time.
#define WELL_KNOWN_LIST(X)                                                                         \
    X(EFFECT, blinded) X(EFFECT, charmed) X(EFFECT, deafened) X(EFFECT, exhaustion)                \
    X(EFFECT, frightened) X(EFFECT, grappled) X(EFFECT, incapacitated) X(EFFECT, invisible)        \
    X(EFFECT, paralyzed) X(EFFECT, petrified) X(EFFECT, poisoned) X(EFFECT, prone)                 \
    X(EFFECT, restrained) X(EFFECT, stunned) X(EFFECT, unconscious)                                \
    X(EFFECT, hidden) X(EFFECT, dying) X(EFFECT, knocked_out) X(EFFECT, readied) X(EFFECT, mounted) \
    X(ACTION, dash) X(ACTION, disengage) X(ACTION, dodge) X(ACTION, help) X(ACTION, hide)          \
    X(ACTION, ready) X(ACTION, attack)                                                             \
    X(EFFECT, casting) X(EFFECT, described)                                                        \
    X(DAMAGE, acid) X(DAMAGE, bludgeoning) X(DAMAGE, cold) X(DAMAGE, fire) X(DAMAGE, force)        \
    X(DAMAGE, lightning) X(DAMAGE, necrotic) X(DAMAGE, piercing) X(DAMAGE, poison)                 \
    X(DAMAGE, psychic) X(DAMAGE, radiant) X(DAMAGE, slashing) X(DAMAGE, thunder)                   \
    X(SKILL, acrobatics) X(SKILL, athletics) X(SKILL, perception) X(SKILL, stealth)                \
    X(SKILL, arcana) X(SKILL, survival)                                                            \
    X(ITEM, gold_piece) X(ITEM, herbalism_kit) X(ITEM, calligraphers_supplies)                     \
    X(ITEM, spell_scroll) X(ITEM, healing_potion) X(ITEM, rations)                                 \
    X(TERRAIN, floor) X(TERRAIN, wall)

typedef struct well_known {
#define X(k, n) def_id n;
    WELL_KNOWN_LIST(X)
#undef X
} well_known;

struct dnd_content {
    dnd_allocator alloc;
    arena mem;
    strpool strings;
    vec(defn) defs;          // [0] is a null sentinel
    vec(source_file) files;
    vec(patch_ref) patches;
    vec(diagnostic) diags;
    vec(u32) code;          // bytecode pool; [0] unused
    vec(u32) code_line;     // parallel: file << 20 | line, for runtime script errors
    vec(host_fn) host_fns;
    map64 symbols;          // (kind, str_id) -> def_id
    vec(def_id) by_kind[K_COUNT];
    vec(def_id) universal;  // actions every creature can take
    vec(def_id) innate;     // ... and effects every creature has
    bool reactive;          // there are surfaces or clouds that react to something
    def_id enum_def[K_COUNT][64]; // registry index -> definition, for enum kinds
    def_id conditions[64];  // condition index -> definition
    u32 n_conditions;
    u32 n_options;
    str_id wprop_name[32];  // weapon property bit -> its name in scripts
    well_known wk;
    u64 fingerprint;        // hash over all sources; identifies compatible saves
    u32 errors;
    bool oom;               // memory ran out while compiling: errors may only be consequences
    bool linked;
};

[[nodiscard]] static inline const defn *db_def(const dnd_content *db, def_id id)
{
    return &db->defs.data[id < db->defs.len ? id : 0];
}
[[nodiscard]] static inline const char *db_str(const dnd_content *db, str_id s)
{
    return str_get(&db->strings, s);
}
[[nodiscard]] static inline const char *db_name(const dnd_content *db, def_id id)
{
    return db_str(db, db_def(db, id)->name);
}
[[nodiscard]] static inline const char *db_id(const dnd_content *db, def_id id)
{
    return db_str(db, db_def(db, id)->id);
}
// Typed access; the caller guarantees the kind.
#define DB_GET(db, T, id) ((const T##_def *)db_def((db), (id))->data)
[[nodiscard]] static inline const effect_def *db_effect(const dnd_content *db, def_id id)
{
    return db_def(db, id)->data;
}
[[nodiscard]] static inline const action_def *db_action(const dnd_content *db, def_id id)
{
    return db_def(db, id)->data;
}
[[nodiscard]] static inline const spell_def *db_spell(const dnd_content *db, def_id id)
{
    return db_def(db, id)->data;
}
[[nodiscard]] static inline const zone_def *db_zone(const dnd_content *db, def_id id)
{
    return db_def(db, id)->data;
}
[[nodiscard]] static inline const item_def *db_item(const dnd_content *db, def_id id)
{
    return db_def(db, id)->data;
}
[[nodiscard]] static inline const monster_def *db_monster(const dnd_content *db, def_id id)
{
    return db_def(db, id)->data;
}

[[nodiscard]] static inline u8 db_index(const dnd_content *db, def_id id)
{
    return db_def(db, id)->index;
}
[[nodiscard]] static inline bool kind_is_enum(def_kind k) PURE_FN
{
    return k >= K_ABILITY && k <= K_TERRAIN;
}
[[nodiscard]] const char *kind_keyword(def_kind k);
[[nodiscard]] usize kind_size(def_kind k);

[[nodiscard]] def_id db_lookup(const dnd_content *db, def_kind kind, str_id id);
[[nodiscard]] def_id db_find(const dnd_content *db, def_kind kind, const char *id);
[[nodiscard]] status db_declare(dnd_content *db, def_kind kind, u8 cat, str_id id, def_id *out);
// Registers the definitions of a source file (first pass).
[[nodiscard]] status db_scan(dnd_content *db, u32 file);
[[nodiscard]] status db_link(dnd_content *db);
[[nodiscard]] bool db_has_tag(const dnd_content *db, def_id id, str_id tag);
[[nodiscard]] u64 conditions_of(const dnd_content *db, def_id effect); // the effect imposes these
// Value of a class/subclass table column at a class level (1..20).
[[nodiscard]] i32 db_column(const dnd_content *db, def_id cls, str_id name, i32 level);
