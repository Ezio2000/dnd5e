// The geometry of squares, hexagons and free maps, compared with a plain model of it: cells are polygons in a plane,
// places are numbers with a fraction, neighbors are found by looking around. The engine may use none of that.
//   grid [--seed N] [--times N]
#include "base/rng.h"
#include "engine/session.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures, times = 1;
static rng dice;

static void check(bool ok, const char *what, int line)
{
    checks++;
    if (ok)
        return;
    if (failures++ < 20)
        fprintf(stderr, "tests/grid.c:%d: %s\n", line, what);
}
#define CHECK(...) check((__VA_ARGS__), #__VA_ARGS__, __LINE__)

static i32 between(i32 lo, i32 hi) { return lo + (i32)(rng_u32(&dice) % (u32)(hi - lo + 1)); }
static point somewhere(i32 lo, i32 hi)
{
    return (point){.x = (i16)between(lo, hi), .y = (i16)between(lo, hi), .map = 1};
}
static bool same(point a, point b) { return a.x == b.x && a.y == b.y; }
static point swapped(point p)
{
    const i16 x = p.x;
    p.x = p.y;
    p.y = x;
    return p;
}

// --- the model -------------------------------------------------------------------------------------------------------
constexpr double EPS = 1e-6;
constexpr double HALF_TURN = 3.14159265358979323846;
typedef struct place { // one cell is 1 wide
    double x, y;
} place;

static place middle(enum grid_kind g, point p)
{
    const double row = sqrt(3) / 2;
    return !is_hex(g)      ? (place){p.x, p.y}
           : g == GRID_HEX ? (place){p.x + (p.y % 2 != 0 ? 0.5 : 0), p.y * row}
                            : (place){p.x * row, p.y + (p.x % 2 != 0 ? 0.5 : 0)};
}
static double away(place a, place b) { return hypot(a.x - b.x, a.y - b.y); }
static double length(place v) { return hypot(v.x, v.y); }
static double turned(place a, place b) { return fabs(a.x * b.y - a.y * b.x) / (length(a) * length(b)); } // 0: parallel
static double distance_from_line(place a, place b, place p)
{
    return fabs((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x)) / away(a, b);
}
// How far outside a cell a place is; negative within.
static double outside(enum grid_kind g, point cell, place p)
{
    const place m = middle(g, cell);
    double most = -1;
    for (i32 i = 0; i < 6; i++) { // directions to the neighbors at its sides
        const double turn = !is_hex(g) ? i * HALF_TURN / 2 : (i + (g == GRID_HEX_FLAT ? 0.5 : 0)) * HALF_TURN / 3;
        most = fmax(most, (p.x - m.x) * cos(turn) + (p.y - m.y) * sin(turn) - 0.5);
    }
    return most;
}
// Which way a direction as the engine knows it points.
static place pointing(enum grid_kind g, i32 dx, i32 dy)
{
    const double row = sqrt(3) / 2;
    return !is_hex(g)      ? (place){dx, dy}
           : g == GRID_HEX ? (place){dx / 2.0, dy * row}
                            : (place){dx * row, dy / 2.0};
}

static i32 steps_by_foot(enum grid_kind g, point from, point to) // breadth first
{
    enum { SIDE = 64 };
    static u8 seen[SIDE][SIDE];
    static point line[SIDE * SIDE];
    static i32 far[SIDE * SIDE];
    memset(seen, 0, sizeof seen);
    line[0] = from;
    far[0] = 0;
    seen[from.y][from.x] = 1;
    for (u32 at = 0, n = 1; at < n; at++) {
        if (same(line[at], to))
            return far[at];
        point next[8];
        const u32 k = cells_around(g, line[at], next);
        for (u32 i = 0; i < k; i++) {
            const point q = next[i];
            if (q.x < 0 || q.y < 0 || q.x >= SIDE || q.y >= SIDE || seen[q.y][q.x])
                continue;
            seen[q.y][q.x] = 1;
            line[n] = q;
            far[n++] = far[at] + 1;
        }
    }
    return -1;
}

