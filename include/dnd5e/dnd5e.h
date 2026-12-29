// dnd5e — a pure-logic D&D 5e (SRD 5.2.1) rules engine. Public C API.
//
// The implementation is C23; this header deliberately stays within C99/C++11 so that any
// frontend toolchain can include it. The engine performs no I/O, reads no clock, spawns no threads
// and has no global state: commands go in, events and decision requests come out.
#ifndef DND5E_H
#define DND5E_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DND_VERSION_MAJOR 1
#define DND_VERSION_MINOR 0
#define DND_VERSION_PATCH 0

#if defined(DND_SHARED) && defined(__GNUC__)
#define DND_API __attribute__((visibility("default")))
#else
#define DND_API
#endif

// -------------------------------------------------------------------------------------------------
// Status codes. Zero is success, DND_PENDING asks for dnd_answer(), negatives are refusals/errors.
// A failed command never changes the game state.
// -------------------------------------------------------------------------------------------------
typedef int32_t dnd_status;

#define DND_STATUS_LIST(X)                                                                         \
    X(OK, 0, "ok")                                                                                 \
    X(PENDING, 1, "pending")                                                                       \
    X(E_ARG, -1, "bad_argument")                                                                   \
    X(E_NOMEM, -2, "out_of_memory")                                                                \
    X(E_CAPACITY, -3, "capacity")                                                                  \
    X(E_PARSE, -4, "parse_error")                                                                  \
    X(E_LINK, -5, "link_error")                                                                    \
    X(E_STATE, -6, "wrong_state")                                                                  \
    X(E_NOT_FOUND, -7, "not_found")                                                                \
    X(E_SCRIPT, -8, "script_error")                                                                \
    X(E_LIMIT, -9, "limit_exceeded")                                                               \
    X(E_FORMAT, -10, "bad_format")                                                                 \
    X(E_VERSION, -11, "version_mismatch")                                                          \
    X(E_NOT_TURN, -20, "not_your_turn")                                                            \
    X(E_NO_ACTION, -21, "no_action")                                                               \
    X(E_NO_BONUS, -22, "no_bonus_action")                                                          \
    X(E_NO_REACTION, -23, "no_reaction")                                                           \
    X(E_NO_MOVEMENT, -24, "no_movement")                                                           \
    X(E_INCAPACITATED, -25, "incapacitated")                                                       \
    X(E_RANGE, -26, "out_of_range")                                                                \
    X(E_NO_SIGHT, -27, "no_line_of_sight")                                                         \
    X(E_BLOCKED, -28, "blocked")                                                                   \
    X(E_TARGET, -29, "invalid_target")                                                             \
    X(E_NO_SLOT, -30, "no_spell_slot")                                                             \
    X(E_NO_USES, -31, "no_uses_left")                                                              \
    X(E_COMPONENT, -32, "missing_component")                                                       \
    X(E_REQUIREMENT, -33, "requirement_not_met")                                                   \
    X(E_NOT_PREPARED, -34, "spell_not_prepared")                                                   \
    X(E_HANDS, -35, "hands_full")                                                                  \
    X(E_MONEY, -36, "not_enough_money")                                                            \
    X(E_ALREADY, -37, "already")                                                                   \
    X(E_ATTUNEMENT, -38, "attunement")                                                             \
    X(E_AMMO, -39, "no_ammunition")                                                                \
    X(E_DEAD, -40, "dead")

enum {
#define X(name, value, text) DND_##name = value,
    DND_STATUS_LIST(X)
#undef X
};

// Stable machine-readable name of a status ("no_action", ...); never NULL.
DND_API const char *dnd_status_name(dnd_status s);

typedef struct dnd_content dnd_content; // rules and content database, immutable once linked
typedef struct dnd_session dnd_session; // one running game

// -------------------------------------------------------------------------------------------------
// Memory. One function covers allocate (ptr NULL), resize and free (new_size 0).
// -------------------------------------------------------------------------------------------------
typedef struct dnd_allocator {
    void *(*realloc)(void *user, void *ptr, size_t old_size, size_t new_size);
    void *user;
} dnd_allocator;

// Host-provided script function: args follow the declared signature; must be a pure function of its
// arguments, because commands are replayed after every player decision.
typedef dnd_status (*dnd_host_fn)(void *user, const int64_t *args, uint32_t count, int64_t *result);

typedef uint32_t dnd_id;  // entity, item, effect or zone handle; 0 = none
typedef uint32_t dnd_def; // definition in the content database; 0 = none

