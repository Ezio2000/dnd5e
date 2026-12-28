// Script-visible vocabulary: value types, rule events and context fields.
//
// This file is the contract between content packs and the kernel. The compiler type-checks scripts
// against these tables, the VM reads fields through them, and tools/ generates the language
// reference from them, so the documentation can never drift from the implementation.
#pragma once

#include "content/enums.h"

// --- value types -----------------------------------------------------------------------------------------------------
// Every script value is one i64; types exist only at compile time.
enum vtype : u8 {
    VT_VOID,
    VT_INT,
    VT_BOOL,
    VT_DICE,  // packed dice expression (see dice.h)
    VT_DMG,   // dice expression with a damage type
    VT_ENT,   // creature or object id
    VT_ITEM,  // item instance id
    VT_EFF,   // effect instance id
    VT_ZONEI, // zone instance id
    VT_POINT, // packed map position
    VT_STR,   // interned string
    VT_LIST,  // list of entities
    VT_DMGS,  // list of typed dice
    VT_INTS,  // list of integers / definition references
    VT_UNTIL, // packed expiry
    VT_SIZE,  // size category
    VT_MODE,  // movement mode
    VT_ANYDEF,
    VT_VAR,   // contents of an effect variable: converts to whatever is needed
    VT_DEF = 64, // VT_DEF + def_kind: reference to a definition of that kind
};
typedef u8 vtype;
[[nodiscard]] static inline bool vt_is_def(vtype t) PURE_FN { return t >= VT_DEF; }
[[nodiscard]] static inline def_kind vt_kind(vtype t) PURE_FN { return (def_kind)(t - VT_DEF); }

// --- context capabilities: what a script may touch, depending on the event it handles --------------------------------
enum : u32 {
    CX_USE = 1u << 0,  // an action or spell is being performed
    CX_TEST = 1u << 1, // a D20 Test is in flight
    CX_ATK = 1u << 2,  // an attack is in flight (fields read as zero for non-attack damage)
    CX_DMG = 1u << 3,  // damage is being rolled or applied
    CX_HEAL = 1u << 4,
    CX_WHO = 1u << 5,  // turn or zone event: `who`
    CX_THAT = 1u << 6, // another effect is being applied or removed: `that`
    CX_MOVE = 1u << 7,
    CX_EFF = 1u << 8,  // running on behalf of an effect instance: `effect`, `source`
    CX_ZONE = 1u << 9, // running on behalf of a zone
    CX_IT = 1u << 10,  // candidate filter: `it`
    CX_FORM = 1u << 11, // choosing a stat block: `form`
    CX_ANSWER = 1u << 12, // not a context: the event can trigger actions such as Reactions
};