// --- cells and spaces ------------------------------------------------------------------------------------------------
static void test_cells(enum grid_kind g)
{
    for (i32 i = 0; i < 100 * times; i++) {
        const point p = somewhere(8, 40);
        point near[8];
        const u32 n = cells_around(g, p, near);
        CHECK(n == (g == GRID_SQUARE ? 8 : 6));
        u32 found = 0;
        for (i32 y = -3; y <= 3; y++)
            for (i32 x = -3; x <= 3; x++) {
                const point q = {.x = (i16)(p.x + x), .y = (i16)(p.y + y), .map = 1};
                const double d = away(middle(g, p), middle(g, q));
                bool listed = false;
                for (u32 k = 0; k < n; k++)
                    listed |= same(near[k], q);
                CHECK(listed == (d > EPS && d < (g == GRID_SQUARE ? 1.5 : 1 + EPS)));
                found += listed;
            }
        CHECK(found == n);
        point sides[6];
        const u32 m = cells_at_sides(g, p, sides);
        CHECK(m == (g == GRID_SQUARE ? 4 : 6));
        for (u32 k = 0; k < m; k++)
            CHECK(fabs(away(middle(g, p), middle(g, sides[k])) - 1) < EPS);
        const point q = somewhere(8, 40);
        CHECK(cells_apart(g, p, q) == steps_by_foot(g, p, q));
        CHECK(same(cell_of(g, spot_of(g, p), 1), p));
    }
}

static void test_spaces(enum grid_kind g)
{
    static const u32 taken[] = {0, 1, 3, 7, 12};
    for (i32 i = 0; i < 400 * times; i++) {
        const point a = somewhere(5, 30), b = somewhere(5, 30);
        const i32 an = between(1, 4), bn = between(1, 4);
        const u32 as = space_size(g, an), bs = space_size(g, bn);
        CHECK(as == (g == GRID_SQUARE ? (u32)(an * an) : taken[an]));
        i32 least = INT32_MAX;
        bool stands_there = false;
        for (u32 k = 0; k < as; k++) {
            const point p = space_cell(g, a, an, k);
            stands_there |= same(p, a);
            CHECK(same(space_with(g, p, an, k), a));
            CHECK(block_has(g, a, an, p) || g == GRID_SQUARE); // it fits into a cube of its size
            u32 beside = 0;
            for (u32 j = 0; j < as; j++) {
                const i32 d = cells_apart(g, p, space_cell(g, a, an, j));
                CHECK(j == k ? d == 0 : d > 0 && d < an); // all different, none too far from another one
                beside += d == 1;
            }
            CHECK(an == 1 || beside >= 2);
            for (u32 j = 0; j < bs; j++)
                least = imin(least, cells_apart(g, p, space_cell(g, b, bn, j)));
        }
        CHECK(stands_there);
        CHECK(steps_between(g, a, an, b, bn) == least && steps_between(g, b, bn, a, an) == least);
        CHECK(spaces_meet(g, a, an, b, bn) == (least == 0));
    }
}

static void test_blocks(enum grid_kind g)
{
    for (i32 n = 1; n <= 12; n++)
        for (u8 corner = 0; corner < (g == GRID_SQUARE ? 2 : 3); corner++) {
            point around = somewhere(20, 21);
            around.corner = corner;
            // The low side: half a cell before the middle one of an odd number, or of the lower half.
            const double low = corner != 0 ? -n / 2.0 : n % 2 == 0 ? -(n - 1) / 2.0 : -n / 2.0;
            place m = middle(g, around);
            const double off = g == GRID_SQUARE ? -0.5 * corner : (corner == 1 ? -1 : corner) / sqrt(3);
            m.x += g == GRID_HEX_FLAT || g == GRID_SQUARE ? (corner == 2 ? 1 / sqrt(3) : off) : 0;
            m.y += g == GRID_HEX || g == GRID_SQUARE ? (corner == 2 ? 1 / sqrt(3) : off) : 0;
            u32 inside = 0;
            for (i16 y = 0; y < 44; y++)
                for (i16 x = 0; x < 44; x++) {
                    const place p = middle(g, (point){.x = x, .y = y});
                    const double dx = p.x - m.x - low, dy = p.y - m.y - low;
                    const bool in = block_has(g, around, n, (point){.x = x, .y = y});
                    inside += in;
                    if (g == GRID_SQUARE && corner != 0 && n % 2 != 0)
                        continue; // an odd number of squares can't surround a corner
                    CHECK(in == (dx > EPS && dx < n + EPS && dy > EPS && dy < n + EPS));
                }
            if (g == GRID_SQUARE || (corner == 0 && n <= 5))
                CHECK(inside == (u32)(n * n));
            CHECK(fabs(inside * (g == GRID_SQUARE ? 1 : sqrt(3) / 2) - n * n) <= n); // as large as it should be
        }
}

