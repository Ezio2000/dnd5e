// Closed vocabularies shared by the content language and the rules kernel.
//
// Everything that a content pack may *extend* (damage types, skills, conditions, creature types...)
// is a registry entry in the database instead; the lists here name engine mechanisms, so adding an
// entry means the kernel learned something new. Each list is an X-macro: X(ENUM, "script_name", ...).
#pragma once

#include "base/base.h"

// --- definition kinds ------------------------------------------------------------------------------------------------
// X(name, "keyword", is_enum): enum kinds have at most 64 entries and are referred to by their
// small registry index so that sets of them fit into one 64-bit mask.
#define DEF_KIND_LIST(X)                                                                           \
    X(NONE, "", 0)                                                                                 \
    X(ABILITY, "ability", 1)                                                                       \
    X(SKILL, "skill", 1)                                                                           \
    X(DAMAGE, "damage_type", 1)                                                                    \
    X(SCHOOL, "school", 1)                                                                         \
    X(CTYPE, "creature_type", 1)                                                                   \
    X(LANGUAGE, "language", 1)                                                                     \
    X(MASTERY, "mastery", 1)                                                                       \
    X(TERRAIN, "terrain", 1)                                                                       \
    X(TAG, "tag", 0)                                                                               \
    X(RESOURCE, "resource", 0)                                                                     \
    X(EFFECT, "effect", 0)                                                                         \
    X(ACTION, "action", 0)                                                                         \
    X(ZONE, "zone", 0)                                                                             \
    X(SPELL, "spell", 0)                                                                           \
    X(ITEM, "item", 0)                                                                             \
    X(MONSTER, "monster", 0)                                                                       \
    X(CLASS, "class", 0)                                                                           \
    X(SUBCLASS, "subclass", 0)                                                                     \
    X(SPECIES, "species", 0)                                                                       \
    X(BACKGROUND, "background", 0)                                                                 \
    X(TABLE, "table", 0)                                                                           \
    X(OPTION, "option", 0)                                                                         \
    X(FN, "fn", 0)                                                                                 \
    X(SERVICE, "service", 0)                                                                       \
    X(VEHICLE, "vehicle", 0)                                                                       \
    X(BIOME, "biome", 0)

enum def_kind : u8 {
#define X(n, s, e) K_##n,
    DEF_KIND_LIST(X)
#undef X
        K_COUNT
};
typedef enum def_kind def_kind;

// --- effect categories: every one of these is a K_EFFECT definition --------------------------------------------------
#define EFFECT_CAT_LIST(X)                                                                         \
    X(EFFECT, "effect")                                                                            \
    X(CONDITION, "condition")                                                                      \
    X(FEATURE, "feature")                                                                          \
    X(TRAIT, "trait")                                                                              \
    X(FEAT, "feat")                                                                                \
    X(CURSE, "curse")                                                                              \
    X(CONTAGION, "contagion")                                                                      \
    X(POISON, "poison")                                                                            \
    X(HAZARD, "hazard")

enum effect_cat : u8 {
#define X(n, s) CAT_##n,
    EFFECT_CAT_LIST(X)
#undef X
        CAT_COUNT
};
typedef enum effect_cat effect_cat;

// --- creature sizes --------------------------------------------------------------------------------------------------
enum size_cat : i8 { SZ_TINY, SZ_SMALL, SZ_MEDIUM, SZ_LARGE, SZ_HUGE, SZ_GARGANTUAN };

// --- movement modes --------------------------------------------------------------------------------------------------
#define MOVE_MODE_LIST(X)                                                                          \
    X(WALK, "walk")                                                                                \
    X(CLIMB, "climb")                                                                              \
    X(SWIM, "swim")                                                                                \
    X(FLY, "fly")                                                                                  \
    X(BURROW, "burrow")

enum move_mode : u8 {
#define X(n, s) MM_##n,
    MOVE_MODE_LIST(X)
#undef X
        MM_COUNT,
    MM_ANY = MM_COUNT // as the creature likes
};

// --- numeric / roll statistics that modifiers can target -------------------------------------------------------------
// X(name, "script_name", selector kind). The selector narrows a modifier: `bonus save.dex 1`.
enum sel_kind : u8 { SEL_NONE, SEL_ABILITY, SEL_CHECK, SEL_DAMAGE, SEL_CONDITION, SEL_MODE, SEL_LANG,
                     SEL_WEAPON, SEL_ARMOR, SEL_ITEM, SEL_ATTACK };