// --- rule events -----------------------------------------------------------------------------------------------------
// X(ENUM, "script_name", context, role0, role1, role2). `on <event>` binds to role0; other roles
// are selected with `as <role>`. Role "observer" means any other creature in the scene. The engine goes by this very
// table: who isn't named here never hears of an event, and what isn't marked CX_ANSWER can't be answered.
constexpr u32 EV_ROLES = 3;
#define EVENT_LIST(X)                                                                              \
    X(BEGIN, "begin", 0, "self", "", "")                                                           \
    X(END, "end", 0, "self", "", "")                                                               \
    X(TURN_START, "turn_start", CX_WHO | CX_ANSWER, "self", "source", "observer")                  \
    X(TURN_END, "turn_end", CX_WHO | CX_ANSWER, "self", "source", "observer")                      \
    X(ROUND_START, "round_start", 0, "self", "", "")                                               \
    X(COMBAT_START, "combat_start", 0, "self", "", "")                                             \
    X(COMBAT_END, "combat_end", 0, "self", "", "")                                                 \
    X(D20_ROLL, "d20_roll", CX_TEST | CX_ANSWER, "roller", "opponent", "observer")                 \
    X(D20_ROLLED, "d20_rolled", CX_TEST | CX_ANSWER, "roller", "opponent", "observer")             \
    X(INIT_ROLL, "init_roll", CX_TEST | CX_ANSWER, "self", "", "")                                 \
    X(INIT_ROLLED, "init_rolled", CX_TEST | CX_ANSWER, "self", "", "")                             \
    X(ATTACK_DECLARED, "attack_declared", CX_TEST | CX_ATK | CX_ANSWER, "attacker", "target", "observer") \
    X(ATTACK_ROLL, "attack_roll", CX_TEST | CX_ATK | CX_ANSWER, "attacker", "target", "observer")  \
    X(ATTACK_ROLLED, "attack_rolled", CX_TEST | CX_ATK | CX_ANSWER, "attacker", "target", "observer") \
    X(ATTACK_HIT, "attack_hit", CX_TEST | CX_ATK | CX_ANSWER, "attacker", "target", "observer")    \
    X(ATTACK_MISS, "attack_miss", CX_TEST | CX_ATK | CX_ANSWER, "attacker", "target", "observer")  \
    X(ATTACK_DONE, "attack_done", CX_TEST | CX_ATK | CX_DMG | CX_ANSWER, "attacker", "target", "observer") \
    X(SAVE_ROLL, "save_roll", CX_TEST | CX_ANSWER, "roller", "source", "observer")                 \
    X(SAVE_ROLLED, "save_rolled", CX_TEST | CX_ANSWER, "roller", "source", "observer")             \
    X(CHECK_ROLL, "check_roll", CX_TEST | CX_ANSWER, "roller", "opponent", "observer")             \
    X(CHECK_ROLLED, "check_rolled", CX_TEST | CX_ANSWER, "roller", "opponent", "observer")         \
    X(DEATH_ROLL, "death_roll", CX_TEST | CX_ANSWER, "self", "", "")                               \
    X(DEATH_ROLLED, "death_rolled", CX_TEST | CX_ANSWER, "self", "", "")                           \
    X(DAMAGE_ROLL, "damage_roll", CX_DMG | CX_ATK, "dealer", "target", "observer")                 \
    X(DAMAGE_ROLLED, "damage_rolled", CX_DMG | CX_ATK | CX_ANSWER, "dealer", "target", "observer") \
    X(TAKE_DAMAGE, "take_damage", CX_DMG | CX_ATK | CX_ANSWER, "target", "dealer", "observer")     \
    X(DAMAGED, "damaged", CX_DMG | CX_ATK | CX_ANSWER, "target", "dealer", "observer")             \
    X(UNHURT, "unhurt", CX_DMG | CX_ATK | CX_ANSWER, "target", "dealer", "observer")               \
    X(ZERO_HP, "zero_hp", CX_DMG | CX_ATK | CX_ANSWER, "target", "dealer", "observer")             \
    X(DEATH, "death", CX_DMG | CX_ATK | CX_ANSWER, "target", "dealer", "observer")                 \
    X(HEAL, "heal", CX_HEAL, "target", "healer", "observer")                                       \
    X(HEALED, "healed", CX_HEAL, "target", "healer", "observer")                                   \
    X(DECLARE, "declare", CX_USE, "actor", "", "")                                                 \
    X(USE, "use", CX_USE | CX_ANSWER, "actor", "target", "observer")                               \
    X(USED, "used", CX_USE | CX_ANSWER, "actor", "target", "observer")                             \
    X(CAST, "cast", CX_USE | CX_ANSWER, "actor", "target", "observer")                             \
    X(CASTED, "after_cast", CX_USE | CX_ANSWER, "actor", "target", "observer")                     \
    X(SPEND_SLOT, "spend_slot", CX_USE, "actor", "", "")                                           \
    X(APPLY, "apply", CX_THAT, "target", "source", "observer")                                     \
    X(GAINED, "gained", CX_THAT | CX_ANSWER, "target", "source", "observer")                       \
    X(LOST, "lost", CX_THAT, "target", "source", "observer")                                       \
    X(MOVED, "moved", CX_MOVE | CX_ANSWER, "mover", "", "observer")                                \
    X(MOVE_END, "move_end", CX_MOVE | CX_ANSWER, "mover", "", "observer")                          \
    X(FALL, "fall", CX_MOVE | CX_ANSWER, "mover", "", "observer")                                  \
    X(TURNED, "turned", CX_MOVE | CX_ANSWER, "mover", "", "observer")                              \
    X(DISPLACED, "displaced", CX_MOVE | CX_ANSWER, "mover", "", "observer")                        \
    X(APPEAR, "appear", CX_WHO, "zone", "", "")                                                    \
    X(ENTER, "enter", CX_WHO, "zone", "", "")                                                      \
    X(LEAVE, "leave", CX_WHO, "zone", "", "")                                                      \
    X(START_IN, "start_inside", CX_WHO, "zone", "", "")                                            \
    X(END_IN, "end_inside", CX_WHO, "zone", "", "")                                                \
    X(STEP_IN, "step_inside", CX_WHO, "zone", "", "")                                              \
    X(SHORT_REST, "short_rest", 0, "self", "", "")                                                 \
    X(LONG_REST, "long_rest", 0, "self", "", "")                                                   \
    X(BAD_REST, "bad_rest", 0, "self", "", "")                                                     \
    X(TEN_MINUTES, "ten_minutes", 0, "self", "", "")                                               \
    X(MIDNIGHT, "midnight", 0, "self", "", "")                                                     \
    X(HOUR, "hour", 0, "self", "", "")                                                             \
    X(DAWN, "dawn", 0, "self", "", "")                                                             \
    X(DAY, "day", 0, "self", "", "")