// --- directions and lines --------------------------------------------------------------------------------------------
static void test_lines(enum grid_kind g)
{
    for (i32 i = 0; i < 1'000 * times; i++) {
        const point a = somewhere(0, 60), b = somewhere(0, 60);
        const i32 n = cells_apart(g, a, b);
        const place from = middle(g, a), to = middle(g, b);
        point last = a;
        for (i32 k = 1; k <= n; k++) {
            const point p = on_the_way(g, a, b, k, n);
            CHECK(cells_apart(g, last, p) == 1);
            CHECK(g == GRID_SQUARE || distance_from_line(from, to, middle(g, p)) < 1 / sqrt(3) + EPS);
            last = p;
        }
        CHECK(same(last, b));
        if (n == 0)
            continue;
        i32 dx = 0, dy = 0;
        const i32 wide = between(1, 4);
        direction_to(g, a, 1, b, &dx, &dy);
        place way = pointing(g, dx, dy), straight = {to.x - from.x, to.y - from.y};
        CHECK(turned(way, straight) < EPS && way.x * straight.x + way.y * straight.y > 0);
        if (g != GRID_SQUARE) // straight on for as far as one likes
            CHECK(same(ahead(g, a, dx, dy, n), b) && cells_apart(g, a, ahead(g, a, dx, dy, 3 * n)) == 3 * n);
        for (i32 k = 0; k < 6; k++) {
            const point p = ahead(g, a, dx, dy, k), q = ahead(g, a, dx, dy, k + 1);
            CHECK(cells_apart(g, p, q) == 1 && cells_apart(g, a, q) == k + 1);
        }
        // From the middle of a larger space
        place whole = {};
        for (u32 k = 0; k < space_size(g, wide); k++) {
            const place c = middle(g, space_cell(g, a, wide, k));
            whole.x += c.x / space_size(g, wide);
            whole.y += c.y / space_size(g, wide);
        }
        direction_to(g, a, wide, b, &dx, &dy);
        way = pointing(g, dx, dy);
        straight = (place){to.x - whole.x, to.y - whole.y};
        CHECK(length(straight) < EPS || turned(way, straight) < EPS);
        // At a right angle, to the side where cross() is positive
        i32 px, py;
        across(g, dx, dy, &px, &py);
        const place side = pointing(g, px, py);
        CHECK(fabs(side.x * way.x + side.y * way.y) < EPS * (length(way) * length(side) + 1));
        CHECK(cross(bearing(g, px, py), bearing(g, dx, dy)) >= 0);
        // The same displacement elsewhere
        const point c = somewhere(0, 60), d = moved_alike(g, c, a, b);
        CHECK(fabs(middle(g, d).x - middle(g, c).x - (to.x - from.x)) < EPS &&
              fabs(middle(g, d).y - middle(g, c).y - (to.y - from.y)) < EPS);
    }
}