// The cells of a map are 5 feet wide: squares or hexagons. Each map has a grid of its own -- or none that anybody sees:
// on a free map creatures stand wherever they like, distances are measured in a straight line and bodies are round.
// Its places and heights are given in feet.
typedef enum dnd_grid {
    DND_GRID_SQUARE,
    DND_GRID_HEX,      // standing on a corner, in rows; the odd ones are shifted to the right by half a cell
    DND_GRID_HEX_FLAT, // lying on a side, in columns; the odd ones are shifted down by half a cell
    DND_GRID_FREE
} dnd_grid;

// A place on a map: column and row of a cell, z in 5-foot levels; on a free map all of them in feet, and a creature is
// where the middle of its body is. map 0 is "nowhere".
typedef struct dnd_point {
    int16_t x, y, z;
    uint8_t map;
    uint8_t corner; // areas of effect: centered on a corner of the cell instead of its middle. 1 = the low corner of a
                    // square or the upper one of a hexagon (if it lies flat the left one), 2 = its lower (right) one
} dnd_point;

// -------------------------------------------------------------------------------------------------
// Commands. Unused members stay zero; docs/api.md lists the parameters of every command.
// -------------------------------------------------------------------------------------------------
#define DND_COMMAND_LIST(X)                                                                        \
    /* setting the scene */                                                                        \
    X(ZONE, "zone")                     /* def=zone, point, dir, actor=source, a=seconds, b=dc */  \
    X(MAP, "map")                       /* point.map, a=width, b=height, def=terrain, c=light,     \
                                           d=grid (dnd_grid) */                                    \
    X(TERRAIN, "terrain")               /* def=terrain, path=cells, a=height, b=light,             \
                                           point.map=map of cells without one; c=1: path=two       \
                                           opposite corners of a rectangle, which rises by d feet  \
                                           or levels along dir (else from the first to the second);\
                                           targets=heights (d=0) or numbers of terrains (d=1) row  \
                                           by row, c=how many in each, point=the first */          \
    X(SPAWN, "spawn")                   /* def=monster, point, text=name, a=team, b=controller */  \
    X(CREATE_CHARACTER, "create_character") /* def=class, def2=species, text=name, point, a=team,  \
                                           b=controller, c=level, d=alignment (1..9: LG NG CG LN   \
                                           N CN LE NE CE), dir_x=extra wealth; presets answer the  \
                                           choices */                                              \
    X(PLACE, "place")                   /* actor, point */                                         \
    X(REMOVE, "remove")                 /* target */                                               \
    X(SET, "set")                       /* target, text=property, a=value */                       \
    X(OPTION, "option")                 /* text=option id, a=value */                              \
    X(FORCE_DICE, "force_dice")         /* targets=results of the next dice, none: forget them */  \
    /* combat */                                                                                   \
    X(START_COMBAT, "start_combat")     /* targets=participants, presets: surprised */             \
    X(END_COMBAT, "end_combat")                                                                    \
    X(JOIN_COMBAT, "join_combat")       /* target */                                               \
    X(END_TURN, "end_turn")             /* actor, if several creatures share their turns */        \
    X(FACE, "face")                     /* actor, point or dir */                                  \
    X(MOVE, "move")                     /* actor, point or path, a=mode (dnd_find_path), b=jump */ \
    X(ATTACK, "attack")                 /* actor, target, item or def, b=ammo item, a=mode         \
                                           bits: 1 two-handed 2 thrown 4 light 8 improvised */     \
    X(USE, "use")                       /* actor, def=action, targets, point, dir, item */         \
    X(CAST, "cast")                     /* actor, def=spell, a=slot level, b=ritual, item */       \
    X(READY, "ready")                   /* actor, def=action/spell (0 = movement), a=slot          \
                                           level, b=0 manual 1 approach 2 attack 3 cast 4 move,    \
                                           c=range, target=whom it waits for, text=trigger,        \
                                           item=weapon when the action is "attack" */              \
    X(TRIGGER_READY, "trigger_ready")   /* actor: the readied trigger occurs now; target,          \
                                           point=whom or where it strikes or moves */              \
    X(STAND, "stand")                                                                              \
    X(DROP_PRONE, "drop_prone")                                                                    \
    X(MOUNT, "mount")                   /* actor, target, a=1: a mount that ignores its rider */   \
    X(DISMOUNT, "dismount")                                                                        \
    X(LAND, "land")                                                                                \
    X(RELEASE, "release")               /* actor, target: let go of a grapple */                   \
    X(END_CONCENTRATION, "end_concentration")                                                      \
    X(DISMISS, "dismiss")               /* actor (0 = game master), item=effect id or a=zone id */ \
    /* equipment */                                                                                \
    X(GIVE_ITEM, "give_item")           /* target, def=item, def2=base, a=quantity, c=unidentified,\
                                           d=spell of a scroll */                                  \
    X(TRANSFER, "transfer")             /* actor, item, target (0 = drop), a=quantity */           \
    X(PICK_UP, "pick_up")               /* actor, item */                                          \
    X(STOW, "stow")                     /* actor, item, a=container (0 = take out), b=quantity */  \
    X(EQUIP, "equip")                   /* actor, item, a=slot */                                  \
    X(UNEQUIP, "unequip")               /* actor, item */                                          \
    X(ATTUNE, "attune")                 /* actor, item: next Short Rest; a=1: at once */           \
    X(END_ATTUNEMENT, "end_attunement") /* actor, item */                                          \
    X(IDENTIFY, "identify")             /* actor, item: next Short Rest; a=1: at once */           \
    X(LIGHT_ITEM, "light_item")         /* actor, item, a=on/off */                                \
    X(BUY, "buy")                       /* actor, def=item, def2=base, a=quantity, d=spell */      \
    X(SELL, "sell")                     /* actor, item, a=quantity */                              \
    X(CRAFT, "craft")                   /* actor, def=item, targets=assistants, b=base */          \
    X(SCRIBE, "scribe")                 /* actor, def=spell */                                     \
    /* time and rest */                                                                            \
    X(SHORT_REST, "short_rest")         /* targets */                                              \
    X(LONG_REST, "long_rest")           /* targets, a=hours until interrupted (0 = none),          \
                                           b=review picks, c=goes on with an interrupted one */    \
    X(ADVANCE_TIME, "advance_time")     /* a=seconds */                                            \
    X(TRAVEL, "travel")                 /* targets, def=biome, a=pace, b=hours, c=road, d=forage,  \
                                           def2=vehicle, dir_x=special speed, dir_y=gallop */      \
    X(CONSUME, "consume")               /* actor, a=food tenths of a pound, b=water tenths */      \
    /* character growth */                                                                         \
    X(AWARD_XP, "award_xp")             /* targets, a=amount (split) */                            \
    X(LEVEL_UP, "level_up")             /* actor, def=class; a=1 ignores experience points */      \
    X(PREPARE, "prepare")               /* actor, def=class, targets=spells */                     \
    X(COPY_SPELL, "copy_spell")         /* actor, def=spell, item=scroll */                        \
    X(INSPIRE, "inspire")               /* target: grant Heroic Inspiration */                     \
    /* adjudication */                                                                             \
    X(CHECK, "check")                   /* actor, text=skill/ability/tool, a=dc, b=adv, c=1        \
                                           sight 2 hearing, def=aiding tool, def2=other ability,   \
                                           d=tag such as "climb", point=place looked at, target */ \
    X(SAVE, "save")                     /* actor, text=ability, a=dc, b=adv, def=effect to         \
                                           avert, target=who forces it */                          \
    X(DAMAGE, "damage")                 /* target, text=dice expression, def=damage type, actor */ \
    X(HEAL, "heal")                     /* target, text=dice expression, actor */                  \
    X(APPLY, "apply")                   /* target, def=effect, a=seconds, b=dc, actor=source */    \
    X(UNAPPLY, "unapply")               /* target, def=effect */                                   \
    X(EXPOSE, "expose")                 /* target, def=poison, contagion..., a=level, b=dc, actor */ \
    X(KILL, "kill")                     /* target, actor=killer */                                 \
    X(REVIVE, "revive")                 /* target, a=hit points */                                 \
    X(TELEPORT, "teleport")             /* target, point */                                        \
    X(PUSH, "push")                     /* target, actor or point=origin, a=feet, < 0 pulls */     \
    X(ROLL, "roll")                     /* actor, text=dice expression */                          \
    X(ROLL_TABLE, "roll_table")         /* actor, def=table */

