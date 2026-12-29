// Random games through the JSON interface: a careless player in JavaScript tries whatever the engine offers, in the
// WebAssembly build. The same requests then go to the native command-line tool, whose responses must be identical.
// All the while a mirror that only listens to the events has to know as much as the engine: where everybody is, their
// Hit Points, conditions and Concentration, and the areas in play.
//   node tests/json_soak.mjs [--games N] [--seed S] [--steps N] [--bg3_house] [--native build/release/dnd5e-cli]
//        [--transcript OUT]
import { spawnSync } from 'node:child_process';
import { appendFileSync } from 'node:fs';
import { parseArgs } from 'node:util';
import { Engine } from '../bindings/js/src/index.js';

const { values: opt } = parseArgs({
  options: {
    games: { type: 'string', default: '10' }, seed: { type: 'string', default: '1' },
    steps: { type: 'string', default: '150' }, native: { type: 'string' }, transcript: { type: 'string' }, verbose: { type: 'boolean' },
    bg3_house: { type: 'boolean' },
  },
});
const engine = await Engine.create({ wasm: process.env.DND_WASM, rules: opt.bg3_house ? 'bg3_house' : 'srd' });
const compendium = engine.createSession({ seed: 1 });
const ids = (kind) => compendium.call({ op: 'definitions', kind }).definitions.map((d) => d.id);
const classes = ids('class'), monsters = ids('monster'), items = ids('item'), effects = ids('effect');

const random = (seed) => () => { // mulberry32
  seed = (seed + 0x6d2b79f5) | 0;
  let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
  t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
};