static void test_compass(enum grid_kind g)
{
    for (i32 d = 0; d < 8; d++) {
        const place way = pointing(g, COMPASS[d][0], COMPASS[d][1]);
        CHECK(compass_of(g, COMPASS[d][0], COMPASS[d][1]) == d);
        CHECK(compass_of(g, 7 * COMPASS[d][0], 7 * COMPASS[d][1]) == d);
        for (i32 i = 0; i < 40; i++) {
            const point p = somewhere(20, 40);
            point last = p;
            for (i32 n = 1; n <= 9; n++) { // step by step or all at once, never far from the line
                const point q = compass_step(g, last, d, 1);
                CHECK(cells_apart(g, last, q) == 1 && same(q, compass_step(g, p, d, n)));
                CHECK(cells_apart(g, p, q) == n);
                const place from = middle(g, p), to = {from.x + way.x, from.y + way.y};
                CHECK(distance_from_line(from, to, middle(g, q)) < 0.5 + EPS);
                CHECK((middle(g, q).x - from.x) * way.x + (middle(g, q).y - from.y) * way.y > 0);
                last = q;
            }
            CHECK(same(compass_step(g, last, d, -9), p));
        }
    }
    for (i32 i = 0; i < 500; i++) { // the closest one by angle
        const i32 dx = between(-40, 40), dy = between(-40, 40);
        const place v = pointing(g, dx, dy);
        if (dx == 0 && dy == 0)
            continue;
        double best = -2, second = -2;
        i32 closest = 0;
        for (i32 d = 0; d < 8; d++) {
            const place way = pointing(g, COMPASS[d][0], COMPASS[d][1]);
            const double fit = (v.x * way.x + v.y * way.y) / length(v) / length(way);
            if (fit > best) {
                second = best;
                best = fit;
                closest = d;
            } else {
                second = fmax(second, fit);
            }
        }
        CHECK(compass_of(g, dx, dy) == closest || best - second < 1e-3);
    }
}

static void test_rings(enum grid_kind g)
{
    for (i32 i = 0; i < 20; i++) {
        const point m = somewhere(20, 30);
        for (i32 wide = 1; wide <= 9; wide++) {
            point at[54] = {};
            u32 found = 0;
            for (i16 y = 0; y < 50; y++)
                for (i16 x = 0; x < 50; x++) {
                    const point p = {.x = x, .y = y, .map = 1};
                    if (cells_apart(g, m, p) != wide)
                        continue;
                    const i32 k = place_on_ring(g, m, p);
                    CHECK(k >= 0 && k < 6 * wide);
                    at[k] = p;
                    found++;
                }
            CHECK(found == (u32)(6 * wide));
            for (i32 k = 0; k < 6 * wide; k++) // each once, one beside the other
                CHECK(cells_apart(g, m, at[k]) == wide && cells_apart(g, at[k], at[(k + 1) % (6 * wide)]) == 1);
        }
        point near[8];
        const u32 n = cells_around(g, m, near);
        i32 sides = 0;
        for (u32 k = 0; k < n; k++)
            sides |= 1 << side_crossed(g, m, near[k]);
        CHECK(sides == 63 && side_crossed(g, m, m) == -1);
    }
}

// Hexagons that lie flat are those that stand, with columns and rows exchanged.
static void test_flat(void)
{
    for (i32 i = 0; i < 2'000 * times; i++) {
        const point a = somewhere(-9, 40), b = somewhere(-9, 40), c = somewhere(-9, 40), A = swapped(a), B = swapped(b);
        const i32 an = between(1, 4), bn = between(1, 4), n = between(1, 12), k = between(0, 11), dx = between(-99, 99),
                  dy = between(-99, 99);
        CHECK(steps_between(GRID_HEX, a, an, b, bn) == steps_between(GRID_HEX_FLAT, A, an, B, bn));
        CHECK(same(space_cell(GRID_HEX_FLAT, A, 4, (u32)k), swapped(space_cell(GRID_HEX, a, 4, (u32)k))));
        CHECK(same(on_the_way(GRID_HEX_FLAT, A, B, k, n), swapped(on_the_way(GRID_HEX, a, b, k, n))));
        CHECK(same(ahead(GRID_HEX_FLAT, A, dy, dx, k), swapped(ahead(GRID_HEX, a, dx, dy, k))));
        CHECK(same(moved_alike(GRID_HEX_FLAT, swapped(c), A, B), swapped(moved_alike(GRID_HEX, c, a, b))));
        CHECK(block_has(GRID_HEX_FLAT, A, n, B) == block_has(GRID_HEX, a, n, b));
        i32 x, y, X, Y;
        direction_to(GRID_HEX, a, an, b, &x, &y);
        direction_to(GRID_HEX_FLAT, A, an, B, &X, &Y);
        CHECK(x == Y && y == X);
        // North is where west was, and so on: mirrored at the diagonal.
        const i32 way = between(0, 7), mirrored = (6 - way) & 7;
        CHECK(same(compass_step(GRID_HEX_FLAT, A, mirrored, k), swapped(compass_step(GRID_HEX, a, way, k))));
    }
}

