// A fight the way computer role-playing games play it: no grid, real heights, a ground that burns and conducts, and
// friends who act together. All rules are the engine's. This page draws what it reports, asks it what would come of
// whatever the pointer hovers over, and sends back clicks.
import { Engine } from '../../bindings/js/src/index.js';
import { playAhead } from '../shared/foresight.js';
import { narrate, pretty } from '../shared/narrator.js';
import { quickAnswer } from '../shared/tactics.js';
import { drawArea, drawBody, drawCone, drawGround, drawPath, drawSurface, GIRTH } from './draw.js';
import { build, HIGH, WIDE, wish } from './scene.js';
import { label, NAMES, NOTES, PROMPTS, REFUSALS } from './words.js';

const $ = (id) => document.getElementById(id);
const canvas = $('map'), pen = canvas.getContext('2d'), SCALE = 11;
const COSTS = [['attack', '攻击'], ['action', '动作'], ['bonus', '附赠'], ['free', '自由'], ['spell', '法术']];
const UNSEEN = new Set(['influence', 'study', 'utilize', 'search', 'shake_awake', 'stanch_wound', 'mending', 'rope.bind',
  'holy_water.empty', 'hooded_lantern.set_hood', 'stonecunning.sense_stone', 'nimble_fingers']); // of no use in this fight

let engine, session, state, ground, zones, names, places; // places: where bodies are drawn, on their way somewhere or not
let chosen = 0, aim = null, pointer = null, plan = null, busy = true, picking = null, floats = [];
const nameOf = (id) => names.get(id) ?? `#${id}`;
const find = (id) => state.entities.find((e) => e.id === id);
const mine = (e) => e?.team === 1 && !e.object;
const acting = () => (state.combat.active ? state.combat.sharing ?? [state.combat.turn] : []);
const pause = (ms) => new Promise((done) => setTimeout(done, ms));

// --- drawing: again and again, for fire flickers and bodies glide -----------------------------------------------------
function draw(now) {
  requestAnimationFrame(draw);
  if (!state || !ground || document.hidden) return;
  const dense = window.devicePixelRatio || 1;
  if (canvas.width !== Math.round(WIDE * SCALE * dense))
    [canvas.width, canvas.height] = [WIDE, HIGH].map((n) => Math.round(n * SCALE * dense));
  pen.setTransform(SCALE * dense, 0, 0, SCALE * dense, 0, 0); // from here on everything is in feet
  pen.drawImage(ground.land, 0, 0, WIDE, HIGH);
  for (const z of zones.values()) if (z.cells) drawSurface(pen, z.zone, z.cells, now);
  for (const spill of plan?.spills ?? []) drawSurface(pen, spill.zone, spill.cells, now, .45);
  pen.drawImage(ground.walls, 0, 0, WIDE, HIGH);
  const me = find(chosen);
  if ($('cones').checked)
    for (const e of state.entities) if (e.team === 2 && !e.dead && e.hp > 0) drawCone(pen, places.get(e.id), e.facing);
  if (me && aim?.range) drawArea(pen, places.get(chosen), aim.range + GIRTH[me.size] / 2, 'rgb(217 180 95 / .5)');
  if (plan?.path) drawPath(pen, places.get(chosen), plan.path, plan.cost <= plan.left);
  if (aim?.size && pointer && !aim.fromSelf) drawArea(pen, pointer, aim.size, 'rgb(240 235 220 / .7)', 'rgb(240 235 220 / .08)');
  const struck = (id) => floats.some((f) => f.id === id && f.bad && now - f.born < 220);
  for (const e of [...state.entities].sort((a, b) => Number(Boolean(b.dead)) - Number(Boolean(a.dead))))
    if (!e.dead || !e.object)
      drawBody(pen, places.get(e.id), e, {
        letter: e.dead || e.hp === 0 ? '✕' : nameOf(e.id).replace('哥布林', '')[0], now, flash: struck(e.id),
        chosen: e.id === chosen, turn: acting().includes(e.id), touched: plan?.touched?.has(e.id),
      });
  for (const z of zones.values()) {
    const cloudy = /steam|fog|smoke|gas/.test(z.zone);
    if (!z.cells && !z.secret)
      drawArea(pen, z.position, z.size, 'rgb(220 220 225 / .25)', cloudy ? 'rgb(205 208 215 / .38)' : 'rgb(140 120 210 / .2)');
  }
  for (const [id, to] of plan?.pushed ?? []) drawBody(pen, to, find(id), { letter: '', ghost: true, now }); // where it would end up
  floats = floats.filter((f) => now - f.born < 1300);
  pen.textAlign = 'center';
  for (const f of floats) {
    const [x, y] = places.get(f.id) ?? [0, 0], age = Math.max(now - f.born, 0) / 1300;
    pen.globalAlpha = 1 - age ** 3;
    pen.font = '700 1.7px system-ui, sans-serif';
    pen.lineWidth = .4;
    pen.strokeStyle = '#141210';
    pen.fillStyle = f.color;
    pen.strokeText(f.text, x, y - 2 - 3 * age - f.row * 1.6);
    pen.fillText(f.text, x, y - 2 - 3 * age - f.row * 1.6);
    pen.globalAlpha = 1;
  }
}