typedef enum dnd_command_type {
    DND_CMD_NONE,
#define X(name, text) DND_CMD_##name,
    DND_COMMAND_LIST(X)
#undef X
    DND_CMD_COUNT
} dnd_command_type;

// Answers prepared in advance, matched against the prompt key of a decision. `value` is parsed the
// way dnd_call() parses answers: names, numbers or a comma-separated list of them. A question that
// comes up several times gets the answers between semicolons in turn, then always the last one.
typedef struct dnd_preset {
    const char *prompt;
    const char *value;
} dnd_preset;

typedef struct dnd_command {
    uint32_t type;
    dnd_id actor, target, item;
    dnd_def def, def2;
    int32_t a, b, c, d;
    int32_t dir_x, dir_y;
    dnd_point point;
    bool has_point;
    const char *text;
    const uint32_t *targets;
    uint32_t target_count;
    const dnd_point *path;
    uint32_t path_count;
    const dnd_preset *presets;
    uint32_t preset_count;
} dnd_command;

// -------------------------------------------------------------------------------------------------
// Decisions: the engine stops in the middle of a command and asks.
// -------------------------------------------------------------------------------------------------
#define DND_DECISION_LIST(X)                                                                       \
    X(CONFIRM, "confirm")       /* answer: 0 or 1 */                                               \
    X(OPTION, "option")         /* answer: indices into options, min..max of them */               \
    X(ENTITIES, "entities")     /* answer: entity ids out of options, min..max of them */          \
    X(POINT, "point")           /* answer: x, y, z [, corner] */                                   \
    X(DIRECTION, "direction")   /* answer: dx, dy (any nonzero vector); on hexagons dx counts half \
                                   cells and dy rows, if they lie flat dx columns and dy half cells */ \
    X(NUMBER, "number")         /* answer: a number in min..max */                                 \
    X(DICE, "dice")             /* answer: `min` results of a die with `max` sides */

