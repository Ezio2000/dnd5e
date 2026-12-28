// A small tactical client. It draws what the engine reports, offers what the engine offers and sends back clicks.
import { Engine } from '../../bindings/js/src/index.js';
import { GRIDS, angle, cellAt, center, corners, extent, heading, space } from '../shared/grid.js';
import { narrate, pretty } from '../shared/narrator.js';
import { playTurn, quickAnswer } from '../shared/tactics.js';

const $ = (id) => document.getElementById(id);
const COLUMNS = 24, ROWS = 14, CELL = 40;
const HEROES = [
  { name: '艾琳', class: 'fighter', at: [3, 3], choices: { species: 'human', background: 'soldier', class_equipment: 'a' } },
  { name: '布兰', class: 'cleric', at: [2, 7], choices: { species: 'dwarf', background: 'acolyte' } },
  { name: '赛弗', class: 'wizard', at: [3, 11], choices: { species: 'elf', background: 'sage' } },
];
const FOES = {
  '哥布林巡逻队': ['goblin_boss', 'goblin_warrior', 'goblin_warrior', 'goblin_minion'],
  '食人魔与熊地精': ['ogre', 'bugbear_warrior'],
  '亡灵': ['skeleton', 'skeleton', 'zombie', 'ghoul'],
  '幼年白龙': ['white_dragon_wyrmling', 'kobold_warrior', 'kobold_warrior'],
};
const COSTS = { attack: '攻击', action: '动作', bonus: '附赠动作', free: '自由动作', reaction: '反应', movement: '移动' };
const PROMPTS = {
  opportunity_attack: '发动借机攻击？', react: '是否作出反应？', targets: '选择目标', slot: '使用哪一环法术位？',
  point: '选择位置', direction: '选择方向', choose_affected: '选择受影响的生物',
};

let engine, session, state, names, aiming = null, busy = false, reachable = [], candidates = [];
const nameOf = (id) => names.get(id) ?? `#${id}`;
const current = () => state.entities.find((e) => e.id === state.combat.turn);
const isHero = (e) => e?.team === 1;

// --- drawing ---------------------------------------------------------------------------------------------------------
const canvas = $('map'), pen = canvas.getContext('2d');
const GROUND = {
  wall: '#141210', undergrowth: '#36422e', rubble: '#4a443c', door_closed: '#6b4a2a', door_locked: '#5a3a22', door_open: '#46382a',
};
const FLOOR = ['#3c3730', '#38332d', '#34302a'];
let terrain, grid = 'square'; // every map has a grid of its own; this game has one map

const middle = (x, y) => center(grid, x, y).map((v) => v * CELL);

// Cells as one path; `inset` makes them a little smaller.
function outlineCells(cells, inset = 0) {
  pen.beginPath();
  for (const [x, y] of cells) {
    const [cx, cy] = middle(x, y), scale = CELL - 2 * inset;
    corners(grid).forEach(([dx, dy], i) => pen[i ? 'lineTo' : 'moveTo'](cx + dx * scale, cy + dy * scale));
    pen.closePath();
  }
}

// An area as a path: cubes surround their point, walls and lines start from it, everything else is round. A cell belongs
// to it if its middle does.
function outline(z) {
  const [cx, cy] = middle(...z.position), n = z.size / 5, size = n * CELL, turn = angle(grid, z.direction ?? [1, 0]);
  pen.beginPath();
  if (z.shape === 'cube') { // an even number of cells reaches one further to the right and below
    const low = (n % 2 === 0 ? (n - 1) / 2 : n / 2) * CELL;
    pen.rect(cx - low, cy - low, size, size);
    return;
  }
  if (z.shape === 'cone') {
    const half = grid === 'square' ? .46 : Math.PI / 6;
    pen.moveTo(cx, cy);
    pen.arc(cx, cy, size, turn - half, turn + half);
    pen.closePath();
  } else if (z.shape === 'wall' || z.shape === 'line') {
    const [ux, uy] = [Math.cos(turn), Math.sin(turn)], [sx, sy] = [-uy * CELL / 2, ux * CELL / 2];
    const [ax, ay] = [cx - ux * CELL / 2, cy - uy * CELL / 2], [bx, by] = [ax + ux * size, ay + uy * size];
    pen.moveTo(ax + sx, ay + sy);
    pen.lineTo(bx + sx, by + sy);
    pen.lineTo(bx - sx, by - sy);
    pen.lineTo(ax - sx, ay - sy);
    pen.closePath();
  } else {
    pen.arc(cx, cy, size, 0, 7);
    if (z.shape === 'ring') pen.arc(cx, cy, Math.max(size - CELL, 0), 0, 7, true);
  }
}