// --- what happens, event by event -------------------------------------------------------------------------------------
function float(id, text, color, bad = false) {
  const now = performance.now();
  floats.push({ id, text, color, bad, born: now, row: floats.filter((f) => f.id === id && now - f.born < 250).length });
}

async function glide(id, to, feetPerSecond) {
  const from = places.get(id);
  if (!from) return places.set(id, to);
  const way = Math.hypot(to[0] - from[0], to[1] - from[1]), start = performance.now(), length = (1000 * way) / feetPerSecond;
  for (let t = 0; t < 1 && !document.hidden;) {
    await new Promise(requestAnimationFrame);
    t = Math.min((performance.now() - start) / Math.max(length, 1), 1);
    places.set(id, from.map((v, i) => v + (to[i] - v) * t));
  }
  places.set(id, to);
}

async function play(events) {
  const lines = narrate(events, nameOf, label);
  for (const { tone, text } of lines) $('log').append(element('li', text, { className: tone }));
  $('log').parentElement.scrollTop = 1e9;
  for (const e of events) {
    switch (e.type) {
      case 'entity_added': names.set(e.who, e.name); places.set(e.who, e.at); break;
      case 'moved': await glide(e.who, e.to, e.mode === 'jump' ? 45 : 32); break;
      case 'pushed': await glide(e.who, e.to, 50); break;
      case 'teleported': places.set(e.who, e.to); break;
      case 'attack': if (!e.hit) float(e.target, '落空', '#b9b1a0'); await pause(160); break;
      case 'damage':
        if (e.amount > 0) float(e.target, `-${e.amount}`, DAMAGE[e.damage_type] ?? '#f0e6d2', true);
        await pause(170);
        break;
      case 'healing': float(e.target, `+${e.amount}`, '#9fd68b'); await pause(170); break;
      case 'condition': if (e.active && NAMES[e.condition]) float(e.who, NAMES[e.condition], '#e8c987'); break;
      case 'effect_gained': if (NAMES[e.effect] && e.effect !== 'prone') float(e.who, NAMES[e.effect], '#e8c987'); break;
      case 'note': if (NOTES[e.key]) float(e.who, NOTES[e.key], '#e8c987'); break;
      case 'zone_added': zones.set(e.zone, { zone: e.zone_type, position: e.at, size: e.size }); break;
      case 'surface': zones.set(e.zone, { ...zones.get(e.zone), zone: e.zone_type, cells: e.cells }); await pause(60); break;
      case 'zone_removed': zones.delete(e.zone); break;
      case 'terrain_changed': ground = null; break;
      default: break;
    }
  }
}
const DAMAGE = { fire: '#ff9a4d', cold: '#9fd8ff', lightning: '#d9c6ff', acid: '#c2e36b', poison: '#9ccf6a', radiant: '#ffe9a3', necrotic: '#b59ad6' };