enum event_id : u8 {
#define X(n, s, c, a, b, d) EV_##n,
    EVENT_LIST(X)
#undef X
        EV_COUNT
};
typedef enum event_id event_id;

constexpr u32 HOOK_COUNT = EV_COUNT * EV_ROLES;
constexpr u32 HOOK_WORDS = (HOOK_COUNT + 63) / 64;
[[nodiscard]] static inline u32 hook_id(event_id ev, u32 role) PURE_FN { return ev * EV_ROLES + role; }

// --- context fields --------------------------------------------------------------------------------------------------
// X(ENUM, "name", type, required context, writable)
#define FIELD_LIST(X)                                                                              \
    X(SELF, "self", VT_ENT, 0, 0)                                                                  \
    X(SOURCE, "source", VT_ENT, 0, 0)                                                              \
    X(IT, "it", VT_ENT, CX_IT, 0)                                                                  \
    X(EFFECT, "effect", VT_EFF, CX_EFF, 0)                                                         \
    X(ZONE_SELF, "zone", VT_ZONEI, CX_ZONE, 0)                                                     \
    X(ITEM, "item", VT_ITEM, 0, 0)                                                                 \
    X(THING, "thing", VT_ENT, 0, 0)                                                                \
    X(SLOT, "slot", VT_INT, 0, 0)                                                                  \
    X(UP, "up", VT_INT, 0, 0)                                                                      \
    X(TIER, "tier", VT_INT, 0, 0)                                                                  \
    X(DC, "dc", VT_INT, 0, 0)                                                                      \
    X(SPELL_MOD, "spell_mod", VT_INT, 0, 0)                                                        \
    X(PB, "pb", VT_INT, 0, 0)                                                                      \
    X(LEVEL, "level", VT_INT, 0, 0)                                                                \
    X(CLASS_LEVEL, "class_level", VT_INT, 0, 0)                                                    \
    X(ROUND, "round", VT_INT, 0, 0)                                                                \
    X(NOW, "now", VT_INT, 0, 0)                                                                    \
    X(IN_COMBAT, "in_combat", VT_BOOL, 0, 0)                                                       \
    X(MY_TURN, "my_turn", VT_BOOL, 0, 0)                                                           \
    X(IN_LAIR, "in_lair", VT_BOOL, 0, 0)                                                           \
    X(FORCED, "forced", VT_BOOL, 0, 0) /* the creature is pushed or pulled at the moment */        \
    X(ACTOR, "actor", VT_ENT, CX_USE, 0)                                                           \
    X(TARGETS, "targets", VT_LIST, CX_USE, 0)                                                      \
    X(TARGET, "target", VT_ENT, 0, 0)                                                              \
    X(POINT, "point", VT_POINT, 0, 0)                                                              \
    X(SPELL, "spell", VT_DEF + K_SPELL, 0, 0)                                                      \
    X(ACTION, "action", VT_DEF + K_ACTION, CX_USE, 0)                                              \
    X(CAST_BY, "cast_by", VT_ENT, 0, 0)                                                            \
    X(CAST_SPELL, "cast_spell", VT_DEF + K_SPELL, 0, 0)                                            \
    X(CAST_SLOT, "cast_slot", VT_INT, 0, 0)                                                        \
    X(ALONE_TARGETED, "targets_only_me", VT_BOOL, 0, 0)                                            \
    X(BY_AREA, "by_area", VT_BOOL, 0, 0)                                                           \
    X(SLOT_EXPENDED, "slot_expended", VT_INT, CX_USE, 0)                                           \
    X(WITH_ACTION, "with_action", VT_BOOL, CX_USE, 0)                                              \
    X(WITH_MAGIC, "with_magic_action", VT_BOOL, CX_USE, 0)                                         \
    X(WITH_BONUS, "with_bonus_action", VT_BOOL, CX_USE, 0)                                         \
    X(USE_RANGE, "use_range", VT_INT, CX_USE, 0)                                                   \
    X(SPELL_SECONDS, "spell_seconds", VT_INT, CX_USE, 0)                                           \
    X(CHARGES_SPENT, "charges_spent", VT_INT, CX_USE, 0)                                           \
    X(IS_RITUAL, "is_ritual", VT_BOOL, CX_USE, 0)                                                  \
    X(SPELL_ABILITY, "spell_ability", VT_DEF + K_ABILITY, 0, 0)                                    \
    X(AS_CLASS, "as_class", VT_DEF + K_CLASS, 0, 0) /* the class whose spell this is */            \
    X(WITH_COMPONENTS, "with_components", VT_BOOL, CX_USE, 0)                                      \
    X(WITH_GESTURES, "with_gestures", VT_BOOL, CX_USE, 0)                                          \
    X(DEALS_DAMAGE, "deals_damage", VT_BOOL, CX_USE, 0)                                            \
    X(ROLLER, "roller", VT_ENT, CX_TEST, 0)                                                        \
    X(OPPONENT, "opponent", VT_ENT, CX_TEST, 0)                                                    \
    X(ABILITY, "ability", VT_DEF + K_ABILITY, CX_TEST, 0)                                          \
    X(SKILL, "skill", VT_DEF + K_SKILL, CX_TEST, 0)                                                \
    X(D20, "d20", VT_INT, CX_TEST, 0)                                                              \
    X(TOTAL, "total", VT_INT, CX_TEST, 0)                                                          \
    X(TARGET_NUMBER, "target_number", VT_INT, CX_TEST, 0)                                          \
    X(SUCCESS, "success", VT_BOOL, CX_TEST, 0)                                                     \
    X(HAS_ADV, "has_advantage", VT_BOOL, CX_TEST, 0)                                               \
    X(HAS_DIS, "has_disadvantage", VT_BOOL, CX_TEST, 0)                                            \
    X(VS_MAGIC, "vs_magic", VT_BOOL, CX_TEST, 0)                                                   \
    X(VS_SPELL, "vs_spell", VT_BOOL, CX_TEST, 0)                                                   \
    X(VS_CONCENTRATION, "vs_concentration", VT_BOOL, CX_TEST, 0)                                   \
    X(RELIES_ON_SIGHT, "relies_on_sight", VT_BOOL, CX_TEST, 0)                                     \
    X(RELIES_ON_HEARING, "relies_on_hearing", VT_BOOL, CX_TEST, 0)                                 \
    X(SOCIAL, "social", VT_BOOL, CX_TEST, 0)                                                       \
    X(TASK, "task", VT_DEF + K_TAG, CX_TEST, 0)                                                         \
    X(PROFICIENT, "proficient", VT_BOOL, CX_TEST, 0)                                               \
    X(ATTACKER, "attacker", VT_ENT, CX_ATK, 0)                                                     \
    X(WEAPON, "weapon", VT_ITEM, CX_ATK, 0)                                                        \
    X(AMMO, "ammo", VT_ITEM, CX_ATK, 0) /* piece of ammunition shot */                             \
    X(IS_ATTACK, "is_attack", VT_BOOL, CX_ATK, 0)                                                  \
    X(MELEE, "melee", VT_BOOL, CX_ATK, 0)                                                          \
    X(RANGED, "ranged", VT_BOOL, CX_ATK, 0)                                                        \
    X(WITH_WEAPON, "with_weapon", VT_BOOL, CX_ATK, 0)                                              \
    X(WITH_SPELL, "with_spell", VT_BOOL, CX_ATK, 0)                                                \
    X(UNARMED, "unarmed", VT_BOOL, CX_ATK, 0)                                                      \
    X(FINESSE, "finesse", VT_BOOL, CX_ATK, 0)                                                      \
    X(HEAVY, "heavy", VT_BOOL, CX_ATK, 0)                                                          \
    X(LIGHT, "light", VT_BOOL, CX_ATK, 0)                                                          \
    X(TWO_HANDS, "two_hands", VT_BOOL, CX_ATK, 0)                                                  \
    X(ONE_HAND, "one_hand", VT_BOOL, CX_ATK, 0)                                                    \
    X(THROWN, "thrown", VT_BOOL, CX_ATK, 0)                                                        \
    X(OPPORTUNITY, "opportunity", VT_BOOL, CX_ATK, 0)                                              \
    X(BY_ATTACK_ACTION, "by_attack_action", VT_BOOL, CX_ATK, 0) /* one of the attacks of that action */ \
    X(EXTRA_LIGHT, "extra_light", VT_BOOL, CX_ATK, 0)                                              \
    X(CRIT, "crit", VT_BOOL, CX_ATK, 0)                                                            \
    X(HIT, "hit", VT_BOOL, CX_ATK, 0)                                                              \
    X(WEAPON_TYPE, "weapon_type", VT_DEF + K_DAMAGE, CX_ATK, 0)                                    \
    X(ATTACK_ABILITY, "attack_ability", VT_DEF + K_ABILITY, CX_ATK, 0)                             \
    X(ATTACK_NO, "attack_number", VT_INT, CX_ATK, 0)                                               \
    X(ATTACK_DIE, "attack_die", VT_INT, CX_ATK, 0)                                                 \
    X(DEALER, "dealer", VT_ENT, CX_DMG, 0)                                                         \
    X(AMOUNT, "amount", VT_INT, 0, 0)                                                              \
    X(FROM_SPELL, "from_spell", VT_BOOL, CX_DMG, 0)                                                \
    X(FROM_MAGIC, "from_magic", VT_BOOL, CX_DMG, 0)                                                \
    X(BY_SPELL, "by_spell", VT_DEF + K_SPELL, 0, 0)                                                \
    X(FORCES_SAVE, "forces_save", VT_BOOL, CX_USE, 0)                                              \
    X(ADDS_TARGETS, "adds_targets", VT_BOOL, CX_USE, 0)                                            \
    X(FALLING, "falling", VT_BOOL, CX_DMG, 0)                                                      \
    X(OVERKILL, "overkill", VT_INT, CX_DMG, 0)                                                     \
    X(HEALER, "healer", VT_ENT, CX_HEAL, 0)                                                        \
    X(HEALING_SLOT, "healing_slot", VT_INT, CX_HEAL, 0)                                            \
    X(FORM, "form", VT_DEF + K_MONSTER, CX_FORM, 0)                                                \
    X(WHO, "who", VT_ENT, CX_WHO, 0)                                                               \
    X(THAT, "that", VT_EFF, CX_THAT, 0)                                                            \
    X(MOVER, "mover", VT_ENT, CX_MOVE, 0)                                                          \
    X(DISTANCE_FALLEN, "distance_fallen", VT_INT, CX_MOVE, 0)                                      \
    X(DISTANCE_MOVED, "distance_moved", VT_INT, CX_MOVE, 0) /* feet since the last time */