function draw() {
  const scale = window.devicePixelRatio || 1, [wide, high] = extent(grid, COLUMNS, ROWS);
  canvas.width = Math.round(wide * CELL * scale);
  canvas.height = Math.round(high * CELL * scale);
  pen.setTransform(scale, 0, 0, scale, 0, 0);
  for (let y = 0; y < ROWS; y++)
    for (let x = 0; x < COLUMNS; x++) {
      const kind = terrain.terrain_names[terrain.terrain[y * COLUMNS + x]];
      const [along, across] = grid === 'hex_flat' ? [y, x] : [x, y]; // no two neighbors of the same shade
      const shade = grid === 'square' ? (x + y) % 2 : (along + across + ((across & 1) + across) / 2) % 3;
      pen.fillStyle = GROUND[kind] ?? FLOOR[shade];
      outlineCells([[x, y]]);
      pen.fill();
    }
  pen.fillStyle = 'rgb(216 178 92 / .16)';
  outlineCells(reachable, 1);
  pen.fill();
  pen.fillStyle = 'rgb(140 120 210 / .22)';
  for (const z of state.zones) {
    outline(z);
    pen.fill();
  }
  for (const e of [...state.entities].sort((a, b) => Number(b.dead ?? 0) - Number(a.dead ?? 0))) token(e);
}

function token(e) {
  const cells = space(grid, e.position, e.size), middles = cells.map(([x, y]) => middle(x, y));
  const [cx, cy] = [0, 1].map((k) => middles.reduce((sum, m) => sum + m[k], 0) / cells.length);
  const r = (Math.sqrt(cells.length) * CELL) / 2 - 4, large = cells.length > 1;
  const down = e.dead || e.hp === 0;
  pen.globalAlpha = down ? .35 : 1;
  pen.fillStyle = isHero(e) ? '#2c4a66' : '#6b322a';
  if (large) { // the ground it takes up
    pen.globalAlpha /= 3;
    outlineCells(cells, 1);
    pen.fill();
    pen.globalAlpha *= 3;
  }
  pen.beginPath();
  pen.arc(cx, cy, r, 0, 7);
  pen.fill();
  pen.lineWidth = 3;
  pen.strokeStyle = '#15130f';
  pen.stroke();
  pen.strokeStyle = isHero(e) ? '#6fa8dc' : '#d9705f'; // the ring shows the Hit Points left
  pen.beginPath();
  pen.arc(cx, cy, r, -Math.PI / 2, -Math.PI / 2 + (2 * Math.PI * e.hp) / e.max_hp);
  pen.stroke();
  if (state.combat.turn === e.id) {
    pen.strokeStyle = '#d8b25c';
    pen.lineWidth = 2;
    outlineCells(cells, 1);
    pen.stroke();
  }
  if (candidates.includes(e.id)) {
    pen.strokeStyle = '#f2ecdf';
    pen.lineWidth = 2;
    pen.setLineDash([5, 4]);
    pen.beginPath();
    pen.arc(cx, cy, r + 3, 0, 7);
    pen.stroke();
    pen.setLineDash([]);
  }
  pen.fillStyle = '#f2ecdf';
  pen.font = `600 ${large ? 20 : 15}px system-ui, sans-serif`;
  pen.textAlign = 'center';
  pen.textBaseline = 'middle';
  pen.fillText(down ? '✕' : isHero(e) ? nameOf(e.id)[0] : nameOf(e.id).split(' ').map((w) => w[0]).join('').slice(0, 2), cx, cy);
  pen.globalAlpha = 1;
}

