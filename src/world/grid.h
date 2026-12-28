// The shape of a map's cells: squares or hexagons. Whatever depends on it is decided here; the rules speak of cells,
// spaces, steps and directions and leave the coordinates alone.
//
// Cells are columns and rows on every grid. Hexagons stand on a corner, in rows of which the odd ones are shifted to
// the right by half a cell (GRID_HEX), or they lie on a side, in columns of which the odd ones are shifted down by half
// a cell (GRID_HEX_FLAT). The latter are the former with columns and rows exchanged: all reckoning is done for the
// former.
//
// Exact places are `spot`s in a plane with a scale of its own for each axis, chosen so that the middles of cells and
// their corners have whole coordinates. For squares both axes count half cells; for hexagons x counts half cells along
// a row and y thirds of the way to the next one, and dot() makes up for the difference.
//
// Directions are vectors [x, y] as one would point on the map. On hexagons x counts half cells and y rows (columns and
// half cells if they lie flat): [1, 0], [1, 1], [-1, 1], [-1, 0], [-1, -1] and [1, -1] lead to the neighbors of one
// that stands on a corner, [0, 1] runs between two of them.
#pragma once

#include "world/world.h"

[[nodiscard]] static inline enum grid_kind grid_of(const world *w, u8 map) { return map_info(w, map)->grid; }

// How far apart two stretches of cells or levels are; 0 = they overlap.
[[nodiscard]] static inline i32 gap_between(i32 a, i32 an, i32 b, i32 bn) PURE_FN
{
    return a + an <= b ? b - (a + an) + 1 : b + bn <= a ? a - (b + bn) + 1 : 0;
}

// --- cells -----------------------------------------------------------------------------------------------------------
[[nodiscard]] i32 hexes_between(enum grid_kind g, point a, i32 an, point b, i32 bn);
[[nodiscard]] point hex_of_space(enum grid_kind g, point p, u32 i);

// The space of a creature `n` cells across that stands at `p`: the square of cells from there to higher coordinates. On
// hexagons 1, 3, 7 or 12 cells: `p`; `p` with its neighbors to the right and below that; `p` and all around it; those
// three and all around them.
[[nodiscard]] static inline u32 space_size(enum grid_kind g, i32 n) PURE_FN
{
    return g == GRID_SQUARE ? (u32)(n * n) : n == 1 ? 1 : n == 2 ? 3 : n == 3 ? 7 : 12;
}
[[nodiscard]] static inline point space_cell(enum grid_kind g, point p, i32 n, u32 i) // the i-th cell of it
{
    p.corner = 0;
    if (n == 1)
        return p;
    if (g != GRID_SQUARE)
        return hex_of_space(g, p, i);
    p.x = (i16)(p.x + (i32)(i % (u32)n));
    p.y = (i16)(p.y + (i32)(i / (u32)n));
    return p;
}
[[nodiscard]] point space_with(enum grid_kind g, point cell, i32 n, u32 i); // where it stands if that is its i-th cell
// Steps from one space to another by the shortest route, whatever their heights; 0 = they overlap.
[[nodiscard]] static inline i32 steps_between(enum grid_kind g, point a, i32 an, point b, i32 bn)
{
    return g == GRID_SQUARE ? imax(gap_between(a.x, an, b.x, bn), gap_between(a.y, an, b.y, bn)) // diagonals included
                            : hexes_between(g, a, an, b, bn);
}
[[nodiscard]] static inline i32 cells_apart(enum grid_kind g, point a, point b) // the same for single cells
{
    return g == GRID_SQUARE ? imax(iabs(a.x - b.x), iabs(a.y - b.y)) : hexes_between(g, a, 1, b, 1);
}
[[nodiscard]] static inline bool spaces_meet(enum grid_kind g, point a, i32 an, point b, i32 bn)
{
    return g == GRID_SQUARE ? a.x < b.x + bn && b.x < a.x + an && a.y < b.y + bn && b.y < a.y + an
                            : hexes_between(g, a, an, b, bn) == 0;
}
[[nodiscard]] u32 cells_around(enum grid_kind g, point p, point out[8]);   // all that are one step away
[[nodiscard]] u32 cells_at_sides(enum grid_kind g, point p, point out[6]); // those that share a side with it
// The square of `n` cells across around a point; an even number reaches one cell further to the higher side. Hexagons
// belong to it if their middles do, or lie on its higher side.
[[nodiscard]] bool block_has(enum grid_kind g, point around, i32 n, point p);

// --- directions and lines --------------------------------------------------------------------------------------------
extern const i8 COMPASS[8][2]; // 0 north, clockwise
[[nodiscard]] i32 compass_of(enum grid_kind g, i32 dx, i32 dy); // the closest one
// So many steps in a compass direction; a zigzag where no neighbor lies there.
[[nodiscard]] point compass_step(enum grid_kind g, point p, i32 compass, i32 cells);
// From the middle of a space to that of a cell.
void direction_to(enum grid_kind g, point from, i32 n, point to, i32 *dx, i32 *dy);
[[nodiscard]] point ahead(enum grid_kind g, point p, i32 dx, i32 dy, i32 cells); // straight on; squares: one of 8 ways
void across(enum grid_kind g, i32 dx, i32 dy, i32 *px, i32 *py); // at a right angle, to where cross() is positive
[[nodiscard]] point on_the_way(enum grid_kind g, point a, point b, i32 i, i32 n); // the i-th of n steps from a to b
[[nodiscard]] point moved_alike(enum grid_kind g, point p, point from, point to); // as far and wide as that
// For hexagons: which of the six sides a step crosses, clockwise from the east, -1 if none; how many steps clockwise
// from the east a cell lies on the ring around another one, which is six times as long as it is wide.
[[nodiscard]] i32 side_crossed(enum grid_kind g, point from, point to);
[[nodiscard]] i32 place_on_ring(enum grid_kind g, point middle, point p);

// --- the plane -------------------------------------------------------------------------------------------------------
typedef struct spot {
    i32 x, y;
} spot;

// The middle of a cell or, with p.corner, one of its corners: the low one of a square; the first (1) or the last (2) of
// a hexagon, that is the upper or lower one (the left or right one if it lies flat). The others are its neighbors'.
[[nodiscard]] spot spot_of(enum grid_kind g, point p);
[[nodiscard]] u8 corner_named(enum grid_kind g, i64 v); // 0 if this kind of cell has no such corner
[[nodiscard]] point cell_of(enum grid_kind g, spot middle, u8 map);
[[nodiscard]] spot bearing(enum grid_kind g, i32 dx, i32 dy); // a direction in the plane
[[nodiscard]] static inline spot from_to(spot a, spot b) PURE_FN { return (spot){b.x - a.x, b.y - a.y}; }
[[nodiscard]] i32 sixths(spot v); // on hexagons: how many steps long it is, in sixths of a step

// With `d` a direction, dot(v, d)² / dot(d, d) is the square of how far `v` reaches along it, in units of which the
// square of half a cell takes unit2(). cross(v, d)² / dot(d, d) is the square of its distance from the line, in half
// cells.
[[nodiscard]] static inline i32 unit2(enum grid_kind g) PURE_FN { return g == GRID_SQUARE ? 1 : 3; }
[[nodiscard]] static inline i64 dot(enum grid_kind g, spot a, spot b) PURE_FN
{
    return (i64)unit2(g) * a.x * b.x + (i64)a.y * b.y;
}
[[nodiscard]] static inline i64 cross(spot a, spot b) PURE_FN { return (i64)a.x * b.y - (i64)a.y * b.x; }