#define STAT_LIST(X)                                                                               \
    X(ABILITY, "ability", SEL_ABILITY)                                                             \
    X(PB, "pb", SEL_NONE)                                                                          \
    X(AC, "ac", SEL_NONE)                                                                          \
    X(SPEED, "speed", SEL_MODE)                                                                    \
    X(MAX_HP, "max_hp", SEL_NONE)                                                                  \
    X(INIT, "init", SEL_NONE)                                                                      \
    X(ATTACK, "attack", SEL_ATTACK)                                                                \
    X(DAMAGE, "damage", SEL_ATTACK)                                                                \
    X(SAVE, "save", SEL_ABILITY)                                                                   \
    X(CHECK, "check", SEL_CHECK)                                                                   \
    X(D20, "d20", SEL_NONE)                                                                        \
    X(DEATH_SAVE, "death_save", SEL_NONE)                                                          \
    X(CONCENTRATION, "concentration", SEL_NONE)                                                    \
    X(SPELL_DC, "spell_dc", SEL_NONE)                                                              \
    X(SPELL_ATTACK, "spell_attack", SEL_NONE)                                                      \
    X(CRIT, "crit_range", SEL_ATTACK)                                                              \
    X(REACH, "reach", SEL_NONE)                                                                    \
    X(ATTACKS, "attacks", SEL_NONE)                                                                \
    X(DARKVISION, "darkvision", SEL_NONE)                                                          \
    X(BLINDSIGHT, "blindsight", SEL_NONE)                                                          \
    X(TREMORSENSE, "tremorsense", SEL_NONE)                                                        \
    X(TRUESIGHT, "truesight", SEL_NONE)                                                            \
    X(XRAY, "xray", SEL_NONE)              /* solid things within this range are transparent */    \
    X(TELEPATHY, "telepathy", SEL_NONE)                                                            \
    X(SIZE, "size", SEL_NONE)                                                                      \
    X(CARRY, "carry", SEL_NONE)                                                                    \
    X(PASSIVE, "passive", SEL_CHECK)                                                               \
    X(RESIST, "resist", SEL_DAMAGE)                                                                \
    X(VULNERABLE, "vulnerable", SEL_DAMAGE)                                                        \
    X(IMMUNE, "immune", SEL_DAMAGE)                                                                \
    X(IGNORE_RESIST, "ignore_resist", SEL_DAMAGE)                                                  \
    X(REDUCE, "reduce", SEL_DAMAGE)                                                                \
    X(COND_IMMUNE, "immune_condition", SEL_CONDITION)                                              \
    X(PROF_SKILL, "prof_skill", SEL_CHECK)                                                         \
    X(EXPERTISE, "expertise", SEL_CHECK)                                                           \
    X(HALF_PROF, "half_prof", SEL_CHECK)                                                           \
    X(PROF_SAVE, "prof_save", SEL_ABILITY)                                                         \
    X(PROF_WEAPON, "prof_weapon", SEL_WEAPON)                                                      \
    X(PROF_ARMOR, "prof_armor", SEL_ARMOR)                                                         \
    X(PROF_ITEM, "prof_item", SEL_ITEM)                                                            \
    X(LANGUAGE, "language", SEL_LANG)                                                              \
    X(MIN_D20, "min_d20", SEL_CHECK)                                                               \
    X(JUMP, "jump", SEL_NONE)                                                                      \
    X(OVERRUNS, "overruns", SEL_NONE)      /* moves through the spaces of creatures up to a size */ \
    X(BREATH, "breath", SEL_NONE)                                                                  \
    X(COVER, "cover", SEL_NONE)            /* it always has at least that: 1 half, 2 three-quarters */ \
    X(ATTUNEMENT, "attunement", SEL_NONE)                                                          \
    X(PREPARED, "prepared_spells", SEL_NONE)                                                       \
    X(CANTRIPS, "cantrips", SEL_NONE)                                                              \
    X(ATTACK_ABILITY, "attack_ability", SEL_ABILITY)                                               \
    X(CHECK_ABILITY, "check_ability", SEL_CHECK) /* these checks use another ability */            \
    X(WEAPON_DICE, "weapon_dice", SEL_NONE)                                                        \
    X(HIT_DIE, "hit_die_healing", SEL_NONE)