// --- the rules of space on top of that -------------------------------------------------------------------------------
constexpr i32 WIDE = 26;
constexpr i32 HIGH = 22;

static dnd_session *plain(const dnd_content *db, enum grid_kind g)
{
    dnd_session *s = nullptr;
    CHECK(dnd_session_create(db, &(dnd_config){.seed = 1}, &s) == DND_OK);
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_MAP, .point.map = 1, .a = WIDE, .b = HIGH, .d = g}) == DND_OK);
    return s;
}

static void raise_walls(dnd_session *s, const dnd_content *db, i32 percent)
{
    const dnd_def wall = dnd_content_find(db, "terrain", "wall"), floor = dnd_content_find(db, "terrain", "floor");
    for (i16 y = 0; y < HIGH; y++)
        for (i16 x = 0; x < WIDE; x++) {
            const dnd_point p = {x, y, 0, 1, 0};
            CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_TERRAIN, .path = &p, .path_count = 1,
                                               .def = between(1, 100) <= percent ? wall : floor}) == DND_OK);
        }
}

static void build_wall(dnd_session *s, const dnd_content *db, point at)
{
    const dnd_point p = {at.x, at.y, 0, 1, 0};
    CHECK(dnd_submit(s, &(dnd_command){.type = DND_CMD_TERRAIN, .def = dnd_content_find(db, "terrain", "wall"),
                                       .path = &p, .path_count = 1}) == DND_OK);
}

static bool is_wall(dnd_session *s, point p) { return terrain_at(s, p) == nullptr || terrain_at(s, p)->blocks_move; }

// A line is blocked if it enters a wall, and not if it touches none. Along the edge of just one it is free as well.
static void test_sight(const dnd_content *db, enum grid_kind g)
{
    dnd_session *s = plain(db, g);
    u32 blocked = 0, clear = 0;
    for (i32 round = 0; round < 6; round++) {
        raise_walls(s, db, 6 + 6 * round);
        for (i32 i = 0; i < 200 * times; i++) {
            const point a = {.x = (i16)between(0, WIDE - 1), .y = (i16)between(0, HIGH - 1), .map = 1};
            const point b = {.x = (i16)iclamp(a.x + between(-9, 9), 0, WIDE - 1),
                             .y = (i16)iclamp(a.y + between(-9, 9), 0, HIGH - 1), .map = 1};
            const bool open = line_clear(s, a, b, true);
            CHECK(open == line_clear(s, b, a, true)); // whoever sees is seen
            const place from = middle(g, a), to = middle(g, b);
            double deepest = 1; // into any wall
            for (i16 y = (i16)(imin(a.y, b.y) - 1); y <= imax(a.y, b.y) + 1; y++)
                for (i16 x = (i16)(imin(a.x, b.x) - 1); x <= imax(a.x, b.x) + 1; x++) {
                    const point c = {.x = x, .y = y, .map = 1};
                    if (!is_wall(s, c) || same(c, a) || same(c, b))
                        continue;
                    for (i32 k = 0; k <= 100; k++) {
                        const double t = k / 100.0;
                        const place p = {from.x + t * (to.x - from.x), from.y + t * (to.y - from.y)};
                        deepest = fmin(deepest, outside(g, c, p));
                    }
                }
            if (deepest < -EPS)
                CHECK(!open), blocked++;
            else if (deepest > 0.1) // more than the distance between two of the places looked at
                CHECK(open), clear++;
        }
    }
    CHECK(blocked > 200 && clear > 100);
    // Right between two hexagons: one wall lets it pass, two don't.
    if (is_hex(g)) {
        raise_walls(s, db, 0);
        const point a = {.x = 10, .y = 10, .map = 1}, b = g == GRID_HEX ? (point){.x = 10, .y = 12, .map = 1}
                                                                       : (point){.x = 12, .y = 10, .map = 1};
        const point one = compass_step(g, a, g == GRID_HEX ? 3 : 1, 1);
        const point other = compass_step(g, a, g == GRID_HEX ? 5 : 3, 1);
        CHECK(cells_apart(g, a, b) == 2 && cells_apart(g, one, other) == 1 && line_clear(s, a, b, true));
        build_wall(s, db, one);
        CHECK(line_clear(s, a, b, true) && line_clear(s, a, b, false));
        build_wall(s, db, other);
        CHECK(!line_clear(s, a, b, true) && !line_clear(s, b, a, false));
    }
    dnd_session_destroy(s);
}