// --- looking ahead ---------------------------------------------------------------------------------------------------
// What a request would lead to, in a few words; the engine plays it through and forgets it again.
function foretell(request) {
  const ahead = session.preview(request), lines = [];
  if (ahead.status !== 'ok') return { request: null, title: excuse(ahead), lines };
  const { events, chances = [] } = ahead, me = request.actor;
  const roll = chances.find((c) => c.who === me && c.kind !== 'save'), save = chances.find((c) => c.who !== me && c.kind === 'save');
  const title = roll ? `${roll.percent}% ${roll.kind === 'attack' ? '命中' : '成功'}`
    : save ? `${100 - save.percent}% 豁免失败` : label(request.action ?? request.spell ?? '');
  const hurt = new Map(), touched = new Set(), pushed = new Map(), spills = [];
  const say = (text, tone = '', id = 0) => { lines.push([text, tone]); if (id) touched.add(id); };
  for (const e of events) {
    const high = e.type === 'attack' && e.attacker === me && e.terms?.find((t) => t.from === 'high_ground');
    if (high) say(high.value > 0 ? `居高临下 +${high.value}` : `仰攻 −${-high.value}`, high.value > 0 ? 'good' : 'bad');
    if (e.type === 'damage' && e.amount > 0) hurt.set(e.target, (hurt.get(e.target) ?? 0) + e.amount);
    if (e.type === 'healing') say(`${nameOf(e.target)} 恢复约 ${e.amount} 点`, 'good', e.target);
    if (e.type === 'pushed' || (e.type === 'moved' && e.who !== me)) pushed.set(e.who, e.to);
    if (e.type === 'note' && e.key === 'lost_in_the_depths') say(`${nameOf(e.who)} 坠入深渊`, 'bad');
    if (e.type === 'effect_gained' && NAMES[e.effect]) say(`${nameOf(e.who)}：${NAMES[e.effect]}`, '', e.who);
    if (e.type === 'surface') spills.push({ zone: e.zone_type, cells: e.cells });
  }
  for (const [id, n] of hurt) say(`${nameOf(id)} 受到约 ${n} 点伤害`, mine(find(id)) ? 'bad' : '', id);
  for (const c of chances)
    if (c.kind === 'attack' && c.who !== me && c.against === me) say(`${nameOf(c.who)} 会借机攻击（${c.percent}%）`, 'bad');
  return { request, title, lines: [...new Map(lines.map((l) => [l[0], l])).values()].slice(0, 7), touched, pushed, spills };
}
const excuse = ({ error, status }) => REFUSALS[error?.reason] ?? pretty(error?.reason ?? status);

const bodyAt = ([x, y]) => state.entities
  .filter((e) => !e.dead && Math.hypot(places.get(e.id)[0] + .5 - x, places.get(e.id)[1] + .5 - y) <= GIRTH[e.size] / 2 + .4)
  .sort((a, b) => Number(Boolean(a.object)) - Number(Boolean(b.object)))[0];

// The pointer rests somewhere: what would a click do?
function consider() {
  plan = null;
  if (!busy && pointer && find(chosen)) {
    const over = bodyAt(pointer), at = pointer.map(Math.floor);
    if (picking) plan = { title: '在这里', lines: [] };
    else if (aim) {
      const body = aim.where !== 'point' && over && over.id !== chosen ? { target: over.id } : null;
      const place = { at, ...(aim.fromSelf ? { direction: at.map((v, i) => v - places.get(chosen)[i]) } : {}) };
      if (body || aim.where !== 'creature') plan = foretell({ ...aim.request, ...(body ?? place) });
    } else if (over?.team === 2) plan = strikeAt(over);
    else if (!over || over.object) plan = walkTo(at);
  }
  const box = $('tip');
  box.hidden = !plan || (!plan.title && plan.lines.length === 0);
  if (!box.hidden) {
    box.replaceChildren(element('b', plan.title), ...plan.lines.map(([text, tone]) => element('div', text, { className: tone })));
    const { width, height } = canvas.getBoundingClientRect();
    const [px, py] = [(pointer[0] / WIDE) * width, (pointer[1] / HIGH) * height];
    box.style.left = `${Math.min(px + 18, width - box.offsetWidth - 6)}px`;
    box.style.top = `${Math.min(py + 14, height - box.offsetHeight - 6)}px`;
  }
}

