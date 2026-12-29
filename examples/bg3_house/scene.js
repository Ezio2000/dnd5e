// The battlefield, in the engine's own words: every one of these is an ordinary request.

export const WIDE = 96, HIGH = 60; // feet

const HEROES = [
  { name: '艾琳', class: 'fighter', species: 'human', background: 'soldier', at: [10, 26], gear: ['oil', 'healing_potion', 'longbow'] },
  { name: '莉娜', class: 'rogue', species: 'halfling', background: 'soldier', at: [7, 33],
    gear: ['alchemists_fire', 'oil', 'smoke_flask', 'healing_potion'] },
  { name: '赛弗', class: 'wizard', species: 'elf', background: 'sage', at: [5, 22], gear: ['healing_potion', 'spark_flask'] },
  { name: '布兰', class: 'cleric', species: 'dwarf', background: 'acolyte', at: [5, 40], gear: ['healing_potion', 'water_flask'] },
];
const FOES = [
  { monster: 'goblin_boss', name: '哥布林头目', at: [62, 34] },
  { monster: 'goblin_warrior', name: '哥布林刀手', at: [57, 24] },
  { monster: 'goblin_warrior', name: '哥布林刀手', at: [66, 44] },
  { monster: 'goblin_warrior', name: '哥布林弓手', at: [73, 18] },
  { monster: 'goblin_warrior', name: '哥布林弓手', at: [77, 20] },
  { monster: 'bugbear_warrior', name: '熊地精', at: [70, 30] },
  { monster: 'worg', name: '座狼', at: [60, 45] },
];
const THINGS = [
  { monster: 'brazier', name: '火盆', at: [55, 40] }, { monster: 'oil_barrel', name: '油桶', at: [61, 40] },
  { monster: 'powder_barrel', name: '火药桶', at: [60, 15] }, { monster: 'water_barrel', name: '水桶', at: [38, 32] },
  { monster: 'oil_barrel', name: '油桶', at: [71, 14] },
];
// What the characters would like to have, whenever they are asked to choose.
const WISHES = new Set(['fire_bolt', 'ray_of_frost', 'shocking_grasp', 'grease', 'magic_missile', 'burning_hands', 'thunderwave',
  'shield', 'web', 'misty_step', 'sacred_flame', 'healing_word', 'create_or_destroy_water', 'guiding_bolt', 'bless', 'cure_wounds',
  'greatsword', 'longsword', 'shortbow', 'maul', 'stealth', 'acrobatics', 'athletics', 'perception', 'archery', 'great_weapon_fighting']);

/** Picks as many of these as it may; undefined for questions of another kind. */
export function wish({ kind, options, max }) {
  if (kind !== 'option' || !options) return undefined;
  const wanted = options.map((o, i) => [WISHES.has(o.label?.split('.').at(-1)) ? 0 : 1, i]);
  return wanted.sort((a, b) => a[0] - b[0] || a[1] - b[1]).slice(0, max).map(([, i]) => i);
}

// Cells of a rough oval, and of a gorge between two winding edges.
const oval = (cx, cy, rx, ry) => {
  const cells = [];
  for (let y = Math.floor(cy - ry - 2); y <= cy + ry + 2; y++)
    for (let x = Math.floor(cx - rx - 2); x <= cx + rx + 2; x++) {
      const turn = Math.atan2(y - cy, x - cx), rough = 1 + .13 * Math.sin(3 * turn + cx) + .07 * Math.sin(7 * turn + cy);
      if (x >= 0 && y >= 0 && x < WIDE && y < HIGH && ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 < rough ** 2) cells.push([x, y]);
    }
  return cells;
};
const gorge = (length) => {
  const cells = [];
  for (let y = 0; y < length; y++) {
    const middle = 46.5 + 2.6 * Math.sin(y / 5) + y * .12, half = Math.min(5 + .8 * Math.sin(y / 3 + 1), (length - y) * .9);
    for (let x = Math.ceil(middle - half); x <= middle + half; x++) cells.push([x, y]);
  }
  return cells;
};

/** Puts everything in its place. `run` sends a request and gives back the id of what it added. */
export function build(run) {
  run({ op: 'map', map: 1, width: WIDE, height: HIGH, grid: 'free', light: 'bright' });
  const ground = (terrain, from, to, more) => run({ op: 'terrain', terrain, from, to, ...more });
  ground('floor', [69, 0], [95, 22], { height: 12 }); // a ledge for the archers ...
  ground('floor', [82, 23], [90, 37], { height: 0, rise: 12, direction: [0, -1] }); // ... and the way up
  ground('floor', [0, 48], [30, 59], { height: 3 });
  const patch = (terrain, cells) => run({ op: 'terrain', terrain, cells });
  patch('chasm', gorge(28));
  patch('shallow_water', oval(40, 48, 9, 7));
  for (const [from, to] of [[[22, 8], [23, 22]], [[24, 21], [30, 22]], [[22, 36], [23, 44]], [[56, 48], [66, 49]]]) ground('wall', from, to);
  patch('undergrowth', oval(17, 13, 4, 4));
  patch('undergrowth', oval(76, 53, 7, 4));
  for (const { gear, species, background, ...hero } of HEROES) {
    const actor = run({ op: 'create_character', ...hero, team: 1, choices: { species, background } });
    for (let level = 2; level <= 3; level++) run({ op: 'level_up', actor, force: true });
    for (const item of gear) run({ op: 'give_item', target: actor, item });
  }
  for (const foe of FOES) run({ op: 'face', actor: run({ op: 'spawn', ...foe, team: 2 }), at: [6, 30] });
  for (const thing of THINGS) run({ op: 'spawn', ...thing, team: 0 });
}