enum stat_id : u8 {
#define X(n, s, k) ST_##n,
    STAT_LIST(X)
#undef X
        ST_COUNT
};
typedef enum stat_id stat_id;

enum mod_op : u8 {
    MOP_ADD,       // bonus
    MOP_SET,       // set / alternative base value (highest wins)
    MOP_FLOOR,     // at least
    MOP_CAP,       // at most
    MOP_MUL,       // multiply by num/den, rounded down
    MOP_GRANT,     // set membership (proficiencies, resistances)
    MOP_ADV,       // advantage
    MOP_DIS,       // disadvantage
    MOP_FAIL,      // automatic failure
    MOP_SUCCEED,   // automatic success
};
typedef enum mod_op mod_op;

// --- behaviour flags -------------------------------------------------------------------------------------------------
// Boolean facts about a creature that the kernel consults directly.
#define FLAG_LIST(X)                                                                               \
    X(CANT_ACT, "cant_act")               /* no actions, Bonus Actions or Reactions */             \
    X(NO_REACTION, "no_reaction")                                                                  \
    X(NO_BONUS, "no_bonus_action")                                                                 \
    X(NO_CONCENTRATION, "no_concentration")                                                        \
    X(SPEED_ZERO, "speed_zero")           /* Speed is 0 and can't increase */                      \
    X(CANT_SPEAK, "cant_speak")                                                                    \
    X(CANT_SEE, "cant_see")                                                                        \
    X(CANT_HEAR, "cant_hear")                                                                      \
    X(DEVILS_SIGHT, "devils_sight")       /* Darkvision works in magical Darkness */               \
    X(CANT_CAST, "cant_cast")                                                                      \
    X(CRAWL, "crawl_only")                /* Prone: movement is crawling */                        \
    X(UNAWARE, "unaware")                                                                          \
    X(INVISIBLE, "unseen")                /* can't be seen by normal sight */                      \
    X(CANT_APPROACH, "cant_approach_source")                                                       \
    X(CANT_HARM, "cant_harm_source")                                                               \
    X(NO_OPPORTUNITY, "no_opportunity")   /* movement provokes no Opportunity Attacks */           \
    X(CANT_OPPORTUNITY, "cant_opportunity") /* can't make Opportunity Attacks */                   \
    X(IGNORE_DIFFICULT, "ignore_difficult")                                                        \
    X(HOVER, "hover")                                                                              \
    X(BREATHE_WATER, "breathe_water")                                                              \
    X(BREATHE_AIR_NOT, "cant_breathe_air")                                                         \
    X(NO_BREATH, "no_breath")                                                                      \
    X(WATER_WALK, "water_walk")                                                                    \
    X(SPIDER_CLIMB, "spider_climb")                                                                \
    X(EVASION, "evasion")                                                                          \
    X(NO_HEAL, "no_heal")                                                                          \
    X(NO_CRIT, "no_crit_against")                                                                  \
    X(INCORPOREAL, "incorporeal")         /* moves through creatures and objects */                \
    X(ETHEREAL, "ethereal")                                                                        \
    X(FREE_MOVE, "free_movement")         /* magic can't reduce Speed, paralyze or restrain */     \
    X(NO_DIVINATION, "no_divination")                                                              \
    X(NO_SLEEP, "no_sleep")               /* doesn't need sleep; Long Rest in 4 hours */           \
    X(MAX_HEAL, "maximize_healing")                                                                \
    X(IGNORE_LOADING, "ignore_loading")                                                            \
    X(CLOSE_RANGED, "no_close_range_penalty")                                                      \
    X(LONG_RANGED, "no_long_range_penalty")                                                        \
    X(IGNORE_COVER, "ignore_cover")                                                                \
    X(TWF, "two_weapon_fighting")         /* adds ability modifier to the Light extra attack */    \
    X(ARMOR_CAST, "cast_in_armor")                                                                 \
    X(WAR_CASTER, "somatic_with_hands_full")                                                       \
    X(CANT_MOVE_WILLINGLY, "cant_move")                                                            \
    X(CONTROLLED, "controlled")           /* the effect's source decides this creature's turns */  \
    X(ANTIMAGIC, "antimagic")                                                                      \
    X(SILENCED, "silenced")               /* no sound; Verbal components impossible */             \
    X(NO_TELEPORT, "no_teleport")                                                                  \
    X(SHARED_SPACE, "shared_space")       /* may stop in another creature's space */               \
    X(ENTERABLE, "enterable")             /* others may enter its space */                         \
    X(FAST_CLIMB, "climb_free")                                                                    \
    X(LIMITED_ACTION, "one_action_or_bonus") /* Slow: action or Bonus Action, not both */          \
    X(ONE_ATTACK, "one_attack")           /* Slow: a single attack per turn */                     \
    X(MOVE_OR_ACT, "move_or_act")         /* may only move, act or take a Bonus Action */          \
    X(SIEGE, "siege")                     /* double damage to objects and structures */            \
    X(FALL_SAFE, "no_fall_damage")                                                                 \
    X(MAX_HP_SAFE, "max_hp_safe")         /* the Hit Point maximum can't be reduced */             \
    X(HEALED_MAX, "healed_to_maximum")    /* healing dice show their maximum for this creature */  \
    X(NO_ACTION, "no_action")             /* no actions, but Bonus Actions and Reactions */        \
    X(ONLY_DASH, "only_dash")             /* no actions but Dash and those its effects grant */    \
    X(NO_MAGIC_ACTION, "no_magic_action")                                                          \
    X(CANT_ATTACK, "cant_attack")                                                                  \
    X(CANT_BE_MOVED, "cant_be_moved")     /* neither pushed nor teleported */                      \
    X(SEES_INVISIBLE, "sees_invisible")   /* also into the Ethereal Plane */                       \
    X(SEES_ETHEREAL, "sees_ethereal")     /* 60 feet into the Ethereal Plane */                    \
    X(REVEALED, "revealed_to_source")     /* can't hide or be unseen from the effect's source */   \
    X(SEALED, "sealed")                   /* nothing passes in or out: Resilient Sphere */         \
    X(UNTARGETABLE, "untargetable")       /* nothing affects it from outside: a ghost in a body */ \
    X(NO_SHAPECHANGE, "no_shapechange")                                                            \
    X(INSIDE, "inside_source")            /* swallowed: Total Cover from everything outside */     \
    X(SHIELD_HOVERS, "shield_hovers")     /* the Shield takes up no hand */