const mirrorOf = () => {
  const who = new Map(), zones = new Map();
  const at = (id) => { if (!who.has(id)) who.set(id, { conditions: new Set(), effects: new Map() }); return who.get(id); };
  return {
    hear(e) {
      switch (e.type) {
        case 'entity_added': at(e.who).position = e.at; break;
        case 'entity_removed': who.delete(e.who); break;
        case 'moved': case 'teleported': case 'pushed': at(e.who).position = e.to; break;
        case 'damage': at(e.target).hp = e.hp; at(e.target).temporary -= e.temp_absorbed; break;
        case 'healing': case 'hp_changed': at(e.target).hp = e.hp; break;
        case 'temp_hp': at(e.target).temporary = e.amount; break;
        case 'downed': at(e.who).hp = 0; break;
        case 'died': Object.assign(at(e.who), { hp: 0, temporary: 0, dead: true }); break;
        case 'revived': Object.assign(at(e.who), { hp: e.hp, dead: false }); break;
        case 'condition': at(e.who).conditions[e.active ? 'add' : 'delete'](e.condition); break;
        case 'concentration': at(e.who).concentration = e.active ? e.spell ?? '' : undefined; break;
        case 'effect_gained': at(e.who).effects.set(e.effect_id, e.effect); break;
        case 'effect_lost': at(e.who).effects.delete(e.effect_id); break;
        case 'item_gained': if (at(e.who).items) at(e.who).items.set(e.gained, { quantity: (at(e.who).items.get(e.gained)?.quantity ?? 0) + e.quantity }); break;
        case 'item_lost': {
          const items = at(e.who).items, left = (items?.get(e.lost)?.quantity ?? 0) - e.quantity;
          if (left > 0) items.get(e.lost).quantity = left; else items?.delete(e.lost);
          break;
        }
        case 'item_stowed': if (at(e.who).items?.has(e.stowed)) at(e.who).items.get(e.stowed).container = e.container; break;
        case 'item_equipped': if (at(e.who).items?.has(e.equipped)) at(e.who).items.get(e.equipped).slot = e.slot; break;
        case 'item_unequipped': if (at(e.who).items?.has(e.unequipped)) at(e.who).items.get(e.unequipped).slot = undefined; break;
        case 'item_charges': if (at(e.who).items?.has(e.charged)) at(e.who).items.get(e.charged).charges = e.charges; break;
        case 'money': at(e.who).money = e.total_cp; break;
        case 'spell_slot': if (!e.pact) at(e.who).slots?.set(e.level, e.left); break;
        case 'rest': case 'level_gained': at(e.who).slots = undefined; break; // read the sheet again
        case 'zone_added': zones.set(e.zone, e.zone_type); break;
        case 'zone_removed': zones.delete(e.zone); break;
        default:
      }
    },
    // The same for what only the sheet tells.
    compareSheet(sheet) {
      const m = at(sheet.id), wrong = [], who = `${sheet.id} (${sheet.name})`;
      const items = new Map(sheet.items.map((i) => [i.id, { quantity: i.quantity ?? 1, slot: i.slot, container: i.container, charges: i.charges }]));
      const text = (i) => (i ? `${i.quantity} in ${i.slot ?? i.container ?? 'the pack'}${i.charges === undefined ? '' : `, ${i.charges} charges`}` : 'nothing');
      if (m.items)
        for (const id of new Set([...m.items.keys(), ...items.keys()])) {
          const mine = m.items.get(id), real = items.get(id);
          if (mine && real && mine.charges === undefined) mine.charges = real.charges;
          if (text(mine) !== text(real)) wrong.push(`item ${id} (${sheet.items.find((i) => i.id === id)?.item}) of ${who}: ${text(mine)} by the events, ${text(real)} on the sheet`);
        }
      const effects = new Map(sheet.effects.map((f) => [f.id, f.effect]));
      for (const [id, name] of m.effects) if (!effects.has(id) && m.effects.delete(id)) wrong.push(`effect ${id} (${name}) of ${who} has ended without a word`);
      if (m.money !== undefined && m.money !== sheet.money_cp) wrong.push(`money of ${who}: ${m.money} by the events, ${sheet.money_cp} on the sheet`);
      const slots = new Map((sheet.spell_slots ?? []).map((q) => [q.level, q.left]));
      for (const [level, left] of m.slots ?? []) if (slots.get(level) !== left) wrong.push(`slots of level ${level} of ${who}: ${left} by the events, ${slots.get(level)} on the sheet`);
      Object.assign(m, { items, money: sheet.money_cp, slots });
      return wrong;
    },
    // What the state says and the events didn't, as a list of complaints; the state is right from then on.
    compare(state) {
      const wrong = [];
      for (const e of state.entities) {
        const m = at(e.id), conditions = [...(e.conditions ?? [])].sort().join(' ');
        const differs = (what, mine, real) => { if (mine !== undefined && mine !== real) wrong.push(`${what} of ${e.id} (${e.name}): ${mine} by the events, ${real} in the state`); };
        if (m.position) differs('position', m.position.join(), e.position.join());
        differs('Hit Points', m.hp, e.hp);
        if (m.known) differs('conditions', [...m.conditions].sort().join(' '), conditions);
        if (m.known) differs('Concentration', String(m.concentration), String(e.concentration));
        if (m.known) differs('life', String(!!m.dead), String(!!e.dead));
        if (m.known) differs('temporary Hit Points', m.temporary, e.temp_hp ?? 0);
        Object.assign(m, { position: e.position, hp: e.hp, temporary: e.temp_hp ?? 0, conditions: new Set(e.conditions ?? []), concentration: e.concentration, dead: !!e.dead, known: true });
      }
      const there = new Map(state.zones.map((z) => [z.id, z.zone]));
      for (const [id, name] of zones) if (!there.has(id)) { wrong.push(`area ${id} (${name}) is gone without a word`); zones.delete(id); }
      for (const [id, name] of there) if (!zones.has(id)) { wrong.push(`nobody told of the area ${id} (${name})`); zones.set(id, name); }
      return wrong;
    },
  };
};