typedef enum dnd_decision_kind {
    DND_DECIDE_NONE,
#define X(name, text) DND_DECIDE_##name,
    DND_DECISION_LIST(X)
#undef X
    DND_DECIDE_COUNT
} dnd_decision_kind;

typedef struct dnd_option {
    const char *label; // stable identifier or display text
    dnd_def def;
    dnd_id entity;
    dnd_id item;
    int64_t value;
} dnd_option;

typedef struct dnd_decision {
    uint32_t serial;      // position within the command, starting at 1
    uint32_t kind;        // dnd_decision_kind
    dnd_id entity;        // creature the decision is made for
    uint32_t controller;  // player responsible for it; 0 = game master
    const char *prompt;   // stable key, e.g. "use_reaction"
    dnd_def def;          // rule element that asks (spell, feature, ...)
    dnd_id subject;       // creature the question is about, if any
    int32_t min, max;
    bool repeat;          // the same option may be picked more than once
    const dnd_option *options;
    uint32_t option_count;
    dnd_point origin;     // points and directions: measured from here; always an acceptable point
    int32_t range;        // feet
    bool in_sight;        // points: the creature has to see the place
    uint32_t area_shape;  // preview of the area of effect, dnd_area_shape
    int32_t area_size, area_width;
} dnd_decision;

// Optional inline decision maker (AI, tests): writes up to `cap` values and returns DND_OK, or
// returns DND_PENDING to let the host answer later through dnd_answer().
typedef dnd_status (*dnd_decide_fn)(void *user, const dnd_decision *d, int64_t *values,
                                    uint32_t cap, uint32_t *count);

typedef enum dnd_area_shape {
    DND_AREA_NONE, DND_AREA_SPHERE, DND_AREA_CUBE, DND_AREA_CONE, DND_AREA_LINE,
    DND_AREA_CYLINDER, DND_AREA_EMANATION, DND_AREA_WALL, DND_AREA_RING
} dnd_area_shape;