function walkTo(at) {
  const { found, path, mode, cost, movement_left: left } = session.call({ op: 'path', actor: chosen, to: at });
  if (!found) return { title: '走不过去', lines: [] };
  const request = left > 0 ? { op: 'move', actor: chosen, path, mode } : null; // as far as it gets
  const perils = request ? foretell(request).lines.filter(([, tone]) => tone === 'bad') : [];
  return { request, title: `${cost} / ${left} 尺`, lines: perils, path, cost, left };
}

// With what is in hand: from here if possible, else after walking up to them. Knives aren't thrown unless one says so.
function strikeAt(foe) {
  const weapon = session.call({ op: 'attacks', actor: chosen }).attacks.find((w) => w.wielded) ?? { reach: 5 };
  const { feet } = session.call({ op: 'distance', actor: chosen, target: foe.id });
  const attack = { op: 'attack', actor: chosen, target: foe.id, item: weapon.item }, now = foretell(attack);
  if (now.request && (feet <= weapon.reach || (weapon.range && !weapon.thrown))) return now;
  const way = session.call({ op: 'path', actor: chosen, target: foe.id, within: weapon.reach });
  const { found, path, mode, cost, movement_left: left } = way;
  if (!found) return now;
  const enough = cost <= left, lines = enough ? [[`然后用${label(weapon.weapon)}攻击`, '']] : [['这个回合走不到', 'bad']];
  const request = { op: 'move', actor: chosen, path, mode };
  return { request, then: enough ? attack : null, title: `走近 ${cost} / ${left} 尺`, lines, path, cost, left, touched: new Set([foe.id]) };
}

// --- panels -----------------------------------------------------------------------------------------------------------
const element = (tag, text, more = {}) => Object.assign(document.createElement(tag), { textContent: text, ...more });

function refresh() {
  state = session.call({ op: 'state' });
  zones = new Map(state.zones.map((z) => [z.id, z]));
  for (const e of state.entities) if (e.position[3] === 1) places.set(e.id, e.position);
  ground ??= drawGround(session.call({ op: 'map_info', map: 1 }));
  const able = acting().filter((id) => mine(find(id)) && find(id).hp > 0);
  if (!able.includes(chosen)) [chosen = 0, aim] = [able[0], null];
  const order = (state.combat.order ?? []).map(({ entity }) => find(entity)).filter((e) => e && !e.dead);
  $('order').replaceChildren(...order.map((e) => {
    const li = element('li', nameOf(e.id), { title: `${e.hp} / ${e.max_hp}`, onclick: () => able.includes(e.id) && choose(e.id) });
    li.dataset.team = e.team;
    li.style.setProperty('--life', `${(100 * e.hp) / e.max_hp}%`);
    if (acting().includes(e.id)) li.setAttribute('aria-current', 'true');
    li.classList.toggle('chosen', e.id === chosen);
    return li;
  }));
  $('creature').replaceChildren();
  $('menu').replaceChildren();
  $('end').disabled = busy || !chosen;
  if (chosen) describe(find(chosen));
  consider();
}

function choose(id) {
  if (busy) return;
  [chosen, aim] = [id, null];
  refresh();
}