enum flag_id : u8 {
#define X(n, s) FL_##n,
    FLAG_LIST(X)
#undef X
        FL_COUNT
};
typedef enum flag_id flag_id;

typedef struct flagset {
    u64 w[2];
} flagset;
static_assert(FL_COUNT <= 128);
[[nodiscard]] static inline bool flag_in(flagset s, flag_id f) PURE_FN
{
    return (s.w[f / 64] & bit64(f % 64)) != 0;
}
static inline void flag_add(flagset *s, flag_id f) { s->w[f / 64] |= bit64(f % 64); }
static inline void flags_merge(flagset *s, flagset more)
{
    s->w[0] |= more.w[0];
    s->w[1] |= more.w[1];
}

// --- targeting -------------------------------------------------------------------------------------------------------
enum target_kind : u8 {
    TGT_NONE,
    TGT_SELF,
    TGT_CREATURE,
    TGT_OBJECT,
    TGT_ANY,    // creature or object
    TGT_POINT,  // a point in space
    TGT_AREA,   // everything in an area of effect
    TGT_CORPSE, // a dead creature
    TGT_ITEM,   // an item the actor carries
    TGT_CELLS,  // caster-shaped set of cells (walls)
};

enum relation : u8 { REL_ANY, REL_ALLY, REL_ENEMY, REL_OTHER, REL_WILLING, REL_CHOSEN };

enum area_shape : u8 {
    AREA_NONE,
    AREA_SPHERE,
    AREA_CUBE,
    AREA_CONE,
    AREA_LINE,
    AREA_CYLINDER,
    AREA_EMANATION,
    AREA_WALL,
    AREA_RING, // a wall around a circle
    AREA_MAP,  // everything on the map: weather, temperature
};
#define AREA_NAMES "none", "sphere", "cube", "cone", "line", "cylinder", "emanation", "wall", "ring", "map"