// --- panels ----------------------------------------------------------------------------------------------------------
function element(tag, text, properties = {}) {
  return Object.assign(document.createElement(tag), { textContent: text, ...properties });
}

function tell(events) {
  for (const e of events) if (e.type === 'entity_added') names.set(e.who, e.name);
  if (events.some((e) => e.type === 'terrain_changed')) terrain = undefined; // to be asked for again
  for (const { tone, text } of narrate(events, nameOf)) $('log').append(element('li', text, { className: tone }));
  $('log').parentElement.scrollTop = 1e9;
}

function show() {
  state = session.call({ op: 'state' });
  terrain ??= session.call({ op: 'map_info', map: 1 });
  const me = current();
  reachable = isHero(me) && !busy && !aiming ? session.call({ op: 'reachable', actor: me.id }).cells : [];
  candidates = aiming?.where !== 'creature' ? []
    : aiming.request.op === 'attack' ? state.entities.filter((e) => !e.dead && !isHero(e)).map((e) => e.id)
      : session.call({ ...aiming.request, op: 'targets' }).targets;
  $('order').replaceChildren(...(state.combat.order ?? []).map(({ entity }) => {
    const e = state.entities.find((q) => q.id === entity);
    const li = element('li', `${nameOf(entity)} ${e.hp}/${e.max_hp}`);
    li.dataset.team = e.team;
    if (entity === state.combat.turn) li.setAttribute('aria-current', 'true');
    return li;
  }));
  $('creature').replaceChildren();
  $('menu').replaceChildren();
  if (me) describe(me);
  $('hint').textContent = aiming ? `${aiming.label}：在地图上点选${aiming.where === 'creature' ? '目标' : '位置'}（再次点击按钮取消）`
    : isHero(me) && !busy ? '点击高亮的格子移动，或从右侧选择行动。' : '';
  draw();
}

function describe(me) {
  const { economy, actions, spells } = session.call({ op: 'actions', actor: me.id });
  const mark = (ready, word) => (ready ? word : `<s>${word}</s>`);
  $('creature').append(element('h2', nameOf(me.id)));
  const facts = element('p', '');
  facts.innerHTML = `生命 <b>${me.hp}/${me.max_hp}</b>　AC <b>${me.ac}</b>　移动 <b>${economy.movement_left}</b> 尺`;
  const budget = element('p', '');
  budget.innerHTML = [mark(economy.action, '动作'), mark(economy.bonus_action, '附赠动作'), mark(economy.reaction, '反应')].join('　')
    + (economy.attacks_left ? `　剩余攻击 <b>${economy.attacks_left}</b>` : '');
  $('creature').append(facts, budget);
  if (me.conditions) $('creature').append(element('p', me.conditions.map(pretty).join('、')));
  if (!isHero(me) || busy) return;
  const weapons = session.call({ op: 'attacks', actor: me.id }).attacks.filter((w) => w.wielded || !w.item);
  group('武器', weapons.map((w) => ({
    label: `${w.item ? pretty(w.weapon) : '徒手打击'} ${w.bonus >= 0 ? '+' : ''}${w.bonus}`, where: 'creature',
    enabled: economy.action || economy.attacks_left > 0, request: { op: 'attack', actor: me.id, item: w.item },
  })));
  group('法术', spells.filter((s) => s.available && !s.no_target).map((s) => aimed(s, s.name, { op: 'cast', actor: me.id, spell: s.spell })));
  for (const cost of ['action', 'bonus', 'free'])
    group(COSTS[cost], actions.filter((a) => a.available && !a.no_target && a.cost === cost)
      .map((a) => aimed(a, a.name, { op: 'use', actor: me.id, action: a.action, item: a.item })));
  $('menu').append(element('button', '结束回合', { className: 'end', type: 'button', onclick: () => perform({ op: 'end_turn' }) }));
}

