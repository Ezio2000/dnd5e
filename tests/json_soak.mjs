// Random games through the JSON interface: a careless player in JavaScript tries whatever the engine offers, in the
// WebAssembly build. The same requests then go to the native command-line tool, whose responses must be identical.
//   node tests/json_soak.mjs [--games N] [--seed S] [--steps N] [--native build/release/dnd5e-cli] [--transcript OUT]
import { spawnSync } from 'node:child_process';
import { appendFileSync } from 'node:fs';
import { parseArgs } from 'node:util';
import { Engine } from '../bindings/js/src/index.js';

const { values: opt } = parseArgs({
  options: {
    games: { type: 'string', default: '10' }, seed: { type: 'string', default: '1' },
    steps: { type: 'string', default: '150' }, native: { type: 'string' }, transcript: { type: 'string' }, verbose: { type: 'boolean' },
  },
});
const engine = await Engine.create({ wasm: process.env.DND_WASM });
const compendium = engine.createSession({ seed: 1 });
const ids = (kind) => compendium.call({ op: 'definitions', kind }).definitions.map((d) => d.id);
const classes = ids('class'), monsters = ids('monster'), items = ids('item'), effects = ids('effect');

const random = (seed) => () => { // mulberry32
  seed = (seed + 0x6d2b79f5) | 0;
  let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
  t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
};

function play(seed) {
  const session = engine.createSession({ seed });
  const next = random(seed), below = (n) => Math.floor(next() * n), pick = (list) => list[below(list.length)];
  const log = [];
  const send = (request) => {
    const text = JSON.stringify(request), response = session.callText(text);
    log.push([text, response]);
    return JSON.parse(response);
  };
  const cell = () => [below(24), below(18), 0, 1];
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
  send({ op: 'map', map: 1, width: 24, height: 18, terrain: 'floor', light: pick(['dark', 'dim', 'bright']) });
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
    const actor = state.combat.turn ?? pick(alive).id;
    const target = pick(alive).id;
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
  return log;
}

let requests = 0, failures = 0;
for (let g = 0; g < Number(opt.games); g++) {
  const seed = Number(opt.seed) + g, log = play(seed);
  requests += log.length;
  if (opt.transcript) appendFileSync(opt.transcript, `seed ${seed}\n${log.map((pair) => pair.join('\n')).join('\n')}\n`);
  const refused = log.filter(([, r]) => r.startsWith('{"status":"script_error"'));
  if (refused.length > 0) {
    failures++;
    console.error(`game ${seed}: ${refused[0][0]}\n  ${refused[0][1].slice(0, 400)}`);
  }
  if (opt.native) {
    const native = spawnSync(opt.native, ['--seed', String(seed)], {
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