function play(seed) {
  const session = engine.createSession({ seed });
  const next = random(seed), below = (n) => Math.floor(next() * n), pick = (list) => list[below(list.length)];
  const log = [], complaints = [], mirror = mirrorOf();
  let since = '', heard = [];
  const send = (request) => {
    const text = JSON.stringify(request), response = session.callText(text);
    log.push([text, response]);
    const parsed = JSON.parse(response);
    // Cancelled or refused after some questions, a command leaves no trace.
    if (request.op === 'cancel' || (parsed.error && !parsed.decision)) heard = [];
    if (parsed.events) heard.push(...parsed.events);
    if (parsed.status !== 'pending' && !parsed.decision) heard.splice(0).forEach((e) => mirror.hear(e));
    const missed = request.op === 'state' ? mirror.compare(parsed) : request.op === 'sheet' && parsed.sheet ? mirror.compareSheet(parsed.sheet) : [];
    missed.forEach((c) => complaints.push(`${c}\n  after ${since}`));
    if (request.op === 'state' || request.op === 'sheet') return parsed;
    if (parsed.events) since = request.op === 'answer' || request.op === 'cancel' ? `${since.slice(0, 300)} ${text}` : text;
    return parsed;
  };
  const grid = pick(['square', 'hex', 'hex_flat', 'free']);
  const size = grid === 'free' ? { width: 60, height: 45 } : { width: 24, height: 18 };
  const cell = () => [below(size.width), below(size.height), 0, 1];
  const answer = (d) => {
    if (next() < 0.02) return undefined; // changed its mind
    if (d.kind === 'confirm') return next() < 0.5;
    if (d.kind === 'number') return d.min + below(Math.min(d.max - d.min, 20) + 1);
    if (d.kind === 'point') return cell().slice(0, 2);
    if (d.kind === 'direction') return [below(3) - 1, 1];
    if (d.kind === 'dice') return Array.from({ length: d.min }, () => 1 + below(d.max));
    const count = Math.max(d.min, Math.min(d.max, 1 + below(3)));
    const from = d.kind === 'entities' ? d.options.map((o) => o.entity) : d.options.map((_, i) => i);
    const chosen = [];
    while (chosen.length < count && from.length > 0) {
      const i = below(from.length);
      chosen.push(d.repeat ? from[i] : from.splice(i, 1)[0]);
    }
    return chosen;
  };
  const run = (request) => {
    let response = send(request);
    for (let n = 0; response.status === 'pending' || response.error?.reason === 'invalid_answer'; n++) {
      const value = n < 400 ? answer(response.decision) : undefined;
      response = send(value === undefined ? { op: 'cancel' } : { op: 'answer', value });
    }
    return response;
  };
  send({ op: 'map', map: 1, ...size, terrain: 'floor', light: pick(['dark', 'dim', 'bright']), grid });
  if (grid === 'free') { // a hill with a cliff behind it
    send({ op: 'terrain', from: [20, 0], to: [34, 30], height: 0, rise: 15 });
    send({ op: 'terrain', terrain: 'rubble', from: [2, 20], to: [12, 40], height: 2 });
  }
  for (let i = 0; i < 2; i++) {
    run({ op: 'create_character', class: pick(classes), name: `Hero ${i + 1}`, at: [3, 4 + 5 * i, 0, 1], team: 1 });
    for (let l = below(6); l > 0; l--) run({ op: 'level_up', actor: i + 1, force: true });
    send({ op: 'give_item', target: i + 1, item: pick(items) });
  }
  for (let i = 1 + below(3); i > 0; i--)
    send({ op: 'spawn', monster: pick(monsters), at: [12 + below(8), 2 + below(12), 0, 1], team: 2 });
  run({ op: 'start_combat' });
  for (let step = 0; step < Number(opt.steps); step++) {
    const state = send({ op: 'state' });
    const alive = state.entities.filter((e) => !e.dead);
    if (alive.length === 0) break;
    const actor = state.combat.turn || pick(alive).id;
    const target = pick(alive).id;
    if (next() < 0.3) send({ op: 'sheet', actor });
    if (next() < 0.12) { // belongings, mounts and the game master's whims
      const bag = send({ op: 'sheet', actor }).sheet.items, thing = pick(bag)?.id ?? 1, lying = pick(state.ground_items)?.id ?? 1;
      if (state.entities.length < 2) break;
      run(pick([
        { op: 'equip', actor, item: thing }, { op: 'equip', actor, item: thing }, { op: 'unequip', actor, item: thing },
        { op: 'transfer', actor, item: thing, target }, { op: 'transfer', actor, item: thing }, { op: 'pick_up', actor, item: lying },
        { op: 'stow', actor, item: thing, container: pick(bag)?.id ?? 1, ...(next() < 0.3 ? { quantity: 1 } : {}) }, { op: 'buy', actor, item: pick(items), quantity: 1 + below(3) },
        { op: 'sell', actor, item: thing }, { op: 'attune', actor, item: thing, now: true }, { op: 'light_item', actor, item: thing, on: true },
        { op: 'set', target: actor, property: 'money_cp', value: below(100000) }, { op: 'give_item', target, item: pick(items) },
        { op: 'mount', actor, target }, { op: 'dismount', actor }, { op: 'place', actor: target, at: cell() }, { op: 'teleport', target, to: cell() },
        { op: 'push', target, actor, feet: 5 * (below(9) - 4) }, { op: 'kill', target }, { op: 'revive', target: pick(state.entities).id, hp: 1 + below(20) },
        { op: 'heal', target, dice: '2d8' }, { op: 'damage', target, dice: '3d6', type: 'fire', actor }, { op: 'remove', target },
        { op: 'level_up', actor, force: true }, { op: 'inspire', target }, { op: 'set', target, property: 'hp', value: below(30) },
      ]));
      continue;
    }
    const roll = next();
    if (!state.combat.active && roll < 0.2) {
      run(pick([{ op: 'start_combat' }, { op: 'short_rest', targets: [actor] }, { op: 'long_rest', targets: [actor] },
        { op: 'advance_time', seconds: 1 + below(100000) }]));
    } else if (roll < 0.25) {
      run({ op: 'end_turn' });
    } else if (roll < 0.45) {
      run({ op: 'move', actor, to: cell() });
    } else if (roll < 0.5) {
      send(pick([{ op: 'sheet', actor }, { op: 'attacks', actor }, { op: 'reachable', actor }, { op: 'encounter' },
        { op: 'can_see', actor, target }, { op: 'map_info', map: 1, light: true }]));
    } else if (roll < 0.55) {
      run({ op: 'expose', target, effect: pick(effects), level: 1 + below(5) });
    } else {
      const menu = send({ op: 'actions', actor });
      const options = [...(menu.actions ?? []), ...(menu.spells ?? [])].filter((a) => a.available);
      if (options.length === 0) {
        run({ op: 'end_turn' });
        continue;
      }
      const a = pick(options), aim = { actor, target };
      if (a.target === 'point' || a.target === 'area') Object.assign(aim, { at: cell(), direction: [1, below(3) - 1] });
      run(a.spell ? { op: 'cast', spell: a.spell, ...aim } : { op: 'use', action: a.action, item: a.item, ...aim });
    }
  }
  send({ op: 'hash' });
  session.dispose();
  return { log, complaints };
}