const aimed = (spec, label, request) => ({
  label, request, enabled: true, fromSelf: spec.from_self,
  where: ['creature', 'creature_or_object', 'object', 'corpse'].includes(spec.target) && spec.who !== 'self' ? 'creature'
    : ['point', 'area', 'cells'].includes(spec.target) ? 'point' : null,
});

function group(title, entries) {
  if (entries.length === 0) return;
  const row = element('div', '', { className: 'row' });
  for (const entry of entries) {
    const button = element('button', entry.label, { type: 'button', disabled: !entry.enabled });
    const chosen = aiming && JSON.stringify(aiming.request) === JSON.stringify(entry.request);
    button.setAttribute('aria-pressed', String(Boolean(chosen)));
    button.onclick = () => {
      if (entry.where === null) return perform(entry.request);
      aiming = chosen ? null : entry;
      show();
    };
    row.append(button);
  }
  $('menu').append(element('h3', title), row);
}

// --- decisions -------------------------------------------------------------------------------------------------------
const whose = (d) => state.entities.find((e) => e.id === d.entity)?.team;

function ask(d) {
  return new Promise((resolve) => {
    $('question-title').textContent = PROMPTS[d.prompt] ?? pretty(d.prompt);
    $('question-text').textContent = [nameOf(d.entity), d.rule && pretty(d.rule), d.subject && `对象：${nameOf(d.subject)}`]
      .filter(Boolean).join(' · ');
    const chosen = [];
    const finish = (value) => { $('question').close(); resolve(value); };
    const add = (label, onclick) => {
      const b = element('button', label, { type: 'button', onclick });
      $('question-options').append(b);
      return b;
    };
    $('question-options').replaceChildren();
    if (d.kind === 'confirm') {
      add('是', () => finish(true));
      add('否', () => finish(false));
    } else if (d.kind === 'number') {
      for (let n = d.min; n <= Math.min(d.max, d.min + 20); n++) add(String(n), () => finish(n));
    } else if (d.options) {
      d.options.forEach((o, i) => {
        const b = add(o.entity ? nameOf(o.entity) : pretty(o.label), () => {
          chosen.push(d.kind === 'entities' ? o.entity : i);
          if (chosen.length === d.max) finish(chosen);
          else if (!d.repeat) b.disabled = true;
        });
      });
      if (d.max > 1) add('完成', () => (chosen.length >= d.min ? finish(chosen) : undefined));
    } else {
      return resolve(quickAnswer(d)); // places are chosen on the map beforehand
    }
    $('question').oncancel = (event) => { event.preventDefault(); finish(undefined); };
    $('question').showModal();
  });
}

const decide = (d) => (whose(d) === 1 ? ask(d) : quickAnswer(d));

async function perform(request) {
  if (busy) return;
  busy = true;
  aiming = null;
  const response = await session.resolve(request, decide);
  tell(response.events);
  if (response.status !== 'ok') $('log').append(element('li', `不行：${response.error?.reason ?? response.status}`, { className: 'miss' }));
  busy = false;
  await opponents();
}

const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

async function opponents() {
  for (;;) {
    show();
    const sides = new Set(state.entities.filter((e) => !e.dead && e.hp > 0).map((e) => e.team));
    if (sides.size < 2) {
      busy = true;
      show();
      $('hint').textContent = sides.has(1) ? '胜利！' : '全军覆没……';
      return;
    }
    const me = current();
    if (isHero(me) && me.hp > 0) return;
    busy = true;
    show();
    await pause(350);
    if (isHero(me)) tell(session.resolveSync({ op: 'end_turn' }, quickAnswer).events); // unconscious
    else playTurn(session, me.id, tell);
    busy = false;
  }
}