static void test_areas(const dnd_content *db, enum grid_kind g)
{
    dnd_session *s = plain(db, g);
    const i32 ft = cell_ft(g);
    for (i32 i = 0; i < 60 * times; i++) {
        const i32 cells = between(1, 9), w = between(1, 3);
        i32 dx = between(-6, 6), dy = between(-6, 6);
        if (dx == 0 && dy == 0)
            dx = 1;
        area_inst a = {.origin = {.x = (i16)between(8, 17), .y = (i16)between(8, 13), .map = 1}, .size = ft * cells,
                       .width = ft * w, .thick = ft * w};
        const place from = middle(g, a.origin), way = pointing(g, dx, dy);
        const double unit = length(way);
        for (i16 y = 0; y < HIGH; y++)
            for (i16 x = 0; x < WIDE; x++) {
                const point p = {.x = x, .y = y, .map = 1};
                const place c = middle(g, p);
                const double d = away(from, c), along = ((c.x - from.x) * way.x + (c.y - from.y) * way.y) / unit;
                const double aside = fabs((c.x - from.x) * way.y - (c.y - from.y) * way.x) / unit;
                a.dir_x = a.dir_y = 0;
                a.shape = AREA_SPHERE;
                CHECK(area_has_cell(s, &a, p) == (d <= cells + EPS));
                a.shape = AREA_RING;
                CHECK(area_has_cell(s, &a, p) == (d <= cells + EPS && d > imax(cells - w, 0) + EPS));
                a.shape = AREA_EMANATION;
                CHECK(area_has_cell(s, &a, p) ==
                      (g == GRID_FREE ? d <= cells + EPS : cells_apart(g, a.origin, p) <= cells));
                a.dir_x = dx;
                a.dir_y = dy;
                a.shape = AREA_LINE;
                CHECK(area_has_cell(s, &a, p) == (along > EPS && along <= cells + EPS && aside <= w / 2.0 + EPS));
                a.shape = AREA_WALL;
                CHECK(area_has_cell(s, &a, p) == (along > -EPS && along < cells - EPS && aside <= w / 2.0 + EPS));
                if (g == GRID_SQUARE)
                    continue;
                a.shape = AREA_CUBE; // away from its origin
                CHECK(area_has_cell(s, &a, p) == (along > EPS && along <= cells + EPS && aside <= cells / 2.0 + EPS));
                a.shape = AREA_CONE;
                CHECK(area_has_cell(s, &a, p) ==
                      (along > EPS && (g == GRID_FREE ? d <= cells + EPS && aside <= along / 2 + EPS
                                                      : cells_apart(g, a.origin, p) <= cells &&
                                                            aside <= along / sqrt(3) + EPS)));
            }
    }
    dnd_session_destroy(s);
}

