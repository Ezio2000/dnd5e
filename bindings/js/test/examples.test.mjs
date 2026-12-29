import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { promisify } from 'node:util';
import { build, wish } from '../../../examples/bg3_house/scene.js';
import { ideas, playAhead, worth } from '../../../examples/shared/foresight.js';
import { GRIDS, cellAt, center, heading, space } from '../../../examples/shared/grid.js';
import { quickAnswer } from '../../../examples/shared/tactics.js';
import { Engine } from '../src/index.js';

const arena = fileURLToPath(new URL('../../../examples/node/arena.mjs', import.meta.url));
const play = async (...args) => (await promisify(execFile)(process.execPath, [arena, ...args])).stdout;

test('the example of the arena plays to the end, the same way every time', async () => {
  const [a, b, c, d] = await Promise.all([play('7'), play('7'), play('3', 'young_red_dragon,mage', 'roc,ghost,knight'),
    play('3', 'young_red_dragon,mage', 'roc,ghost,knight', 'hex')]);
  assert.equal(a, b);
  assert.notEqual(c, d);
  for (const text of [a, c, d]) assert.match(text, /(红方|蓝方|无人)获胜，共 \d+ 轮，状态哈希 [0-9a-f]+\n$/);
});

test('what the examples draw is what the engine means, on every grid', async () => {
  const engine = await Engine.create();
  for (const grid of Object.keys(GRIDS)) {
    const s = engine.createSession({ seed: 1 });
    s.call({ op: 'map', map: 1, width: 16, height: 16, grid });
    const spawn = (monster, at) => s.call({ op: 'spawn', monster, at }).events.at(-1).who;
    const rat = spawn('rat', [0, 0]);
    for (const [monster, size] of [['knight', 'medium'], ['ogre', 'large'], ['adult_red_dragon', 'huge'], ['roc', 'gargantuan']])
      for (const at of [[7, 7], [8, 8]]) {
        const other = spawn(monster, at), taken = [];
        for (let y = 3; y < 14; y++)
          for (let x = 3; x < 14; x++) {
            assert.deepEqual(cellAt(grid, ...center(grid, x, y)), [x, y]);
            if (s.call({ op: 'place', actor: rat, at: [x, y] }).status !== 'ok') taken.push([x, y]);
          }
        assert.deepEqual(space(grid, at, size).sort(), taken.sort(), `${size} on ${grid}`);
        s.call({ op: 'remove', target: other });
      }
    if (grid === 'square') continue;
    // A wall that points at a cell leads there.
    s.call({ op: 'remove', target: rat });
    for (const to of [[12, 7], [9, 12], [7, 13], [3, 9], [4, 2]]) {
      s.call({ op: 'zone', zone: 'wall_of_stone.barrier', at: [7, 7], direction: heading(grid, [7, 7], to) });
      const guard = spawn('knight', [0, 15]);
      assert.equal(s.call({ op: 'place', actor: guard, at: to }).error.reason, 'space_is_occupied');
      s.call({ op: 'dismiss', zone_id: s.call({ op: 'state' }).zones[0].id });
      s.call({ op: 'remove', target: guard });
    }
    s.dispose();
  }
  engine.dispose();
});

test('the ambush at the pass can be fought, and whoever looks ahead sees the abyss', async () => {
  const engine = await Engine.create({ rules: 'bg3_house' });
  const s = engine.createSession({ seed: 4 });
  const run = (request) => {
    const response = s.resolveSync(request, (d) => wish(d) ?? quickAnswer(d));
    assert.equal(response.status, 'ok', `${request.op}: ${response.error?.reason}`);
    return response.events.find((e) => e.type === 'entity_added')?.who;
  };
  build(run);
  run({ op: 'start_combat' });
  for (let turn = 0; turn < 12; turn++) {
    const { combat, entities } = s.call({ op: 'state' });
    if (new Set(entities.filter((e) => !e.object && e.hp > 0).map((e) => e.team)).size < 2) break;
    const before = s.hash;
    await playAhead(s, combat.turn, () => {});
    assert.notEqual(s.hash, before);
  }
  // Next to the edge there is nothing better than a shove.
  run({ op: 'end_combat' });
  const guard = run({ op: 'spawn', monster: 'guard', at: [57, 4], team: 1 });
  const ogre = run({ op: 'spawn', monster: 'goblin_boss', at: [54, 4], team: 2 });
  const state = s.call({ op: 'state' });
  const best = [...ideas(s, state, guard)].map((request) => [worth(s.preview(request), state, 1), request]).sort((a, b) => b[0] - a[0])[0][1];
  assert.deepEqual([best.action, best.target], ['shove', ogre]);
  s.dispose();
  engine.dispose();
});
