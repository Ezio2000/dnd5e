// Internals shared by the schema_*.c files: one property parser per definition kind.
#pragma once

#include "lang/compile.h"

// Appends to an arena-backed slice. Slices are copied on write, so definitions created with
// `extends` can share their parent's arrays safely.
[[nodiscard]] void *slice_grow_(cc *c, const void *p, u32 n, usize size, usize align,
                                const void *item);
#define slice_push(c, s, item)                                                                     \
    do {                                                                                           \
        void *grown_ = slice_grow_((c), (s)->p, (s)->n, sizeof *(s)->p,                            \
                                   alignof(typeof(*(s)->p)), (item));                              \
        if (grown_ != nullptr) {                                                                   \
            (s)->p = grown_;                                                                       \
            (s)->n++;                                                                              \
        }                                                                                          \
    } while (0)

// Runs `prop` for every property of a `{ ... }` body. `prop` returns false for unknown keys.
typedef bool (*prop_fn)(cc *c, sv key, void *data);
void parse_body(cc *c, prop_fn prop, void *data);

// `KEYWORD id ["Name"] [(args)] [extends x] { body }` or a plain reference `KEYWORD id [(args)]`.
[[nodiscard]] def_id parse_def_or_ref(cc *c, def_kind kind, i32 args[4]);
// Creates the hidden definition `<scope>.<suffix>` that collects inline properties.
[[nodiscard]] def_id implicit_def(cc *c, def_kind kind, u8 cat, const char *suffix);

[[nodiscard]] bool common_prop(cc *c, sv key);
[[nodiscard]] bool nested_prop(cc *c, sv key); // helper definitions: effect, zone, table, curse...
[[nodiscard]] bool effect_prop(cc *c, sv key, void *data);
[[nodiscard]] bool action_prop(cc *c, sv key, void *data);
[[nodiscard]] bool zone_prop(cc *c, sv key, void *data);
[[nodiscard]] bool may_change(const dnd_content *db, code_ref code); // the last code compiled
[[nodiscard]] bool spell_prop(cc *c, sv key, void *data);
[[nodiscard]] bool item_prop(cc *c, sv key, void *data);
[[nodiscard]] bool monster_prop(cc *c, sv key, void *data);
[[nodiscard]] bool class_prop(cc *c, sv key, void *data);
[[nodiscard]] bool subclass_prop(cc *c, sv key, void *data);
[[nodiscard]] bool species_prop(cc *c, sv key, void *data);
[[nodiscard]] bool background_prop(cc *c, sv key, void *data);
[[nodiscard]] bool table_prop(cc *c, sv key, void *data);
[[nodiscard]] bool terrain_prop(cc *c, sv key, void *data);
[[nodiscard]] bool resource_prop(cc *c, sv key, void *data);
[[nodiscard]] bool biome_prop(cc *c, sv key, void *data);
[[nodiscard]] bool vehicle_prop(cc *c, sv key, void *data);

void action_defaults(action_def *a, enum cost_kind cost);
void parse_duration(cc *c, duration *d);
void parse_area(cc *c, area_spec *a);
void parse_damage_terms(cc *c, action_def *a, u32 cx);
[[nodiscard]] enum usage_per parse_per(cc *c);
[[nodiscard]] u32 parse_event(cc *c, u32 *cx);
constexpr u32 MAX_EVENTS_PER_HOOK = 6;
[[nodiscard]] u32 parse_hooks(cc *c, u32 base_cx, hook out[MAX_EVENTS_PER_HOOK]);
void parse_vars(cc *c, var_decl *vars, code_ref *init, u8 *n);
void parse_proficiency(cc *c, sv what, effect_def *e); // what: skill, save, weapon, armor, tool
void parse_item_refs(cc *c, item_refs *out); // [dagger*2 arrow*20 rope]
[[nodiscard]] u32 parse_wprops(cc *c);
[[nodiscard]] i32 word_index(sv word, const char *const *names, u32 n); // -1 if absent