// Nobody gets past a wall or out of a ring without passing one of its cells.
static void test_leaks(const dnd_content *db, enum grid_kind g)
{
    dnd_session *s = plain(db, g);
    for (i32 i = 0; i < 200 * times; i++) {
        area_inst a = {.origin = {.x = WIDE / 2, .y = HIGH / 2, .map = 1}, .size = cell_ft(g) * between(1, 8),
                       .width = 5, .thick = 1, .shape = i % 2 == 0 ? AREA_RING : AREA_WALL};
        point start = a.origin;
        i32 dx = 0, dy = 0;
        if (a.shape == AREA_WALL) { // right across the map, through its middle
            dx = between(-9, 9);
            dy = dx == 0 ? 1 : between(-9, 9);
            a.size = 5 * 60;
            a.origin = ahead(g, a.origin, -dx, -dy, 30);
            if (g == GRID_SQUARE) // only eight ways are straight: diagonal walls have leaks there, see cuts_corner()
                continue;
            across(g, dx, dy, &a.dir_x, &a.dir_y);
            start = ahead(g, start, a.dir_x, a.dir_y, 3);
            a.dir_x = dx;
            a.dir_y = dy;
            a.origin = ahead(g, (point){.x = WIDE / 2, .y = HIGH / 2, .map = 1}, -dx, -dy, 30);
        }
        static bool seen[64][64];
        static point line[64 * 64];
        memset(seen, 0, sizeof seen);
        u32 n = 0;
        if (area_has_cell(s, &a, start))
            continue;
        line[n++] = start;
        seen[start.y][start.x] = true;
        for (u32 at = 0; at < n; at++) {
            point next[8];
            const u32 k = !is_hex(g) ? cells_at_sides(g, line[at], next) : cells_around(g, line[at], next);
            for (u32 j = 0; j < k; j++) {
                const point q = next[j];
                if (map_cell(&s->w, 1, q.x, q.y) == nullptr || seen[q.y][q.x] || area_has_cell(s, &a, q))
                    continue;
                seen[q.y][q.x] = true;
                line[n++] = q;
            }
        }
        const spot way = bearing(g, a.dir_x, a.dir_y);
        const i64 here = cross(from_to(spot_of(g, a.origin), spot_of(g, start)), way);
        for (u32 at = 0; at < n; at++)
            if (a.shape == AREA_RING)
                CHECK(away(middle(g, a.origin), middle(g, line[at])) < 1.0 * a.size / cell_ft(g));
            else
                CHECK((cross(from_to(spot_of(g, a.origin), spot_of(g, line[at])), way) < 0) == (here < 0));
        CHECK(n > 0);
    }
    dnd_session_destroy(s);
}

// --- free maps -------------------------------------------------------------------------------------------------------
static double girth(i32 n) { return n == 0 ? 0 : n == 1 ? 3 : n == 2 ? 6 : n == 3 ? 10 : 15; }

static void test_bodies(void) // creatures are circles, distances are straight lines between their edges
{
    constexpr enum grid_kind g = GRID_FREE;
    for (i32 n = 0; n <= 4; n++) {
        const point p = somewhere(20, 40);
        u32 inside = 0, listed = 0;
        for (i32 y = -9; y <= 9; y++)
            for (i32 x = -9; x <= 9; x++)
                inside += hypot(x, y) <= girth(n) / 2 + EPS;
        double last = 0;
        for (u32 k = 0; k < space_size(g, n); k++) {
            const point q = space_cell(g, p, n, k);
            const double d = away(middle(g, p), middle(g, q));
            listed += d <= girth(n) / 2 + EPS && d >= last - EPS; // from the middle outward
            last = d;
            CHECK(same(space_with(g, q, n, k), p));
            CHECK(steps_between(g, p, n, q, 0) == 0);
            for (u32 j = 0; j < k; j++)
                CHECK(!same(q, space_cell(g, p, n, j)));
        }
        CHECK(listed == inside && space_size(g, n) == inside);
    }
    for (i32 i = 0; i < 20'000 * times; i++) {
        const i32 an = between(0, 4), bn = between(0, 4);
        point a = somewhere(0, 60), b = somewhere(0, 60);
        a.z = (i16)between(-10, 40);
        b.z = (i16)between(-10, 40);
        const double flat = hypot(a.x - b.x, a.y - b.y) - (girth(an) + girth(bn)) / 2;
        const i32 at = tall(g, an), bt = tall(g, bn);
        const double up = fmax(fmax(b.z - a.z - at, a.z - b.z - bt), 0);
        const bool level = a.z < b.z + bt && b.z < a.z + at, meet = an == 0 || bn == 0 ? flat <= EPS : flat < -EPS;
        const double far = hypot(fmax(flat, 0), up);
        const i32 steps = steps_apart(g, a, an, b, bn);
        CHECK(steps == steps_apart(g, b, bn, a, an));
        CHECK(spaces_meet(g, a, an, b, bn) == meet);
        // up to the next foot; a sixteenth of one is the finest the engine knows
        CHECK(level && meet ? steps == 0 : steps >= fmax(far, 1) - EPS && steps < fmax(far + 0.13, 1) + 1);
    }
}