function describe(me) {
  const { economy, actions, spells } = session.call({ op: 'actions', actor: me.id });
  const pips = element('p', '', { className: 'pips' });
  for (const [key, text] of [['action', '● 动作'], ['bonus_action', '▲ 附赠'], ['reaction', '✦ 反应']])
    pips.append(element('span', text, { className: `${key.split('_')[0]}${economy[key] ? ' ready' : ''}` }));
  const bar = element('div', '', { className: 'bar' });
  bar.append(element('i', ''));
  bar.firstChild.style.width = `${Math.min(100, (100 * economy.movement_left) / 30)}%`;
  const facts = element('p', '');
  facts.innerHTML = `生命 <b>${me.hp}/${me.max_hp}</b>　护甲 <b>${me.ac}</b>　移动 <b>${economy.movement_left}</b> 尺`;
  $('creature').append(element('h2', nameOf(me.id)), facts, pips, bar);
  if (me.conditions) $('creature').append(element('p', me.conditions.map(label).join('、')));
  if (busy) return;
  const bodies = ['creature', 'creature_or_object', 'object', 'corpse'], spots = ['point', 'area', 'cells'];
  const entry = (s, text, cost, request) => ({
    text, cost, request: { ...request, actor: me.id }, range: s.range > 5 ? s.range : 0, size: s.area ? s.size : 0, fromSelf: s.from_self,
    where: s.or_point ? 'either' : bodies.includes(s.target) ? 'creature' : spots.includes(s.target) ? 'point' : null,
  });
  const useful = (s, id) => s.available && !s.no_target && !s.triggered && !UNSEEN.has(id) && !UNSEEN.has(id.split('.').at(-1));
  const menu = [];
  if (me.conditions?.includes('prone')) menu.push(entry({}, '起身', 'free', { op: 'stand' }));
  if (economy.action || economy.attacks_left > 0) {
    const kinds = new Map(); // of eight javelins one will do
    for (const w of session.call({ op: 'attacks', actor: me.id }).attacks) if (w.item && !w.wielded && w.range) kinds.set(w.weapon, w);
    for (const w of kinds.values()) menu.push(entry({ ...w, target: 'creature' }, label(w.weapon), 'attack', { op: 'attack', item: w.item }));
  }
  for (const a of actions)
    if (useful(a, a.action)) menu.push(entry(a, label(a.action, a.name), a.cost, { op: 'use', action: a.action, item: a.item }));
  for (const s of spells) if (useful(s, s.spell)) menu.push(entry(s, label(s.spell, s.name), 'spell', { op: 'cast', spell: s.spell }));
  for (const [cost, title] of COSTS) {
    const entries = menu.filter((m) => m.cost === cost), row = element('fieldset', '');
    if (entries.length === 0) continue;
    row.append(element('legend', title));
    for (const it of entries) {
      const same = aim && JSON.stringify(aim.request) === JSON.stringify(it.request);
      const button = element('button', it.text, { type: 'button' });
      button.dataset.cost = cost;
      button.setAttribute('aria-pressed', String(Boolean(same)));
      button.onclick = () => {
        if (it.where === null) return perform(it.request);
        aim = same ? null : it;
        refresh();
      };
      row.append(button);
    }
    $('menu').append(row);
  }
}

// --- decisions --------------------------------------------------------------------------------------------------------
function ask(d) {
  if (d.kind === 'direction' || d.options?.length === d.min) return quickAnswer(d); // nothing to choose
  if (d.kind === 'point') {
    $('status').textContent = PROMPTS.point;
    return new Promise((done) => { picking = done; busy = false; }).then((at) => { busy = true; $('status').textContent = ''; return at; });
  }
  return new Promise((resolve) => {
    $('question-title').textContent = PROMPTS[d.prompt] ?? label(d.prompt);
    $('question-text').textContent = [nameOf(d.entity), d.rule && label(d.rule), d.subject && `对象：${nameOf(d.subject)}`]
      .filter(Boolean).join(' · ');
    const picked = [], finish = (value) => { $('question').close(); resolve(value); };
    const add = (text, onclick) => $('question-options').appendChild(element('button', text, { type: 'button', onclick }));
    $('question-options').replaceChildren();
    if (d.kind === 'confirm') [add('是', () => finish(true)), add('否', () => finish(false))];
    else if (d.kind === 'number') for (let n = d.min; n <= Math.min(d.max, d.min + 12); n++) add(String(n), () => finish(n));
    else {
      d.options.forEach((o, i) => {
        const button = add(o.entity ? nameOf(o.entity) : o.label === 'decline' ? '不必' : label(o.label), () => {
          picked.push(d.kind === 'entities' ? o.entity : i);
          if (picked.length === d.max) finish(picked);
          else if (!d.repeat) button.disabled = true;
        });
      });
      if (d.max > 1) add('就这些', () => (picked.length >= d.min ? finish(picked) : undefined));
    }
    $('question').oncancel = (event) => { event.preventDefault(); finish(undefined); };
    $('question').showModal();
  });
}
const decide = (d) => (mine(find(d.entity)) ? ask(d) : quickAnswer(d));
// While others act there is no time for questions: friends strike back whenever they can and keep their spells.
const react = (d) => (d.kind !== 'confirm' || d.prompt === 'opportunity_attack' || !mine(find(d.entity)) ? quickAnswer(d) : false);

