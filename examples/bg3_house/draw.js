// How things look. Everything is measured in feet: the pen is scaled before any of this is called.

export const GIRTH = { tiny: 3, small: 3, medium: 3, large: 6, huge: 10, gargantuan: 15 }; // how wide bodies are

const noise = (x, y) => { // the same for the same place, so that the ground doesn't swim
  const n = Math.sin(x * 127.1 + y * 311.7) * 43758.5453;
  return n - Math.floor(n);
};
const TINTS = {
  floor: [74, 70, 54], shallow_water: [44, 78, 98], deep_water: [26, 54, 78], chasm: [10, 9, 11], wall: [112, 104, 92],
  undergrowth: [50, 70, 40], rubble: [84, 78, 68], lava: [150, 50, 20],
};

/** The ground, lit from the northwest: heights, slopes, cliffs and water; and the walls, which hide what lies on it. */
export function drawGround({ width, height, terrain, terrain_names, elevation }) {
  const kind = (x, y) => terrain_names[terrain[y * width + x]];
  const high = (x, y) => elevation[Math.min(Math.max(y, 0), height - 1) * width + Math.min(Math.max(x, 0), width - 1)];
  const small = new OffscreenCanvas(width, height), brush = small.getContext('2d'), image = brush.createImageData(width, height);
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const [r, g, b] = TINTS[kind(x, y)] ?? TINTS.floor, steep = high(x + 1, y + 1) - high(x - 1, y - 1);
      const light = 1.5 * high(x, y) - Math.max(-22, Math.min(22, steep * 5)) + (noise(x, y) - .5) * 11 + (noise(x >> 2, y >> 2) - .5) * 7;
      image.data.set([r + light, g + light, b + light * .8, 255], 4 * (y * width + x));
    }
  brush.putImageData(image, 0, 0);
  const DETAIL = 16, [large, walls] = [0, 1].map(() => new OffscreenCanvas(width * DETAIL, height * DETAIL));
  const [pen, mason] = [large, walls].map((c) => c.getContext('2d'));
  pen.scale(DETAIL, DETAIL);
  mason.scale(DETAIL, DETAIL);
  pen.imageSmoothingQuality = 'high';
  pen.drawImage(small, 0, 0, width, height);
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const k = kind(x, y);
      if (k === 'wall') {
        mason.fillStyle = `rgb(${[118, 110, 98].map((v) => v + (noise(x, y) - .5) * 26).join()})`;
        mason.fillRect(x, y, 1.02, 1.02);
      }
      for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
        if (x + dx < 0 || y + dy < 0 || x + dx >= width || y + dy >= height) continue;
        const next = kind(x + dx, y + dy);
        const drop = next === 'chasm' && k !== 'chasm' ? 20 : k === 'wall' && next !== 'wall' ? 7 : high(x, y) - high(x + dx, y + dy);
        if (drop <= 5) continue;
        const px = x + (dx > 0 ? 1 : 0), py = y + (dy > 0 ? 1 : 0), deep = Math.min(drop / 5, 2.4) * (dx + dy > 0 ? 1 : .35);
        const shade = pen.createLinearGradient(px, py, px + dx * deep, py + dy * deep); // the shadow at its foot
        shade.addColorStop(0, 'rgb(0 0 0 / .6)');
        shade.addColorStop(1, 'rgb(0 0 0 / 0)');
        pen.fillStyle = shade;
        pen.fillRect(dx < 0 ? px - deep : px, dy < 0 ? py - deep : py, dx ? deep : 1.02, dy ? deep : 1.02);
        pen.fillStyle = dx + dy > 0 ? 'rgb(16 14 12 / .85)' : 'rgb(236 226 200 / .28)'; // the edge itself
        pen.fillRect(dx ? px - .09 : x, dy ? py - .09 : y, dx ? .18 : 1.02, dy ? .18 : 1.02);
      }
    }
  return { land: large, walls };
}