static void test_straight(void)
{
    constexpr enum grid_kind g = GRID_FREE;
    for (i32 i = 0; i < 2'000 * times; i++) {
        const point a = somewhere(0, 90), b = somewhere(0, 90);
        const i32 n = cells_apart(g, a, b);
        const place from = middle(g, a), to = middle(g, b);
        point last = a;
        for (i32 k = 1; k <= n; k++) {
            const point p = on_the_way(g, a, b, k, n);
            CHECK(cells_apart(g, last, p) == 1 && distance_from_line(from, to, middle(g, p)) < 0.5 + EPS);
            last = p;
        }
        CHECK(same(last, b));
        if (n == 0)
            continue;
        i32 dx = 0, dy = 0, px, py;
        direction_to(g, a, between(1, 4), b, &dx, &dy);
        const double far = away(from, to);
        for (i32 k = -30; k <= 90; k += 7) { // so many feet on in just that direction, up to half a cell
            const place want = {from.x + (to.x - from.x) / far * k, from.y + (to.y - from.y) / far * k};
            const place got = middle(g, ahead(g, a, dx, dy, k));
            CHECK(fabs(got.x - want.x) < 0.55 && fabs(got.y - want.y) < 0.55);
        }
        across(g, dx, dy, &px, &py);
        CHECK((i64)px * dx + (i64)py * dy == 0 && cross(bearing(g, px, py), bearing(g, dx, dy)) > 0);
        const point c = somewhere(0, 60), d = moved_alike(g, c, a, b);
        CHECK(d.x - c.x == b.x - a.x && d.y - c.y == b.y - a.y);
        double turn = atan2(dy, dx) / (2 * HALF_TURN) * FULL_TURN; // clockwise, as y grows downwards
        turn = turn < 0 ? turn + FULL_TURN : turn;
        const double off = fabs(turn - angle_of(dx, dy));
        CHECK(fmin(off, FULL_TURN - off) < FULL_TURN / 1'000.0);
    }
    for (i32 d = 0; d < 8; d++) {
        const point p = somewhere(100, 200);
        CHECK(compass_of(g, COMPASS[d][0], COMPASS[d][1]) == d);
        for (i32 n = -40; n <= 40; n++) {
            const point q = compass_step(g, p, d, n);
            CHECK(fabs(away(middle(g, p), middle(g, q)) - abs(n)) < 0.75);
            CHECK(n == 0 || compass_of(g, q.x - p.x, q.y - p.y) == (n > 0 ? d : (d + 4) % 8));
        }
    }
}

int main(int argc, char **argv)
{
    u64 seed = 1;
    for (int i = 1; i + 1 < argc; i += 2)
        if (strcmp(argv[i], "--seed") == 0)
            seed = strtoull(argv[i + 1], nullptr, 10);
        else if (strcmp(argv[i], "--times") == 0)
            times = atoi(argv[i + 1]);
    rng_seed(&dice, seed, 0);
    dnd_content *db = nullptr;
    if (dnd_content_create(nullptr, &db) != DND_OK || dnd_content_add_srd(db) != DND_OK ||
        dnd_content_link(db) != DND_OK)
        return 2;
    static const char *const names[] = {"square", "hex", "hex_flat"};
    for (enum grid_kind g = GRID_SQUARE; g <= GRID_HEX_FLAT; g++) {
        const int before = failures, first = checks;
        test_cells(g);
        test_spaces(g);
        test_blocks(g);
        test_lines(g);
        test_compass(g);
        if (g != GRID_SQUARE)
            test_rings(g);
        test_sight(db, g);
        test_areas(db, g);
        test_leaks(db, g);
        printf("%s %s (%d checks)\n", failures == before ? "ok  " : "FAIL", names[g], checks - first);
    }
    const int before = failures;
    test_flat();
    printf("%s flat hexagons are standing ones exchanged\n", failures == before ? "ok  " : "FAIL");
    const int bent = failures, first = checks;
    test_bodies();
    test_straight();
    test_sight(db, GRID_FREE);
    test_areas(db, GRID_FREE);
    test_leaks(db, GRID_FREE);
    printf("%s free (%d checks)\n", failures == bent ? "ok  " : "FAIL", checks - first);
    dnd_content_destroy(db);
    printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