async function perform(request, then) {
  if (busy) return;
  busy = $('end').disabled = true;
  aim = plan = null;
  $('tip').hidden = true;
  $('menu').replaceChildren();
  const response = await session.resolve(request, decide);
  await play(response.events);
  $('status').textContent = response.status === 'ok' ? '' : excuse(response);
  busy = false;
  refresh();
  if (response.status === 'ok' && then) return perform(then);
  await opponents();
}

async function opponents() {
  for (;;) {
    refresh();
    const sides = new Set(state.entities.filter((e) => !e.dead && !e.object && e.hp > 0).map((e) => e.team));
    if (sides.size < 2 || !state.combat.active) {
      busy = true;
      refresh();
      $('status').textContent = sides.has(1) ? '山隘安全了。' : '全军覆没……';
      return;
    }
    if (chosen && !$('auto').checked) return;
    busy = true;
    refresh();
    const who = chosen || acting()[0];
    const report = async (events) => { await play(events); state = session.call({ op: 'state' }); };
    if (find(who).hp === 0) await play(session.resolveSync({ op: 'end_turn', actor: who }, quickAnswer).events); // unconscious
    else await playAhead(session, who, report, react);
    busy = false;
  }
}

const spot = (event) => {
  const box = canvas.getBoundingClientRect();
  return [((event.clientX - box.left) / box.width) * WIDE, ((event.clientY - box.top) / box.height) * HIGH];
};
let last = '';
canvas.onpointermove = (event) => {
  pointer = spot(event);
  const key = pointer.map(Math.floor).join();
  if (key !== last) consider();
  last = key;
};
canvas.onpointerleave = () => { pointer = null; last = ''; consider(); };
canvas.onclick = (event) => {
  pointer = spot(event);
  if (picking) {
    const done = picking;
    picking = null;
    return done(pointer.map(Math.floor));
  }
  if (busy) return;
  const over = bodyAt(pointer);
  if (!aim && mine(over) && acting().includes(over.id) && over.hp > 0) return choose(over.id);
  consider();
  if (plan?.request) perform(plan.request, plan.then);
};
window.onkeydown = (event) => { if (event.key === 'Escape' && aim) { aim = null; refresh(); } };
$('end').onclick = () => perform({ op: 'end_turn', actor: chosen });
$('auto').onchange = () => { if ($('auto').checked && !busy) opponents(); };

// --- a new fight ------------------------------------------------------------------------------------------------------
async function begin() {
  session?.dispose();
  const seed = Number(new URLSearchParams(location.search).get('seed')) || Math.floor(Math.random() * 2 ** 31);
  session = engine.createSession({ seed });
  [names, places, zones, ground, chosen, aim, busy] = [new Map(), new Map(), new Map(), null, 0, null, false];
  $('log').replaceChildren();
  build((request) => {
    const response = session.resolveSync(request, (d) => wish(d) ?? quickAnswer(d));
    if (response.status !== 'ok') throw new Error(`${request.op}: ${response.error?.reason}`);
    for (const e of response.events) if (e.type === 'entity_added') names.set(e.who, e.name), places.set(e.who, e.at);
    return response.events.find((e) => e.type === 'entity_added')?.who;
  });
  refresh();
  await play(session.resolveSync({ op: 'start_combat' }, quickAnswer).events);
  $('status').textContent = '';
  await opponents();
}

try {
  engine = await Engine.create({ rules: 'bg3_house' });
  $('restart').disabled = false;
  $('restart').onclick = begin;
  requestAnimationFrame(draw);
  await begin();
} catch (error) {
  $('status').textContent = `出错了：${error.message}`;
  throw error;
}