const LOOKS = [
  [/burning|fire|flame/, 'rgb(205 84 28 / .62)', 'fire'], [/electrified/, 'rgb(96 140 200 / .6)', 'spark'], [/water|pond/, 'rgb(74 134 172 / .55)'],
  [/ice|hail/, 'rgb(186 220 236 / .62)'], [/oil/, 'rgb(44 34 20 / .8)'], [/grease|slick/, 'rgb(142 128 62 / .62)'], [/acid/, 'rgb(150 190 50 / .55)'],
  [/poison/, 'rgb(96 140 56 / .6)'], [/web/, 'rgb(226 226 226 / .4)'], [/blood/, 'rgb(112 22 20 / .68)'], [/powder/, 'rgb(38 36 38 / .75)'],
  [/alcohol/, 'rgb(170 126 66 / .5)'], [/mud/, 'rgb(84 62 40 / .75)'],
];

/** A surface, given as runs of cells. */
export function drawSurface(pen, kind, runs, now, alpha = 1) {
  const [, color, alive] = LOOKS.find(([words]) => words.test(kind)) ?? [null, 'rgb(150 130 200 / .4)'];
  pen.save();
  pen.globalAlpha = alpha;
  pen.fillStyle = color;
  pen.beginPath();
  for (const [x, y, n] of runs) { // rounded, so that the cells don't show
    pen.moveTo(x + .5, y - .28);
    pen.lineTo(x + n - .5, y - .28);
    pen.arc(x + n - .5, y + .5, .78, -Math.PI / 2, Math.PI / 2);
    pen.lineTo(x + .5, y + 1.28);
    pen.arc(x + .5, y + .5, .78, Math.PI / 2, 1.5 * Math.PI);
  }
  pen.fill();
  if (alive === 'fire')
    for (const [x, y, n] of runs)
      for (let i = 0; i < n; i++) {
        const seed = noise(x + i, y), beat = (Math.sin(now / 150 + seed * 90) + 1) / 2, tall = .5 + 1.3 * noise(y, x + i);
        if (seed < .72) continue;
        const [cx, cy] = [x + i + noise(seed, 1), y + noise(seed, 2)];
        const glow = pen.createRadialGradient(cx, cy, 0, cx, cy, tall * 1.2);
        glow.addColorStop(0, `rgb(255 ${190 + 50 * beat} 110 / ${.35 + .45 * beat})`);
        glow.addColorStop(1, 'rgb(255 120 30 / 0)');
        pen.fillStyle = glow;
        pen.beginPath();
        pen.ellipse(cx, cy - tall * .3 * beat, tall * .55, tall * (.8 + .4 * beat), 0, 0, 7);
        pen.fill();
      }
  if (alive === 'spark') {
    pen.strokeStyle = 'rgb(226 236 255 / .85)';
    pen.lineWidth = .14;
    pen.beginPath();
    for (const [x, y, n] of runs)
      for (let i = 0; i < n; i++) {
        if (noise(x + i + Math.floor(now / 90), y) < .93) continue;
        pen.moveTo(x + i, y);
        for (let k = 0; k < 3; k++) pen.lineTo(x + i + k + noise(k, now) * 1.5, y + noise(now, k) * 2);
      }
    pen.stroke();
  }
  pen.restore();
}

export function drawArea(pen, [x, y], feet, line, fill) {
  pen.beginPath();
  pen.arc(x + .5, y + .5, feet, 0, 7);
  if (fill) { pen.fillStyle = fill; pen.fill(); }
  pen.strokeStyle = line;
  pen.lineWidth = .16;
  pen.setLineDash([.9, .6]);
  pen.stroke();
  pen.setLineDash([]);
}