enum field_id : u8 {
#define X(n, s, t, c, w) F_##n,
    FIELD_LIST(X)
#undef X
        F_COUNT
};

// --- entity / item / definition properties: `target.hp`, `weapon.def`, `spell.level` ---------------------------------
// X(ENUM, "name", receiver type, result type)
#define PROP_LIST(X)                                                                               \
    X(E_HP, "hp", VT_ENT, VT_INT)                                                                  \
    X(E_MAX_HP, "max_hp", VT_ENT, VT_INT)                                                          \
    X(E_TEMP_HP, "temp_hp", VT_ENT, VT_INT)                                                        \
    X(E_AC, "ac", VT_ENT, VT_INT)                                                                  \
    X(E_LEVEL, "level", VT_ENT, VT_INT)                                                            \
    X(E_CR, "cr", VT_ENT, VT_INT)                                                                  \
    X(E_PB, "pb", VT_ENT, VT_INT)                                                                  \
    X(E_SPEED, "speed", VT_ENT, VT_INT)                                                            \
    X(E_SIZE, "size", VT_ENT, VT_SIZE)                                                             \
    X(E_TYPE, "type", VT_ENT, VT_DEF + K_CTYPE)                                                    \
    X(E_STR, "str", VT_ENT, VT_INT)                                                                \
    X(E_DEX, "dex", VT_ENT, VT_INT)                                                                \
    X(E_CON, "con", VT_ENT, VT_INT)                                                                \
    X(E_INT, "int", VT_ENT, VT_INT)                                                                \
    X(E_WIS, "wis", VT_ENT, VT_INT)                                                                \
    X(E_CHA, "cha", VT_ENT, VT_INT)                                                                \
    X(E_EXHAUSTION, "exhaustion", VT_ENT, VT_INT)                                                  \
    X(E_DEAD, "dead", VT_ENT, VT_BOOL)                                                             \
    X(E_BLOODIED, "bloodied", VT_ENT, VT_BOOL)                                                     \
    X(E_OBJECT, "is_object", VT_ENT, VT_BOOL)                                                      \
    X(E_PC, "is_pc", VT_ENT, VT_BOOL)                                                              \
    X(E_POINT, "point", VT_ENT, VT_POINT)                                                          \
    X(E_CONCENTRATING, "concentrating", VT_ENT, VT_BOOL)                                           \
    X(E_CONCENTRATION, "concentration", VT_ENT, VT_DEF + K_SPELL)                                  \
    X(E_INSPIRED, "inspired", VT_ENT, VT_BOOL)                                                     \
    X(E_MOVED, "moved_this_turn", VT_ENT, VT_INT)                                                  \
    X(E_HIT_DICE, "hit_dice", VT_ENT, VT_INT)                                                      \
    X(E_SUMMONER, "summoner", VT_ENT, VT_ENT)                                                      \
    X(E_ARMOR, "armor", VT_ENT, VT_INT)                                                            \
    X(E_SHIELD, "has_shield", VT_ENT, VT_BOOL)                                                     \
    X(E_FLYING, "flying", VT_ENT, VT_BOOL)                                                         \
    X(E_IN_WATER, "in_water", VT_ENT, VT_BOOL)                                                     \
    X(E_UNDERWATER, "underwater", VT_ENT, VT_BOOL)                                                 \
    X(E_SPELL_MOD, "spell_mod", VT_ENT, VT_INT)                                                    \
    X(E_SPELL_DC, "spell_dc", VT_ENT, VT_INT)                                                      \
    X(E_SPELL_ATTACK, "spell_attack", VT_ENT, VT_INT)                                              \
    X(E_IN_COMBAT, "in_combat", VT_ENT, VT_BOOL)                                                   \
    X(E_CR8, "cr8", VT_ENT, VT_INT)                                                                \
    X(E_WEIGHT, "weight", VT_ENT, VT_INT)                                                          \
    X(E_LOAD, "load", VT_ENT, VT_INT)                                                              \
    X(E_STAT_BLOCK, "stat_block", VT_ENT, VT_DEF + K_MONSTER)                                      \
    X(E_MOUNT, "mount", VT_ENT, VT_ENT)                                                            \
    X(I_BONUS, "bonus", VT_ITEM, VT_INT)                                                           \
    X(I_DAMAGE_TYPE, "damage_type", VT_ITEM, VT_DEF + K_DAMAGE)                                    \
    X(I_CHARGES, "charges", VT_ITEM, VT_INT)                                                       \
    X(I_DEF, "def", VT_ITEM, VT_DEF + K_ITEM)                                                      \
    X(I_MAGIC, "is_magic", VT_ITEM, VT_BOOL)                                                       \
    X(I_HOLDER, "holder", VT_ITEM, VT_ENT)                                                         \
    X(I_EQUIPPED, "equipped", VT_ITEM, VT_BOOL)                                                    \
    X(I_HOODED, "hooded", VT_ITEM, VT_BOOL)                                                        \
    X(F_SOURCE, "source", VT_EFF, VT_ENT)                                                          \
    X(F_TARGET, "target", VT_EFF, VT_ENT)                                                          \
    X(F_DEF, "def", VT_EFF, VT_DEF + K_EFFECT)                                                     \
    X(F_LEVEL, "level", VT_EFF, VT_INT)                                                            \
    X(F_MAGICAL, "is_magic", VT_EFF, VT_BOOL)                                                      \
    X(F_SPELL, "spell", VT_EFF, VT_DEF + K_SPELL)                                                  \
    X(F_DC, "dc", VT_EFF, VT_INT)                                                                  \
    X(F_STACKS, "stacks", VT_EFF, VT_INT)                                                          \
    X(Z_SOURCE, "source", VT_ZONEI, VT_ENT)                                                        \
    X(Z_POINT, "point", VT_ZONEI, VT_POINT)                                                        \
    X(Z_HOST, "host", VT_ZONEI, VT_ENT)                                                            \
    X(Z_SECRET, "secret", VT_ZONEI, VT_BOOL)                                                       \
    X(Z_SIZE, "size", VT_ZONEI, VT_INT) /* in feet */                                              \
    X(Z_LEVEL, "level", VT_ZONEI, VT_INT)                                                          \
    X(S_LEVEL, "level", VT_DEF + K_SPELL, VT_INT)                                                  \
    X(S_SCHOOL, "school", VT_DEF + K_SPELL, VT_DEF + K_SCHOOL)                                     \
    X(S_CONCENTRATION, "concentration", VT_DEF + K_SPELL, VT_BOOL)                                 \
    X(S_RITUAL, "ritual", VT_DEF + K_SPELL, VT_BOOL)                                               \
    X(S_COST, "cost", VT_DEF + K_SPELL, VT_INT) /* of its material component, in copper */         \
    X(M_CR, "cr", VT_DEF + K_MONSTER, VT_INT)                                                      \
    X(M_CR8, "cr8", VT_DEF + K_MONSTER, VT_INT)                                                    \
    X(M_SIZE, "size", VT_DEF + K_MONSTER, VT_SIZE)                                                 \
    X(M_TYPE, "type", VT_DEF + K_MONSTER, VT_DEF + K_CTYPE)                                        \
    X(M_HP, "hp", VT_DEF + K_MONSTER, VT_INT)                                                      \
    X(M_FLY, "fly_speed", VT_DEF + K_MONSTER, VT_INT)                                              \
    X(M_SWIM, "swim_speed", VT_DEF + K_MONSTER, VT_INT)

enum prop_id : u8 {
#define X(n, s, r, t) P_##n,
    PROP_LIST(X)
#undef X
        P_COUNT
};
