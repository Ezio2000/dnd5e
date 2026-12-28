#include "world/grid.h"

const i8 COMPASS[8][2] = {{0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};

static point at(i32 x, i32 y, point p) // the same place in another cell
{
    p.x = (i16)x;
    p.y = (i16)y;
    return p;
}

// --- hexagons --------------------------------------------------------------------------------------------------------
// Axial coordinates: q counts along the rows, r across them and to the right, so that a step to some neighbor changes
// them in the same way everywhere. In the third direction there are -q - r.
typedef struct hex {
    i32 q, r;
} hex;

static hex to_hex(enum grid_kind g, point p)
{
    const i32 col = g == GRID_HEX_FLAT ? p.y : p.x, row = g == GRID_HEX_FLAT ? p.x : p.y;
    return (hex){col - (row - (row & 1)) / 2, row};
}

static point from_hex(enum grid_kind g, i32 q, i32 r, point p)
{
    const i32 col = q + (r - (r & 1)) / 2;
    return g == GRID_HEX_FLAT ? at(r, col, p) : at(col, r, p);
}

static i32 hex_steps(i32 q, i32 r) { return imax(imax(iabs(q), iabs(r)), iabs(q + r)); }

static i64 nearest(i64 a, i64 n) // a / n, rounded
{
    const i64 v = 2 * a + n, k = v / (2 * n);
    return v % (2 * n) < 0 ? k - 1 : k;
}

// The cell in which a place lies, `q` and `r` in n-ths of a step from another one.
static point hex_near(enum grid_kind g, point from, i64 q, i64 r, i64 n)
{
    const i64 s = -q - r;
    i64 a = nearest(q, n), b = nearest(r, n);
    const i64 c = nearest(s, n);
    if (a + b + c != 0) { // the coordinate that was rounded most follows from the others
        const i64 da = i64_max(a * n - q, q - a * n), db = i64_max(b * n - r, r - b * n);
        const i64 dc = i64_max(c * n - s, s - c * n);
        if (da >= db && da >= dc)
            a = -b - c;
        else if (db >= dc)
            b = -a - c;
    }
    const hex h = to_hex(g, from);
    return from_hex(g, h.q + (i32)a, h.r + (i32)b, from);
}

static const i8 SIDES[6][2] = {{1, 0}, {0, 1}, {-1, 1}, {-1, 0}, {0, -1}, {1, -1}}; // clockwise from the east

// The largest space, its first cells being the smaller ones.
static const i8 SPACE[12][2] = {{0, 0},  {1, 0},  {0, 1}, {1, -1}, {0, -1}, {-1, 0},
                                {-1, 1}, {2, -1}, {2, 0}, {1, 1},  {0, 2},  {-1, 2}};

i32 side_crossed(enum grid_kind g, point from, point to)
{
    const hex a = to_hex(g, from), b = to_hex(g, to);
    for (i32 i = 0; i < 6; i++)
        if (b.q - a.q == SIDES[i][0] && b.r - a.r == SIDES[i][1])
            return i;
    return -1;
}

i32 place_on_ring(enum grid_kind g, point middle, point p)
{
    const hex m = to_hex(g, middle), h = to_hex(g, p);
    const i32 q = h.q - m.q, r = h.r - m.r, wide = hex_steps(q, r);
    for (i32 i = 0; i < 6; i++) { // from the corner in one direction toward that in the next
        const i8 *here = SIDES[i], *next = SIDES[(i + 1) % 6];
        const i32 gone = hex_steps(q - wide * here[0], r - wide * here[1]), left = wide - gone;
        if (left > 0 && q == left * here[0] + gone * next[0] && r == left * here[1] + gone * next[1])
            return i * wide + gone;
    }
    return 0;
}

// --- free maps -------------------------------------------------------------------------------------------------------
// The largest body, the cells closest to its middle first: smaller ones are the beginning of the list.
static const i8 ROUND[LARGEST_BODY][2] = {
    {0, 0}, {0, -1}, {-1, 0}, {1, 0}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}, {0, -2}, {-2, 0}, {2, 0}, {0, 2},
    {-1, -2}, {1, -2}, {-2, -1}, {2, -1}, {-2, 1}, {2, 1}, {-1, 2}, {1, 2}, {-2, -2}, {2, -2}, {-2, 2}, {2, 2},
    {0, -3}, {-3, 0}, {3, 0}, {0, 3}, {-1, -3}, {1, -3}, {-3, -1}, {3, -1}, {-3, 1}, {3, 1}, {-1, 3}, {1, 3},
    {-2, -3}, {2, -3}, {-3, -2}, {3, -2}, {-3, 2}, {3, 2}, {-2, 3}, {2, 3}, {0, -4}, {-4, 0}, {4, 0}, {0, 4},
    {-1, -4}, {1, -4}, {-4, -1}, {4, -1}, {-4, 1}, {4, 1}, {-1, 4}, {1, 4}, {-3, -3}, {3, -3}, {-3, 3}, {3, 3},
    {-2, -4}, {2, -4}, {-4, -2}, {4, -2}, {-4, 2}, {4, 2}, {-2, 4}, {2, 4}, {0, -5}, {-3, -4}, {3, -4}, {-4, -3},
    {4, -3}, {-5, 0}, {5, 0}, {-4, 3}, {4, 3}, {-3, 4}, {3, 4}, {0, 5}, {-1, -5}, {1, -5}, {-5, -1}, {5, -1}, {-5, 1},
    {5, 1}, {-1, 5}, {1, 5}, {-2, -5}, {2, -5}, {-5, -2}, {5, -2}, {-5, 2}, {5, 2}, {-2, 5}, {2, 5}, {-4, -4},
    {4, -4}, {-4, 4}, {4, 4}, {-3, -5}, {3, -5}, {-5, -3}, {5, -3}, {-5, 3}, {5, 3}, {-3, 5}, {3, 5}, {0, -6},
    {-6, 0}, {6, 0}, {0, 6}, {-1, -6}, {1, -6}, {-6, -1}, {6, -1}, {-6, 1}, {6, 1}, {-1, 6}, {1, 6}, {-2, -6},
    {2, -6}, {-6, -2}, {6, -2}, {-6, 2}, {6, 2}, {-2, 6}, {2, 6}, {-4, -5}, {4, -5}, {-5, -4}, {5, -4}, {-5, 4},
    {5, 4}, {-4, 5}, {4, 5}, {-3, -6}, {3, -6}, {-6, -3}, {6, -3}, {-6, 3}, {6, 3}, {-3, 6}, {3, 6}, {0, -7}, {-7, 0},
    {7, 0}, {0, 7}, {-1, -7}, {1, -7}, {-5, -5}, {5, -5}, {-7, -1}, {7, -1}, {-7, 1}, {7, 1}, {-5, 5}, {5, 5},
    {-1, 7}, {1, 7}, {-4, -6}, {4, -6}, {-6, -4}, {6, -4}, {-6, 4}, {6, 4}, {-4, 6}, {4, 6}, {-2, -7}, {2, -7},
    {-7, -2}, {7, -2}, {-7, 2}, {7, 2}, {-2, 7}, {2, 7}};