/** What somebody has in view. */
export function drawCone(pen, [x, y], degrees = 0, wide = 120, far = 60) {
  const turn = (degrees * Math.PI) / 180, half = (wide * Math.PI) / 360, glow = pen.createRadialGradient(x, y, 0, x, y, far);
  glow.addColorStop(0, 'rgb(214 96 72 / .3)');
  glow.addColorStop(1, 'rgb(214 96 72 / 0)');
  pen.fillStyle = glow;
  pen.beginPath();
  pen.moveTo(x + .5, y + .5);
  pen.arc(x + .5, y + .5, far, turn - half, turn + half);
  pen.fill();
}

export function drawPath(pen, from, path, affordable) {
  pen.strokeStyle = affordable ? 'rgb(236 226 200 / .85)' : 'rgb(224 110 84 / .85)';
  pen.lineWidth = .22;
  pen.setLineDash([.8, .5]);
  pen.beginPath();
  pen.moveTo(from[0] + .5, from[1] + .5);
  for (const [x, y] of path) pen.lineTo(x + .5, y + .5);
  pen.stroke();
  pen.setLineDash([]);
  const [x, y] = path.at(-1) ?? from;
  pen.beginPath();
  pen.arc(x + .5, y + .5, 1.5, 0, 7);
  pen.stroke();
}

const THINGS = { 油: '#5b4322', 火: '#a8431f', 水: '#33617e' };

export function drawBody(pen, [x, y], e, { letter, now, chosen, turn, touched, flash, ghost }) {
  const r = GIRTH[e.size] / 2, [cx, cy] = [x + .5, y + .5], down = e.dead || e.hp === 0, ours = e.team === 1;
  pen.save();
  pen.globalAlpha = ghost ? .45 : down ? .4 : 1;
  pen.fillStyle = 'rgb(0 0 0 / .4)'; // its shadow
  pen.beginPath();
  pen.ellipse(cx + .25, cy + .35, r, r * .92, 0, 0, 7);
  pen.fill();
  pen.fillStyle = flash ? '#f4e6cc' : e.object ? THINGS[letter] ?? '#6a5a44' : ours ? '#2b4f70' : '#76342a';
  pen.beginPath();
  if (e.object) pen.roundRect(cx - r * .85, cy - r * .85, r * 1.7, r * 1.7, .5);
  else pen.arc(cx, cy, r, 0, 7);
  pen.fill();
  pen.lineWidth = .2;
  pen.strokeStyle = '#12100e';
  pen.stroke();
  if (!e.object && !down) { // the ring shows the Hit Points left, the notch where it looks
    pen.strokeStyle = ours ? '#79b0dc' : '#dc7763';
    pen.lineWidth = .3;
    pen.beginPath();
    pen.arc(cx, cy, r - .1, -Math.PI / 2, -Math.PI / 2 + (2 * Math.PI * e.hp) / e.max_hp);
    pen.stroke();
    const way = ((e.facing ?? 0) * Math.PI) / 180;
    pen.fillStyle = pen.strokeStyle;
    pen.beginPath();
    pen.moveTo(cx + Math.cos(way) * (r + .65), cy + Math.sin(way) * (r + .65));
    for (const side of [-.4, .4]) pen.lineTo(cx + Math.cos(way + side) * (r + .02), cy + Math.sin(way + side) * (r + .02));
    pen.fill();
  }
  if (chosen || turn || touched) {
    pen.strokeStyle = touched ? '#f4ead4' : '#d9b45f';
    pen.globalAlpha = chosen || touched ? .65 + .35 * Math.sin(now / 220) : .55;
    pen.lineWidth = chosen || touched ? .24 : .14;
    pen.beginPath();
    pen.arc(cx, cy, r + .75, 0, 7);
    pen.stroke();
    pen.globalAlpha = 1;
  }
  pen.fillStyle = '#f2ecdf';
  pen.font = `600 ${e.object ? 1.5 : r * 1.15}px system-ui, sans-serif`;
  pen.textAlign = 'center';
  pen.textBaseline = 'middle';
  pen.fillText(letter, cx, cy + .08);
  pen.restore();
}
