// Where cells lie on the screen. The engine names them by column and row whatever their shape; drawing them is up to the
// user interface. All lengths are in cells: one cell is 1 wide, which is 5 feet.

export const GRIDS = { square: '方格', hex: '六边形（尖顶）', hex_flat: '六边形（平顶）' };

const ROW = Math.sqrt(3) / 2; // from one row of hexagons to the next
const TIP = 1 / Math.sqrt(3); // from the middle of a hexagon to its corners

/** The middle of a cell. In odd rows (or columns, if they lie flat) hexagons are shifted by half a cell. */
export function center(grid, x, y) {
  if (grid === 'hex') return [x + .5 + (y & 1) / 2, y * ROW + TIP];
  if (grid === 'hex_flat') return [x * ROW + TIP, y + .5 + (x & 1) / 2];
  return [x + .5, y + .5];
}

/** The corners of a cell, seen from its middle. */
export function corners(grid) {
  if (grid === 'square') return [[-.5, -.5], [.5, -.5], [.5, .5], [-.5, .5]];
  return Array.from({ length: 6 }, (_, i) => {
    const turn = (i * Math.PI) / 3 + (grid === 'hex' ? Math.PI / 6 : 0);
    return [TIP * Math.cos(turn), TIP * Math.sin(turn)];
  });
}

/** Width and height of a map. */
export function extent(grid, columns, rows) {
  if (grid === 'hex') return [columns + .5, (rows - 1) * ROW + 2 * TIP];
  if (grid === 'hex_flat') return [(columns - 1) * ROW + 2 * TIP, rows + .5];
  return [columns, rows];
}

/** The cell at a place: the one whose middle is closest. */
export function cellAt(grid, px, py) {
  if (grid === 'square') return [Math.floor(px), Math.floor(py)];
  const x = Math.round(grid === 'hex' ? px - .5 : (px - TIP) / ROW), y = Math.round(grid === 'hex' ? (py - TIP) / ROW : py - .5);
  let best = [x, y], least = Infinity;
  for (let j = y - 1; j <= y + 1; j++)
    for (let i = x - 1; i <= x + 1; i++) {
      const [cx, cy] = center(grid, i, j), far = Math.hypot(cx - px, cy - py);
      if (far < least) [best, least] = [[i, j], far];
    }
  return best;
}

/** The six cells around a hexagon, clockwise from the east (from the southeast, if it lies flat). */
function around(grid, x, y) {
  const odd = (grid === 'hex' ? y : x) & 1;
  const near = [[1, 0], [odd, 1], [odd - 1, 1], [-1, 0], [odd - 1, -1], [odd, -1]];
  return near.map(([along, across]) => (grid === 'hex' ? [x + along, y + across] : [x + across, y + along]));
}

const SIZES = { tiny: 1, small: 1, medium: 1, large: 2, huge: 3, gargantuan: 4 };

/** The cells a creature takes up: squares from its position on, or 1, 3, 7 or 12 hexagons around it. */
export function space(grid, [x, y], size) {
  const n = SIZES[size] ?? 1;
  if (grid === 'square') return Array.from({ length: n * n }, (_, i) => [x + (i % n), y + Math.floor(i / n)]);
  const near = around(grid, x, y), core = n % 2 === 0 ? [[x, y], near[0], near[1]] : [[x, y]];
  const cells = n > 2 ? [...core, ...core.flatMap(([i, j]) => around(grid, i, j))] : core;
  return [...new Map(cells.map((c) => [c.join(), c])).values()];
}

/** The direction from one cell to another in the form the engine expects. */
export function heading(grid, [ax, ay], [bx, by]) {
  if (grid === 'hex') return [2 * (bx - ax) + (by & 1) - (ay & 1), by - ay];
  if (grid === 'hex_flat') return [bx - ax, 2 * (by - ay) + (bx & 1) - (ax & 1)];
  return [Math.sign(bx - ax), Math.sign(by - ay)];
}

/** The angle at which such a direction appears on the screen. */
export function angle(grid, [dx, dy]) {
  return Math.atan2(dy * (grid === 'hex' ? ROW : grid === 'hex_flat' ? .5 : 1), dx * (grid === 'hex' ? .5 : grid === 'hex_flat' ? ROW : 1));
}