// Between the edges of two circles, with the difference in height; reckoned in sixteenths of a foot and rounded up.
// Whoever touches without overlapping is a foot away.
i32 feet_between_bodies(point a, i32 an, point b, i32 bn, i32 up)
{
    constexpr i32 PARTS = 16;
    const i64 dx = a.x - b.x, dy = a.y - b.y, d2 = dx * dx + dy * dy, wide = GIRTH[an] + GIRTH[bn];
    const bool inside = an == 0 || bn == 0; // a point on the edge still belongs to a body
    if (up == 0 && (inside ? 4 * d2 <= wide * wide : 4 * d2 < wide * wide))
        return 0;
    const i64 flat = i64_max((i64)isqrt_up((u64)d2 * PARTS * PARTS) - wide * PARTS / 2, 0);
    const i64 rise = (i64)imax(up - 1, 0) * PARTS;
    const i64 all = rise == 0 ? flat : (i64)isqrt_up((u64)(flat * flat + rise * rise));
    return imax((i32)((all + PARTS - 1) / PARTS), 1);
}

// --- cells -----------------------------------------------------------------------------------------------------------
point far_cell(enum grid_kind g, point p, u32 i)
{
    if (g == GRID_FREE)
        return at(p.x + ROUND[i][0], p.y + ROUND[i][1], p);
    const hex h = to_hex(g, p);
    return from_hex(g, h.q + SPACE[i][0], h.r + SPACE[i][1], p);
}

point space_with(enum grid_kind g, point cell, i32 n, u32 i)
{
    if (g == GRID_SQUARE)
        return at(cell.x - (i32)i % n, cell.y - (i32)i / n, cell);
    if (g == GRID_FREE)
        return at(cell.x - ROUND[i][0], cell.y - ROUND[i][1], cell);
    const hex h = to_hex(g, cell);
    return from_hex(g, h.q - SPACE[i][0], h.r - SPACE[i][1], cell);
}