// --- action economy --------------------------------------------------------------------------------------------------
enum cost_kind : u8 {
    COST_ACTION,
    COST_BONUS,
    COST_REACTION,
    COST_FREE,
    COST_ATTACK,    // replaces one attack of the Attack action
    COST_LEGENDARY,
    COST_MOVE,      // spends movement
    COST_TIME,      // minutes or longer
    COST_LAIR,
    COST_OBJECT,    // handling one thing is free on each turn, the next takes the Utilize action
};

enum usage_per : u8 { PER_NONE, PER_TURN, PER_ROUND, PER_SHORT, PER_LONG, PER_DAWN, PER_RECHARGE,
                      PER_COMBAT, PER_EVER, PER_DUSK, PER_COOLDOWN };

// --- casting progressions --------------------------------------------------------------------------------------------
enum caster_kind : u8 { CASTER_NONE, CASTER_FULL, CASTER_HALF, CASTER_PACT, CASTER_THIRD };

// --- item vocabulary -------------------------------------------------------------------------------------------------
enum item_cat : u8 {
    ITEM_GEAR,
    ITEM_WEAPON,
    ITEM_ARMOR,
    ITEM_SHIELD,
    ITEM_TOOL,
    ITEM_AMMO,
    ITEM_POTION,
    ITEM_SCROLL,
    ITEM_RING,
    ITEM_ROD,
    ITEM_STAFF,
    ITEM_WAND,
    ITEM_WONDROUS,
    ITEM_TREASURE,
    ITEM_MOUNT_GEAR,
};

#define SLOT_LIST(X)                                                                               \
    X(NONE, "none")                                                                                \
    X(MAIN, "main_hand")                                                                           \
    X(OFF, "off_hand")                                                                             \
    X(BOTH, "both_hands")                                                                          \
    X(ARMOR, "armor")                                                                              \
    X(HEAD, "head")                                                                                \
    X(EYES, "eyes")                                                                                \
    X(NECK, "neck")                                                                                \
    X(CLOAK, "cloak")                                                                              \
    X(BODY, "body")                                                                                \
    X(ARMS, "arms")                                                                                \
    X(HANDS, "hands")                                                                              \
    X(BELT, "belt")                                                                                \
    X(FEET, "feet")                                                                                \
    X(RING, "ring")                                                                                \
    X(ORBIT, "orbit")          /* circles its owner's head: up to three Ioun Stones */             \
    X(CARRIED, "carried")

enum item_slot : u8 {
#define X(n, s) SLOT_##n,
    SLOT_LIST(X)
#undef X
        SLOT_COUNT
};

enum armor_cat : u8 { ARMOR_NONE, ARMOR_LIGHT, ARMOR_MEDIUM, ARMOR_HEAVY, ARMOR_SHIELD };

enum rarity : u8 { RARITY_NONE, RARITY_COMMON, RARITY_UNCOMMON, RARITY_RARE, RARITY_VERY_RARE,
                   RARITY_LEGENDARY, RARITY_ARTIFACT };

// Weapon property bits.
#define WPROP_LIST(X)                                                                              \
    X(MARTIAL, "martial")                                                                          \
    X(SIMPLE, "simple")                                                                            \
    X(MELEE, "melee")                                                                              \
    X(RANGED, "ranged")                                                                            \
    X(AMMUNITION, "ammunition")                                                                    \
    X(FINESSE, "finesse")                                                                          \
    X(HEAVY, "heavy")                                                                              \
    X(LIGHT, "light")                                                                              \
    X(LOADING, "loading")                                                                          \
    X(REACH, "reach")                                                                              \
    X(THROWN, "thrown")                                                                            \
    X(TWO_HANDED, "two_handed")                                                                    \
    X(VERSATILE, "versatile")                                                                      \
    X(IMPROVISED, "improvised")                                                                    \
    X(NATURAL, "natural")                                                                          \
    X(UNARMED, "unarmed")                                                                          \
    X(FIREARM, "firearm")                                                                          \
    X(TWO_HANDED_UNMOUNTED, "two_handed_unless_mounted")

enum wprop_bit : u8 {
#define X(n, s) WPB_##n,
    WPROP_LIST(X)
#undef X
        WPB_COUNT
};
#define X(n, s) constexpr u32 WP_##n = UINT32_C(1) << WPB_##n;
WPROP_LIST(X)
#undef X