// -------------------------------------------------------------------------------------------------
// Events: what happened, in order. Member kinds: E entity, D definition, N number, B flag,
// S string, P point, I item.
// -------------------------------------------------------------------------------------------------
#define DND_EVENT_LIST(X)                                                                          \
    X(ENTITY_ADDED, entity_added, DND_E(who) DND_S(name) DND_P(at))                                \
    X(ENTITY_REMOVED, entity_removed, DND_E(who))                                                  \
    X(COMBAT_STARTED, combat_started, DND_N(participants))                                         \
    X(COMBAT_ENDED, combat_ended, DND_N(rounds))                                                   \
    X(INITIATIVE, initiative, DND_E(who) DND_N(total) DND_B(surprised))                            \
    X(ROUND_STARTED, round_started, DND_N(round))                                                  \
    X(TURN_STARTED, turn_started, DND_E(who) DND_N(round))                                         \
    X(TURN_ENDED, turn_ended, DND_E(who))                                                          \
    X(D20_TEST, d20_test, DND_S(kind) DND_E(who) DND_E(against) DND_D(ability) DND_D(skill)        \
      DND_N(d20) DND_N(other) DND_N(advantage) DND_N(total) DND_N(target_number) DND_B(success)    \
      DND_B(revised))                                                                              \
    X(DICE, dice, DND_S(purpose) DND_E(who) DND_N(sides) DND_N(bonus) DND_N(total))                \
    X(ATTACK, attack, DND_E(attacker) DND_E(target) DND_I(weapon) DND_N(total) DND_N(ac)           \
      DND_N(cover) DND_B(hit) DND_B(critical))                                                     \
    X(DAMAGE, damage, DND_E(target) DND_E(dealer) DND_D(damage_type) DND_N(amount) DND_N(rolled)   \
      DND_N(temp_absorbed) DND_N(hp) DND_B(resisted) DND_B(vulnerable) DND_B(immune)               \
      DND_B(critical))                                                                             \
    X(HEALING, healing, DND_E(target) DND_E(healer) DND_N(amount) DND_N(hp))                       \
    X(HP_CHANGED, hp_changed, DND_E(target) DND_N(hp))                                             \
    X(TEMP_HP, temp_hp, DND_E(target) DND_N(amount))                                               \
    X(DOWNED, downed, DND_E(who))                                                                  \
    X(STABILIZED, stabilized, DND_E(who))                                                          \
    X(DIED, died, DND_E(who) DND_E(killer))                                                        \
    X(REVIVED, revived, DND_E(who) DND_N(hp))                                                      \
    X(DEATH_SAVES, death_saves, DND_E(who) DND_N(successes) DND_N(failures))                       \
    X(EFFECT_GAINED, effect_gained, DND_E(who) DND_E(source) DND_D(effect) DND_N(effect_id)        \
      DND_N(seconds) DND_N(stacks))                                                                \
    X(EFFECT_LOST, effect_lost, DND_E(who) DND_D(effect) DND_N(effect_id))                         \
    X(CONDITION, condition, DND_E(who) DND_D(condition) DND_B(active))                             \
    X(CONCENTRATION, concentration, DND_E(who) DND_D(spell) DND_B(active))                         \
    X(ACTION, action, DND_E(who) DND_D(action) DND_S(cost) DND_I(with_item))                       \
    X(SPELL_CAST, spell_cast, DND_E(who) DND_D(spell) DND_N(level) DND_B(slot_spent)               \
      DND_B(ritual) DND_I(with_item))                                                              \
    X(SPELL_FAILED, spell_failed, DND_E(who) DND_D(spell) DND_S(reason))                           \
    X(MOVED, moved, DND_E(who) DND_P(from) DND_P(to) DND_N(cost) DND_S(mode))                      \
    X(TELEPORTED, teleported, DND_E(who) DND_P(from) DND_P(to))                                    \
    X(PUSHED, pushed, DND_E(who) DND_P(from) DND_P(to))                                            \
    X(FELL, fell, DND_E(who) DND_N(feet))                                                          \
    X(TURNED, turned, DND_E(who) DND_N(degrees)) /* looks there: clockwise from the east */        \
    X(ZONE_ADDED, zone_added, DND_N(zone) DND_D(zone_type) DND_E(source) DND_P(at) DND_S(shape)    \
      DND_N(size) DND_N(width) DND_N(dir_x) DND_N(dir_y))                                          \
    X(ZONE_MOVED, zone_moved, DND_N(zone) DND_P(at) DND_N(dir_x) DND_N(dir_y))                     \
    X(ZONE_REMOVED, zone_removed, DND_N(zone))                                                     \
    X(ZONE_BREACHED, zone_breached, DND_N(zone) DND_P(at) DND_N(size))                             \
    X(SURFACE, surface, DND_N(zone) DND_D(zone_type) DND_N(map))                                   \
        /* a zone that lies on the ground: `runs` are all the cells it covers from now on */       \
    X(FORM_CHANGED, form_changed, DND_E(who) DND_D(form))                                          \
    X(RESOURCE, resource, DND_E(who) DND_D(resource) DND_N(used) DND_N(maximum))                   \
    X(SPELL_SLOT, spell_slot, DND_E(who) DND_N(level) DND_N(left) DND_B(pact))                     \
    X(ITEM_GAINED, item_gained, DND_E(who) DND_I(gained) DND_D(item_type) DND_N(quantity))         \
    X(ITEM_LOST, item_lost, DND_E(who) DND_I(lost) DND_D(item_type) DND_N(quantity))               \
    X(ITEM_EQUIPPED, item_equipped, DND_E(who) DND_I(equipped) DND_S(slot))                        \
    X(ITEM_UNEQUIPPED, item_unequipped, DND_E(who) DND_I(unequipped))                              \
    X(ITEM_STOWED, item_stowed, DND_E(who) DND_I(stowed) DND_I(container))                         \
    X(ITEM_CHARGES, item_charges, DND_E(who) DND_I(charged) DND_N(charges))                        \
    X(ITEM_ATTUNED, item_attuned, DND_E(who) DND_I(attuned) DND_B(active))                         \
    X(ITEM_IDENTIFIED, item_identified, DND_E(who) DND_I(identified) DND_D(item_type))             \
    X(MONEY, money, DND_E(who) DND_N(change_cp) DND_N(total_cp))                                   \
    X(TIME_PASSED, time_passed, DND_N(seconds) DND_N(day) DND_N(second_of_day))                    \
    X(REST, rest, DND_E(who) DND_S(kind) DND_B(finished))                                          \
    X(XP_GAINED, xp_gained, DND_E(who) DND_N(amount) DND_N(total) DND_B(can_level_up))             \
    X(LEVEL_GAINED, level_gained, DND_E(who) DND_D(class_def) DND_N(class_level)                   \
      DND_N(character_level))                                                                      \
    X(FEATURE_GAINED, feature_gained, DND_E(who) DND_D(feature))                                   \
    X(CHOICE_MADE, choice_made, DND_E(who) DND_S(prompt) DND_D(chosen))                            \
    X(TABLE_ROLLED, table_rolled, DND_E(who) DND_D(table) DND_N(result) DND_S(text))               \
    X(CHECK_RESULT, check_result, DND_E(who) DND_S(purpose) DND_B(success) DND_N(margin))          \
    X(READIED, readied, DND_E(who) DND_D(action) DND_S(trigger))                                   \
    X(TRAVELED, traveled, DND_N(miles_tenths) DND_N(hours) DND_S(pace) DND_B(lost))                \
    X(CRAFTED, crafted, DND_E(who) DND_D(item_type) DND_N(days) DND_N(cost_cp))                    \
    X(DISCOVERED, discovered, DND_E(who) DND_I(zone) DND_D(zone_type)) /* a hidden trap */         \
    X(TERRAIN_CHANGED, terrain_changed,                                                            \
      DND_P(at) DND_N(size) DND_D(was) DND_D(terrain) DND_I(depth))                                \
        /* a square of `size` feet starting at `at` (each hexagon by itself) became `terrain` or   \
           sank by `depth` feet; on free maps only as far as it `was` of that kind */              \
    X(PRESET_IGNORED, preset_ignored, DND_E(who) DND_S(prompt)) /* it wasn't a legal answer */     \
    X(NOTE, note, DND_E(who) DND_S(key) DND_D(rule) DND_N(value))                                  \
    X(NARRATIVE, narrative, DND_E(who) DND_D(rule) DND_S(text))

