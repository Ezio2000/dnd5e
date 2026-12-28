// Two groups of monsters fight until one side is left. No rules here, only commands and events.
//   node examples/node/arena.mjs [seed] [monster[,monster...]] [monster[,monster...]] [square|hex|hex_flat]
import { Engine } from '../../bindings/js/src/index.js';
import { narrate } from '../shared/narrator.js';
import { playTurn } from '../shared/tactics.js';

const [seed = '7', reds = 'knight,priest,scout', blues = 'ogre,bugbear_warrior,goblin_boss', grid = 'square'] = process.argv.slice(2);
const engine = await Engine.create();
const session = engine.createSession({ seed: BigInt(seed) });
const run = (request) => {
  const response = session.call(request);
  if (response.status !== 'ok') throw new Error(`${request.op}: ${response.error?.reason ?? response.status}`);
  return response;
};

run({ op: 'map', map: 1, width: 24, height: 14, terrain: 'floor', light: 'bright', grid });
run({ op: 'terrain', terrain: 'low_wall', cells: [[11, 4, 0, 1], [11, 5, 0, 1], [11, 6, 0, 1], [12, 9, 0, 1]] });
const names = new Map();
[reds, blues].forEach((side, team) => side.split(',').forEach((monster, i) => {
  const { events } = run({ op: 'spawn', monster, at: [team === 0 ? 3 : 18, 2 + 4 * i, 0, 1], team: team + 1 });
  const { who, name } = events.find((e) => e.type === 'entity_added');
  names.set(who, `${team === 0 ? '红' : '蓝'}·${name}`);
}));
const report = (events) => narrate(events, (id) => names.get(id) ?? `#${id}`)
  .forEach(({ tone, text }) => console.log(tone === 'turn' ? `\n${text}` : `  ${text}`));

report(session.resolveSync({ op: 'start_combat' }, () => false).events);
for (let turn = 0; turn < 300; turn++) {
  const state = session.call({ op: 'state' });
  const sides = new Set(state.entities.filter((e) => !e.dead && e.hp > 0).map((e) => e.team));
  if (sides.size < 2) {
    console.log(`\n${sides.has(1) ? '红方' : sides.has(2) ? '蓝方' : '无人'}获胜，共 ${state.combat.round} 轮，状态哈希 ${session.hash.toString(16)}`);
    break;
  }
  playTurn(session, state.combat.turn, report);
}
session.dispose();
engine.dispose();