i32 hexes_between(enum grid_kind g, point a, i32 an, point b, i32 bn)
{
    // A space is one cell, or three that meet, with everything so many steps around.
    const hex p = to_hex(g, a), o = to_hex(g, b);
    const i32 q = p.q - o.q, r = p.r - o.r;
    i32 least = INT32_MAX;
    for (u32 i = 0; i < (an % 2 == 0 ? 3 : 1); i++)
        for (u32 k = 0; k < (bn % 2 == 0 ? 3 : 1); k++)
            least = imin(least, hex_steps(q + SPACE[i][0] - SPACE[k][0], r + SPACE[i][1] - SPACE[k][1]));
    return imax(least - (an - 1) / 2 - (bn - 1) / 2, 0);
}

u32 cells_around(enum grid_kind g, point p, point out[8])
{
    u32 n = 0;
    if (is_hex(g)) {
        const hex h = to_hex(g, p);
        for (; n < 6; n++)
            out[n] = from_hex(g, h.q + SIDES[n][0], h.r + SIDES[n][1], p);
        return n;
    }
    for (i32 y = -1; y <= 1; y++)
        for (i32 x = -1; x <= 1; x++)
            if (x != 0 || y != 0)
                out[n++] = at(p.x + x, p.y + y, p);
    return n;
}

u32 cells_at_sides(enum grid_kind g, point p, point out[6])
{
    if (is_hex(g)) {
        point all[8];
        const u32 n = cells_around(g, p, all);
        memcpy(out, all, n * sizeof *out);
        return n;
    }
    for (u32 i = 0; i < 4; i++)
        out[i] = at(p.x + COMPASS[2 * i][0], p.y + COMPASS[2 * i][1], p);
    return 4;
}

bool block_has(enum grid_kind g, point around, i32 n, point p)
{
    if (!is_hex(g)) {
        const i32 x = around.x - (n - 1 + around.corner) / 2, y = around.y - (n - 1 + around.corner) / 2;
        return p.x >= x && p.x < x + n && p.y >= y && p.y < y + n;
    }
    // How far it reaches to the low and to the high side, in half cells.
    const i64 low = around.corner == 0 && n % 2 == 0 ? n - 1 : n, high = 2 * n - low;
    const spot v = from_to(spot_of(g, around), spot_of(g, p));
    const i64 far = v.y < 0 ? low : high;
    return v.x > -low && v.x <= high && (i64)v.y * v.y <= 3 * far * far;
}

// --- directions and lines --------------------------------------------------------------------------------------------
i32 compass_of(enum grid_kind g, i32 dx, i32 dy)
{
    i64 best = INT64_MIN;
    i32 closest = 0;
    for (i32 d = 0; d < 8; d++) {
        const i32 cx = COMPASS[d][0], cy = COMPASS[d][1];
        i64 fit;
        if (!is_hex(g)) { // diagonals are longer, so compare against their length
            fit = (cx * dx + cy * dy) * (d % 2 != 0 ? 70 : 99);
        } else {
            const spot way = bearing(g, cx, cy);
            const i64 along = dot(g, way, bearing(g, dx, dy));
            fit = along * (along < 0 ? -along : along) * 36 / dot(g, way, way);
        }
        if (fit > best) {
            best = fit;
            closest = d;
        }
    }
    return closest;
}

point compass_step(enum grid_kind g, point p, i32 compass, i32 cells)
{
    const i32 dx = COMPASS[compass & 7][0] * cells, dy = COMPASS[compass & 7][1] * cells;
    if (g == GRID_FREE)
        return ahead(g, p, isign(cells) * dx, isign(cells) * dy, cells);
    if (g == GRID_SQUARE || dx == 0 || dy == 0) // along a row or a column, even if half of its cells are shifted
        return at(p.x + dx, p.y + dy, p);
    const spot way = bearing(g, dx, dy), here = spot_of(g, (point){.x = p.x, .y = p.y});
    const point q = cell_of(g, (spot){here.x + way.x, here.y + way.y}, p.map);
    return at(q.x, q.y, p);
}

void direction_to(enum grid_kind g, point from, i32 n, point to, i32 *dx, i32 *dy)
{
    if (g == GRID_FREE) { // whoever stands somewhere has the middle of its body there
        *dx = to.x - from.x;
        *dy = to.y - from.y;
        return;
    }
    if (g == GRID_SQUARE) {
        *dx = 2 * to.x + 1 - (2 * from.x + n);
        *dy = 2 * to.y + 1 - (2 * from.y + n);
        return;
    }
    spot v = from_to(spot_of(g, from), spot_of(g, to));
    v.x -= n % 2 == 0; // the middle of three cells is where they meet
    v.y -= n % 2 == 0;
    if (v.y % 3 == 0)
        v.y /= 3;
    else
        v.x *= 3;
    while (iabs(v.x) > 1'000 || iabs(v.y) > 1'000) {
        v.x /= 2;
        v.y /= 2;
    }
    *dx = g == GRID_HEX_FLAT ? v.y : v.x;
    *dy = g == GRID_HEX_FLAT ? v.x : v.y;
}

