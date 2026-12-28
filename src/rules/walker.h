// What it takes to get from one place to the next: shared by those who look for a way (path.c on maps of cells, roam.c
// on free ones) and by whoever is on it (move.c).
#pragma once

#include "engine/session.h"

// What a creature brings to every step it takes and whatever could be in its way, looked up once.
typedef struct obstacle {
    point pos;
    i32 n;        // cells across
    bool solid;   // can't be passed
    bool slows;
    bool perilous; // can be entered, but nobody would unless told to
} obstacle;
typedef struct zone_edge {
    area_inst area;
    i32 difficult;
    bool blocks, confines, inside;
    bool perilous; // like above
} zone_edge;
typedef struct walker {
    enum grid_kind grid;
    i32 n;        // cells across
    u32 cells;    // that it takes up
    bool ghost, water_walk, fast_climb, sure_footed, crawls, ice_walk, earth_glide;
    bool swims, climbs;
    bool careful; // looks for a way on its own
    bool wary;    // ... and around fire, acid and the like
    bool drags;   // a creature held in a grapple: every foot costs one more
    obstacle *obst;
    zone_edge *edges;
    u32 n_obst, n_edges;
    void *mem;
    usize bytes;
} walker;

[[nodiscard]] status walker_open(session *s, ent *e, walker *w);
void walker_close(session *s, walker *w);
// `mode` is how the creature wants to move; the step may have to be paid with another speed. On free maps a step leads
// to a cell a foot further on, and `length` says by how much it makes the way longer.
[[nodiscard]] step_info step_cost(session *s, const walker *w, point from, point to, enum move_mode mode, i32 length);

// Places still to be looked at, in the order of what the way over them costs at least.
typedef struct frontier {
    i32 *rank;       // by node
    u32 *heap, *slot; // nodes, and where in the heap each of them is, counted from 1
    u32 n;
} frontier;
void frontier_put(frontier *f, u32 node); // a new one, or one that has moved up in rank
[[nodiscard]] u32 frontier_take(frontier *f);

// --- free maps -------------------------------------------------------------------------------------------------------
// The straight way from one place to another, walked a foot at a time. Those who don't keep to the ground change their
// height evenly on it.
typedef struct stretch {
    point from, to;
    i32 steps;
    i32 length; // parts of a foot
} stretch;
[[nodiscard]] stretch stretch_to(point from, point to, bool on_foot);
[[nodiscard]] point stretch_at(const stretch *t, i32 i);  // after so many steps
[[nodiscard]] i32 stretch_step(const stretch *t, i32 i);  // what the i-th one adds to the length

[[nodiscard]] status roam_search(session *s, ent *e, point dest, i32 within, enum move_mode mode, i32 feet, bool wary,
                                 point *out, u32 cap, u32 *n, i32 *cost);
[[nodiscard]] status roam_reach(session *s, ent *e, enum move_mode mode, i32 feet, reach_map *out);