canvas.onclick = (event) => {
  const box = canvas.getBoundingClientRect(), me = current();
  if (busy || !isHero(me)) return;
  const [wide, high] = extent(grid, COLUMNS, ROWS);
  const [x, y] = cellAt(grid, ((event.clientX - box.left) / box.width) * wide, ((event.clientY - box.top) / box.height) * high);
  if (x < 0 || y < 0 || x >= COLUMNS || y >= ROWS) return;
  const hit = state.entities.find((e) => !e.dead && space(grid, e.position, e.size).some(([i, j]) => i === x && j === y));
  if (aiming?.where === 'creature') {
    if (hit) perform({ ...aiming.request, target: hit.id });
  } else if (aiming) {
    const direction = heading(grid, me.position, [x, y]);
    perform({ ...aiming.request, ...(aiming.fromSelf ? { direction } : {}), at: [x, y, 0, 1] });
  } else if (reachable.some(([cx, cy]) => cx === x && cy === y)) {
    perform({ op: 'move', actor: me.id, to: [x, y] });
  }
};

// --- a new fight -----------------------------------------------------------------------------------------------------
async function begin() {
  session?.dispose();
  const seed = Number(new URLSearchParams(location.search).get('seed')) || Math.floor(Math.random() * 2 ** 32);
  session = engine.createSession({ seed });
  names = new Map();
  terrain = undefined;
  aiming = null;
  busy = false;
  $('log').replaceChildren();
  const run = (request) => {
    const response = session.resolveSync(request, quickAnswer);
    if (response.status !== 'ok') throw new Error(`${request.op}: ${response.error?.reason}`);
    for (const e of response.events) if (e.type === 'entity_added') names.set(e.who, e.name);
    return response.events.find((e) => e.type === 'entity_added')?.who;
  };
  grid = $('grid').value;
  run({ op: 'map', map: 1, width: COLUMNS, height: ROWS, terrain: 'floor', light: 'bright', grid });
  run({ op: 'terrain', terrain: 'wall', cells: [[11, 0], [11, 1], [11, 2], [11, 3], [11, 9], [11, 10], [12, 10], [13, 10]].map((c) => [...c, 0, 1]) });
  run({ op: 'terrain', terrain: 'undergrowth', cells: [[7, 5], [7, 6], [8, 5], [8, 6], [15, 7], [15, 8], [16, 7]].map((c) => [...c, 0, 1]) });
  for (const h of HEROES) {
    const actor = run({ op: 'create_character', class: h.class, name: h.name, at: [...h.at, 0, 1], team: 1, choices: h.choices });
    for (let level = 2; level <= 3; level++) run({ op: 'level_up', actor, force: true });
    names.set(actor, h.name);
  }
  FOES[$('foes').value].forEach((monster, i) => run({ op: 'spawn', monster, at: [18 + (i % 2) * 3, 1 + 3 * i, 0, 1], team: 2 }));
  $('status').textContent = `种子 ${seed}：相同的种子与相同的操作总会得到相同的战斗。`;
  tell(session.resolveSync({ op: 'start_combat' }, quickAnswer).events);
  await opponents();
}

for (const name of Object.keys(FOES)) $('foes').append(element('option', name));
for (const [value, name] of Object.entries(GRIDS)) $('grid').append(element('option', name, { value }));
const wished = new URLSearchParams(location.search).get('grid');
if (wished in GRIDS) $('grid').value = wished;
try {
  engine = await Engine.create();
  $('restart').disabled = false;
  $('restart').onclick = begin;
  $('foes').onchange = $('grid').onchange = begin;
  window.addEventListener('resize', () => state && draw());
  await begin();
} catch (error) {
  $('status').textContent = `出错了：${error.message}`;
  throw error;
}