typedef enum dnd_event_type {
    DND_EV_NONE,
#define X(upper, lower, fields) DND_EV_##upper,
    DND_EVENT_LIST(X)
#undef X
    DND_EV_COUNT
} dnd_event_type;

// One contribution to a roll or a total: "Bless +1d4 = 3".
typedef struct dnd_term {
    dnd_def def;       // rule element, or 0 with `label`
    const char *label;
    int32_t value;     // what it contributed
    int16_t dice, sides; // 0 for flat numbers; negative dice are subtracted
} dnd_term;

#define DND_E(n) dnd_id n;
#define DND_D(n) dnd_def n;
#define DND_N(n) int32_t n;
#define DND_B(n) bool n;
#define DND_S(n) const char *n;
#define DND_P(n) dnd_point n;
#define DND_I(n) dnd_id n;
#define X(upper, lower, fields) typedef struct dnd_ev_##lower { fields } dnd_ev_##lower;
DND_EVENT_LIST(X)
#undef X
#undef DND_E
#undef DND_D
#undef DND_N
#undef DND_B
#undef DND_S
#undef DND_P
#undef DND_I

typedef struct dnd_run {     // n cells side by side in a row
    int16_t x, y, n;
} dnd_run;

typedef struct dnd_event {
    uint32_t type;           // dnd_event_type
    uint32_t serial;         // position within the command
    dnd_def cause;           // rule element responsible, if any
    const dnd_term *terms;   // breakdown of the number involved
    uint32_t term_count;
    const uint8_t *rolls;    // individual die results
    uint32_t roll_count;
    const dnd_run *runs;     // the ground that something covers
    uint32_t run_count;
    union {
#define X(upper, lower, fields) dnd_ev_##lower lower;
        DND_EVENT_LIST(X)
#undef X
    } u;
} dnd_event;

// -------------------------------------------------------------------------------------------------
// Content database
// -------------------------------------------------------------------------------------------------
typedef struct dnd_diagnostic {
    const char *file;
    uint32_t line, column;
    bool warning;
    const char *message;
} dnd_diagnostic;

