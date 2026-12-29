import { ContentError, Engine, type Decision, type GameEvent, type Session } from '../src/index.js';

const engine = await Engine.create({ packs: { 'a.grim': '' }, functions: { f: { signature: 'a:int -> int', call: (a) => a + 1 } } });
const session: Session = engine.createSession({ seed: 5n });
const state = session.call({ op: 'state' });
const hp: number = state.entities[0]!.hp;
const r = session.call({ op: 'attack', actor: 1, target: 2, mode: ['thrown', 'light'] });
for (const e of r.events) {
  if (e.type === 'damage') { const n: number = e.amount; void n; }
  if (e.type === 'd20_test' && e.success) console.log(e.total, e.terms?.[0]?.value);
}
session.call({ op: 'map', map: 2, width: 20, height: 12, grid: 'hex' });
if (session.call({ op: 'map_info', map: 2 }).grid !== 'square') session.call({ op: 'cast', actor: 1, spell: 'light', direction: [-1, 1] });
const sheet = session.call({ op: 'sheet', actor: 1 }).sheet;
console.log(sheet.abilities['str']!.modifier, hp);
const done = await session.resolve({ op: 'end_turn' }, async (d: Decision, _seen: GameEvent[]) => (d.kind === 'confirm' ? true : [0]));
console.log(done.status === 'ok');
const ahead = session.preview({ op: 'attack', actor: 1, target: 2 });
console.log(ahead.chances?.[0]?.percent, ahead.events.length, state.combat.sharing?.length, state.zones[0]?.cells?.[0]);
const way = session.call({ op: 'path', actor: 1, target: 2 });
if (way.found) session.call({ op: 'move', actor: 1, path: way.path });
await Engine.create({ rules: 'bg3_house' });
// @ts-expect-error no such rules
await Engine.create({ rules: 'chess' });
// @ts-expect-error an unknown operation
session.call({ op: 'fly_to_the_moon' });
// @ts-expect-error a missing parameter
session.call({ op: 'use', actor: 1 });
// @ts-expect-error a wrong word
session.call({ op: 'move', actor: 1, to: [1, 2], mode: 'teleport' });
// @ts-expect-error no such grid
session.call({ op: 'map', map: 1, width: 9, height: 9, grid: 'triangle' });
try { await Engine.create({ srd: false }); } catch (e) { if (e instanceof ContentError) console.log(e.diagnostics[0]?.line); }