let requests = 0, failures = 0;
for (let g = 0; g < Number(opt.games); g++) {
  const seed = Number(opt.seed) + g, { log, complaints } = play(seed);
  requests += log.length;
  if (opt.transcript) appendFileSync(opt.transcript, `seed ${seed}\n${log.map((pair) => pair.join('\n')).join('\n')}\n`);
  if (complaints.length > 0) {
    failures++;
    console.error(`game ${seed}, the events don't tell everything (${complaints.length}): ${complaints[0]}`);
  }
  const refused = log.filter(([, r]) => r.startsWith('{"status":"script_error"'));
  if (refused.length > 0) {
    failures++;
    console.error(`game ${seed}: ${refused[0][0]}\n  ${refused[0][1].slice(0, 400)}`);
  }
  if (opt.native) {
    const native = spawnSync(opt.native, ['--seed', String(seed), ...(opt.bg3_house ? ['--bg3_house'] : [])], {
      input: log.map(([request]) => request).join('\n') + '\n', encoding: 'utf8', maxBuffer: 1 << 30,
    });
    const lines = native.stdout.split('\n');
    const at = log.findIndex(([, response], i) => response !== lines[i]);
    if (at >= 0) {
      failures++;
      console.error(`game ${seed}, request ${at + 1}: ${log[at][0]}\n  wasm   ${log[at][1].slice(0, 400)}\n` +
        `  native ${(lines[at] ?? native.stderr).slice(0, 400)}`);
    }
  }
  if (opt.verbose) console.log(`game ${seed}: ${log.length} requests, ${log.at(-1)[1]}`);
}
console.log(`${opt.games} games, ${requests} requests, ${failures} failures`);
process.exit(failures === 0 ? 0 : 1);