// The allocator is copied; pass NULL to use the platform default (malloc or, on wasm, a built-in
// heap). A NULL default is only available when the library was built with DND_DEFAULT_ALLOCATOR.
DND_API dnd_status dnd_content_create(const dnd_allocator *alloc, dnd_content **out);
DND_API void dnd_content_destroy(dnd_content *c);
// The text must stay alive until dnd_content_link() has returned. Later packs may patch earlier ones.
DND_API dnd_status dnd_content_add(dnd_content *c, const char *name, const char *text, size_t len);
DND_API dnd_status dnd_content_add_srd(dnd_content *c); // the bundled SRD 5.2.1 packs
// Bundled house rules on top of the SRD, for games that play like a computer role-playing game: surfaces that react,
// high ground, shoving and leaping as Bonus Actions, shared turns, camps... Add them after the SRD.
DND_API dnd_status dnd_content_add_bg3_house(dnd_content *c);
// Makes `name(...)` callable from scripts. `signature`: "a:int, target:ent -> bool".
DND_API dnd_status dnd_content_add_function(dnd_content *c, const char *name, const char *signature,
                                            dnd_host_fn fn, void *user);
DND_API dnd_status dnd_content_link(dnd_content *c); // DND_E_LINK: see the diagnostics
DND_API uint32_t dnd_content_diagnostic_count(const dnd_content *c);
DND_API dnd_diagnostic dnd_content_diagnostic(const dnd_content *c, uint32_t index);
// kind: "spell", "monster", "item", "effect", "action", "class", ... Returns 0 when unknown.
DND_API dnd_def dnd_content_find(const dnd_content *c, const char *kind, const char *id);
DND_API uint32_t dnd_content_count(const dnd_content *c, const char *kind);
DND_API dnd_def dnd_content_at(const dnd_content *c, const char *kind, uint32_t index);
DND_API const char *dnd_def_id(const dnd_content *c, dnd_def d);   // "hold_person"
DND_API const char *dnd_def_name(const dnd_content *c, dnd_def d); // "Hold Person"
DND_API const char *dnd_def_kind(const dnd_content *c, dnd_def d); // "spell"
DND_API const char *dnd_def_text(const dnd_content *c, dnd_def d); // description, may be ""

// -------------------------------------------------------------------------------------------------
// Sessions
// -------------------------------------------------------------------------------------------------
typedef struct dnd_config {
    dnd_allocator alloc;     // zero: inherit the content's allocator
    uint64_t seed;
    dnd_decide_fn decide;    // optional inline decision maker
    void *decide_user;
    // Initial table sizes, 0 = default. Tables grow on demand.
    uint32_t entities, items, effects, cells;
} dnd_config;

// `content` must be linked and must outlive the session.
DND_API dnd_status dnd_session_create(const dnd_content *content, const dnd_config *cfg, dnd_session **out);
DND_API void dnd_session_destroy(dnd_session *s);

// Runs a command. DND_OK: done. DND_PENDING: dnd_pending() holds a question, continue with
// dnd_answer(). Negative: refused, nothing changed, see dnd_last_error().
DND_API dnd_status dnd_submit(dnd_session *s, const dnd_command *c);
DND_API const dnd_decision *dnd_pending(const dnd_session *s); // NULL when nothing is pending
DND_API dnd_status dnd_answer(dnd_session *s, const int64_t *values, uint32_t count);
DND_API dnd_status dnd_cancel(dnd_session *s); // abandons the pending command, undoing all of it

// What would come of a command: nothing happens, but dnd_next_event() tells what would if everything went well for its
// actor and that side. Dice show their average, questions get the simplest answer, and enemies take every Opportunity
// Attack. dnd_chances() tells how likely each roll on the way is to turn out like that.
typedef struct dnd_chance {
    const char *kind;     // attack, save, check, ...
    dnd_id who, against;
    dnd_def cause;
    int32_t percent;      // of a success for whoever rolls
    int32_t advantage;    // 1, 0 or -1
    int32_t bonus, target_number;
} dnd_chance;
DND_API dnd_status dnd_preview(dnd_session *s, const dnd_command *command);
DND_API const dnd_chance *dnd_chances(const dnd_session *s, uint32_t *count); // valid until the next call

// Next event not handed out yet; events stay valid until the following submit/answer/cancel.
DND_API bool dnd_next_event(dnd_session *s, dnd_event *out);

typedef struct dnd_error {
    dnd_status status;
    const char *reason; // stable key such as "not_enough_movement"
    dnd_def def;
    dnd_id entity;
    int32_t value;
    const char *file;   // script errors only
    uint32_t line;
} dnd_error;
DND_API dnd_error dnd_last_error(const dnd_session *s);