point ahead(enum grid_kind g, point p, i32 dx, i32 dy, i32 cells)
{
    if (g == GRID_SQUARE)
        return at(p.x + isign(dx) * cells, p.y + isign(dy) * cells, p);
    if (g == GRID_FREE) {
        const i64 len = isqrt64((u64)((i64)dx * dx + (i64)dy * dy) << 16); // in 256ths
        return len == 0 ? p : at(p.x + (i32)nearest((i64)dx * cells * 256, len),
                                 p.y + (i32)nearest((i64)dy * cells * 256, len), p);
    }
    const spot v = bearing(g, dx, dy);
    const i32 n = sixths(v);
    return n == 0 ? p : hex_near(g, p, (3 * (i64)v.x - v.y) * cells, 2 * (i64)v.y * cells, n);
}

void across(enum grid_kind g, i32 dx, i32 dy, i32 *px, i32 *py)
{
    *px = g == GRID_HEX ? 3 * dy : g == GRID_HEX_FLAT ? -dy : dy;
    *py = g == GRID_HEX_FLAT ? 3 * dx : -dx;
}

point on_the_way(enum grid_kind g, point a, point b, i32 i, i32 n)
{
    if (g == GRID_SQUARE)
        return at(a.x + (b.x - a.x) * i / n, a.y + (b.y - a.y) * i / n, a);
    if (g == GRID_FREE)
        return at(a.x + (i32)nearest((i64)(b.x - a.x) * i, n), a.y + (i32)nearest((i64)(b.y - a.y) * i, n), a);
    const hex p = to_hex(g, a), q = to_hex(g, b);
    return hex_near(g, a, (i64)(q.q - p.q) * i, (i64)(q.r - p.r) * i, n);
}

point moved_alike(enum grid_kind g, point p, point from, point to)
{
    if (!is_hex(g))
        return at(p.x + to.x - from.x, p.y + to.y - from.y, p);
    const hex h = to_hex(g, p), a = to_hex(g, from), b = to_hex(g, to);
    return from_hex(g, h.q + b.q - a.q, h.r + b.r - a.r, p);
}

// --- the plane -------------------------------------------------------------------------------------------------------
spot spot_of(enum grid_kind g, point p)
{
    if (!is_hex(g))
        return (spot){2 * p.x + 1 - p.corner, 2 * p.y + 1 - p.corner};
    const i32 col = g == GRID_HEX_FLAT ? p.y : p.x, row = g == GRID_HEX_FLAT ? p.x : p.y;
    return (spot){2 * col + (row & 1), 3 * row + (p.corner == 1 ? -2 : p.corner == 2 ? 2 : 0)};
}

u8 corner_named(enum grid_kind g, i64 v)
{
    return (u8)(g == GRID_SQUARE ? v & 1 : is_hex(g) && (v == 1 || v == 2) ? v : 0); // half a foot doesn't matter
}

point cell_of(enum grid_kind g, spot middle, u8 map)
{
    const point here = {.map = map};
    if (!is_hex(g))
        return at((middle.x - 1) / 2, (middle.y - 1) / 2, here);
    const i32 row = middle.y / 3, col = (middle.x - (row & 1)) / 2;
    return g == GRID_HEX_FLAT ? at(row, col, here) : at(col, row, here);
}

spot bearing(enum grid_kind g, i32 dx, i32 dy)
{
    return !is_hex(g) ? (spot){dx, dy} : g == GRID_HEX ? (spot){dx, 3 * dy} : (spot){dy, 3 * dx};
}

i32 sixths(spot v) { return imax(3 * iabs(v.x) + iabs(v.y), 2 * iabs(v.y)); }

i32 angle_of(i32 x, i32 y)
{
    const i64 ax = iabs(x), ay = iabs(y), far = i64_max(ax, ay);
    if (far == 0)
        return 0;
    const i32 t = (i32)(i64_min(ax, ay) * 1'024 / far);            // the slope within an eighth of a turn;
    const i32 a = t * (8'192 + 2'847 * (1'024 - t) / 1'024) / 1'024; // its arc tangent, to within a quarter of a degree
    const i32 quarter = ay > ax ? FULL_TURN / 4 - a : a, half = x < 0 ? FULL_TURN / 2 - quarter : quarter;
    return y < 0 ? (FULL_TURN - half) % FULL_TURN : half;
}

i32 angle_between(enum grid_kind g, point a, point b)
{
    const spot v = from_to(spot_of(g, a), spot_of(g, b));
    if (!is_hex(g))
        return angle_of(v.x, v.y);
    const i32 x = v.x * 1'000, y = v.y * 577; // a unit across the rows is shorter by the root of three
    return g == GRID_HEX ? angle_of(x, y) : angle_of(y, x);
}