// Saved games: portable between native and WebAssembly builds. A game may be saved while a decision
// is pending. dnd_save() with a NULL buffer reports the size needed. dnd_load() verifies what it is
// given; damaged files are refused and leave the running game alone.
DND_API dnd_status dnd_save(const dnd_session *s, void *buffer, size_t capacity, size_t *size);
DND_API dnd_status dnd_load(dnd_session *s, const void *data, size_t size);

// -------------------------------------------------------------------------------------------------
// Queries. Read-only and always available, also while a decision is pending.
// -------------------------------------------------------------------------------------------------
typedef struct dnd_entity {
    dnd_id id;
    const char *name;
    dnd_def monster, form, species, background;
    uint32_t team, controller;
    bool is_object, is_character, dead, stable, inspired, in_combat, flying;
    int32_t hp, max_hp, temp_hp, ac, level, proficiency_bonus;
    int32_t speed, movement_left; // feet; while in combat, what remains this turn
    int32_t ability[6], modifier[6];
    int32_t size;                 // 0 tiny .. 5 gargantuan
    int32_t exhaustion, death_successes, death_failures;
    uint64_t conditions;          // bit n: condition with registry index n, see dnd_condition_def()
    dnd_def concentration;        // spell being concentrated on
    dnd_point position;
    int32_t initiative;
    bool action_available, bonus_available, reaction_available;
    int32_t attacks_left;
    int64_t money_cp;
    int32_t xp;
} dnd_entity;

// Something a creature can do now or later: an action of its own, of an item or of its surroundings.
typedef struct dnd_action_info {
    dnd_def action;
    dnd_id item, object;     // where it comes from, 0 = the creature itself
    const char *cost;        // "action", "bonus", "reaction", "free", "attack", "legendary", "movement", "time"
    bool available;
    bool triggered;          // happens in answer to something; the engine asks at the right moment
    const char *reason;      // why it isn't available, "" if it is
    int32_t uses_left, uses_maximum; // -1 = without limit
} dnd_action_info;

typedef struct dnd_spell_info {
    dnd_def spell;
    int32_t level;
    const char *cost;
    bool available, triggered, ritual, concentration;
} dnd_spell_info;

// Both return the number of entries there are, which may exceed the capacity.
DND_API uint32_t dnd_list_actions(dnd_session *s, dnd_id creature, dnd_action_info *out, uint32_t capacity);
DND_API uint32_t dnd_list_spells(dnd_session *s, dnd_id creature, dnd_spell_info *out, uint32_t capacity);
// The cheapest way to a cell, or to within some feet of it. mode: 1 walk, 2 climb, 3 swim, 4 fly, 5 burrow, 0 as the
// creature likes: on foot, or through the air if it is there, wants to be there or has no other way.
// Returns the number of steps, 0 if there is no way; *cost is the movement it takes in feet.
DND_API uint32_t dnd_find_path(dnd_session *s, dnd_id creature, dnd_point to, int32_t within, uint32_t mode,
                               dnd_point *out, uint32_t capacity, int32_t *cost);
// The same, to within some feet (5 at least) of another creature: near enough to strike it.
DND_API uint32_t dnd_find_path_to(dnd_session *s, dnd_id creature, dnd_id target, int32_t within, uint32_t mode,
                                  dnd_point *out, uint32_t capacity, int32_t *cost);
DND_API dnd_status dnd_get_entity(dnd_session *s, dnd_id id, dnd_entity *out);
DND_API uint32_t dnd_list_entities(dnd_session *s, dnd_id *out, uint32_t capacity); // total count
DND_API dnd_def dnd_condition_def(const dnd_content *c, uint32_t index);
DND_API dnd_id dnd_current_turn(const dnd_session *s); // 0 outside combat, or if that creature is gone
DND_API int64_t dnd_now(const dnd_session *s);         // seconds since the campaign began
DND_API int32_t dnd_distance(dnd_session *s, dnd_id a, dnd_id b); // feet
DND_API bool dnd_can_see(dnd_session *s, dnd_id a, dnd_id b);
DND_API uint64_t dnd_state_hash(const dnd_session *s); // equal states have equal hashes

// -------------------------------------------------------------------------------------------------
// JSON interface: everything above through one function, for scripting languages and wasm.
// Request {"op":"attack","actor":1,"target":2,...}; response {"status":"ok","events":[...],...}.
// docs/api.md describes all operations. The returned text is NUL-terminated and stays valid until
// the next call on the same session.
// -------------------------------------------------------------------------------------------------
DND_API const char *dnd_call(dnd_session *s, const char *request, size_t len);

DND_API const char *dnd_version(void);

#ifdef __cplusplus
}
#endif

#endif // DND5E_H
