import assert from 'node:assert/strict';
import { after, before, test } from 'node:test';
import { ContentError, Engine } from '../src/index.js';

let engine;
before(async () => { engine = await Engine.create(); });
after(() => engine.dispose());

const arena = (session) => {
  session.call({ op: 'map', map: 1, width: 20, height: 20, terrain: 'floor', light: 'bright' });
  const spawn = (monster, at, team) => session.call({ op: 'spawn', monster, at, team }).events.at(-1).who;
  return { ogre: spawn('ogre', [5, 5, 0, 1], 1), goblin: spawn('goblin_warrior', [7, 5, 0, 1], 2) };
};

test('commands return events, refusals change nothing', () => {
  const s = engine.createSession({ seed: 1 });
  const { ogre, goblin } = arena(s);
  s.call({ op: 'force_dice', dice_results: [15, 3, 4] });
  const hit = s.call({ op: 'use', actor: ogre, action: 'ogre.greatclub', target: goblin });
  assert.equal(hit.status, 'ok');
  assert.ok(hit.events.some((e) => e.type === 'damage' && e.amount === 11 && e.damage_type === 'bludgeoning'));
  const before = s.hash;
  const refused = s.call({ op: 'move', actor: ogre, to: [500, 500] });
  assert.notEqual(refused.status, 'ok');
  assert.ok(refused.error.reason);
  assert.equal(s.hash, before);
  s.dispose();
});

test('every map has a grid of its own', () => {
  const s = engine.createSession({ seed: 1 });
  for (const [map, grid] of [[1, undefined], [2, 'hex'], [3, 'hex_flat']]) s.call({ op: 'map', map, width: 20, height: 20, grid });
  assert.deepEqual([1, 2, 3].map((map) => s.call({ op: 'map_info', map }).grid), ['square', 'hex', 'hex_flat']);
  const [a, b] = [[5, 5], [9, 10]].map((at) => s.call({ op: 'spawn', monster: 'knight', at }).events.at(-1).who);
  const feet = [1, 2, 3].map((map) => {
    for (const [target, x, y] of [[a, 5, 5], [b, 9, 10]]) s.call({ op: 'teleport', target, to: [x, y, 0, map] });
    return s.call({ op: 'distance', actor: a, target: b }).feet;
  });
  assert.deepEqual(feet, [25, 30, 35]);
  const copy = engine.createSession({ seed: 9 });
  copy.load(s.save());
  assert.equal(copy.hash, s.hash);
  assert.equal(copy.call({ op: 'map_info', map: 2 }).grid, 'hex');
  assert.equal(s.call({ op: 'map', map: 4, width: 5, height: 5, grid: 'triangle' }).error.parameter, 'grid');
  for (const session of [s, copy]) session.dispose();
});

test('equal seeds give equal games, saved games go on where they stopped', () => {
  const play = (s) => {
    const { ogre, goblin } = arena(s);
    s.call({ op: 'start_combat' });
    for (let i = 0; i < 6; i++) {
      s.resolveSync({ op: 'use', actor: ogre, action: 'ogre.greatclub', target: goblin }, () => 0);
      s.call({ op: 'end_turn' });
    }
  };
  const a = engine.createSession({ seed: 7n }), b = engine.createSession({ seed: 7 });
  play(a);
  play(b);
  assert.equal(a.hash, b.hash);
  const c = engine.createSession({ seed: 123 });
  c.load(a.save());
  assert.equal(c.hash, a.hash);
  assert.deepEqual(c.call({ op: 'roll', dice: '10d20' }), a.call({ op: 'roll', dice: '10d20' }));
  assert.throws(() => c.load(new Uint8Array([1, 2, 3])), /cannot load/);
  for (const s of [a, b, c]) s.dispose();
});

test('decisions: asked one by one, answered by a function, taken back', async () => {
  const s = engine.createSession({ seed: 3 });
  const first = s.call({ op: 'create_character', class: 'fighter', name: 'Ada', level: 1 });
  assert.equal(first.status, 'pending');
  assert.equal(first.decision.kind, 'option');
  assert.ok(first.decision.options.length > 1);
  assert.equal(s.call({ op: 'state' }).status, 'ok'); // queries work in the meantime
  assert.equal(s.call({ op: 'cancel' }).status, 'ok');
  assert.equal(s.call({ op: 'state' }).entities.length, 0);
  const asked = [];
  const pick = (d) => {
    asked.push(d.prompt);
    if (d.kind === 'confirm') return false;
    if (d.kind === 'number') return d.min;
    const n = Math.max(d.min, 1);
    return Array.from({ length: n }, (_, i) => (d.repeat ? 0 : i));
  };
  const done = await s.resolve({ op: 'create_character', class: 'fighter', name: 'Ada', level: 1 }, async (d) => pick(d));
  assert.equal(done.status, 'ok');
  assert.ok(asked.includes('species'));
  assert.equal(s.call({ op: 'sheet', actor: 1 }).sheet.classes[0].class, 'fighter');
  const undone = s.resolveSync({ op: 'level_up', actor: 1, force: true }, () => undefined);
  assert.equal(undone.status, 'ok');
  s.dispose();
});

test('packs add and patch content; scripts call JavaScript', async () => {
  const calls = [];
  const custom = await Engine.create({
    packs: {
      'frost.grim': `
        action frost_touch "Frost Touch" {
          universal
          target creature; range 60
          use { damage(target, typed(dice(0, 1) + frostiness(level), cold)) }
        }
        patch monster ogre { hp 200 }`,
    },
    functions: { frostiness: { signature: 'level:int -> int', call: (level) => { calls.push(level); return 41; } } },
  });
  const s = custom.createSession({ seed: 5 });
  const { ogre, goblin } = arena(s);
  assert.equal(s.call({ op: 'sheet', actor: ogre }).sheet.max_hp, 200);
  const touch = s.call({ op: 'use', actor: goblin, action: 'frost_touch', target: ogre });
  assert.equal(touch.status, 'ok');
  assert.deepEqual(calls, [0]);
  assert.ok(touch.events.some((e) => e.type === 'damage' && e.damage_type === 'cold' && e.amount === 41));
  s.dispose();
  custom.dispose();
});

test('the bundled house rules, and looking ahead', async () => {
  const bg3_house = await Engine.create({ rules: 'bg3_house' });
  const s = bg3_house.createSession({ seed: 5 });
  s.call({ op: 'map', map: 1, width: 60, height: 40, grid: 'free' });
  s.call({ op: 'terrain', map: 1, terrain: 'chasm', from: [30, 0], to: [57, 39] });
  s.call({ op: 'spawn', monster: 'guard', at: [5, 10], team: 1 });
  s.call({ op: 'spawn', monster: 'goblin_warrior', at: [27, 10], team: 2 });
  const { found, path } = s.call({ op: 'path', actor: 1, target: 2 });
  assert.ok(found);
  assert.equal(s.call({ op: 'move', actor: 1, path }).status, 'ok');
  const before = s.hash;
  const shove = { op: 'use', actor: 1, action: 'shove', target: 2 };
  const { events, chances } = s.preview(shove);
  assert.ok(events.some((e) => e.type === 'note' && e.key === 'lost_in_the_depths'));
  assert.ok(chances[0].percent > 0 && chances[0].percent < 100);
  assert.equal(s.hash, before);
  assert.equal(s.preview({ op: 'use', actor: 1, action: 'leap', at: [59, 10] }).status, 'out_of_range');
  const water = s.call({ op: 'definition', kind: 'zone', id: 'water_surface' });
  assert.ok(water.reactions.some((r) => r.to === 'cold' && r.becomes === 'ice_surface'));
  s.dispose();
  bg3_house.dispose();
  await assert.rejects(Engine.create({ rules: 'chess' }), TypeError);
});

test('mistakes in content are reported with their place', async () => {
  await assert.rejects(
    Engine.create({ packs: { 'broken.grim': 'spell oops "Oops" {\n  level 1\n  use { dance(target) }\n}' } }),
    (error) => {
      assert.ok(error instanceof ContentError);
      const d = error.diagnostics.find((x) => !x.warning);
      assert.equal(d.file, 'broken.grim');
      assert.equal(d.line, 3);
      assert.match(d.message, /dance/);
      return true;
    },
  );
});

test('errors thrown by host functions reach the caller', async () => {
  const custom = await Engine.create({
    packs: { 'x.grim': 'action boom "Boom" { universal; use { explode() } }' },
    functions: { explode: { signature: '-> int', call: () => { throw new TypeError('bang'); } } },
  });
  const s = custom.createSession({ seed: 5 });
  const { ogre } = arena(s);
  const before = s.hash;
  assert.throws(() => s.call({ op: 'use', actor: ogre, action: 'boom' }), /bang/);
  assert.equal(s.hash, before);
  assert.equal(s.call({ op: 'state' }).status, 'ok');
  s.dispose();
  custom.dispose();
});

test('the engine describes itself', () => {
  const s = engine.createSession({ seed: 1 });
  const schema = s.call({ op: 'schema' });
  assert.ok(schema.commands.length > 60 && schema.events.length > 50);
  assert.equal(s.call({ op: 'definitions', kind: 'spell' }).total, 339);
  const fireball = s.call({ op: 'definition', kind: 'spell', id: 'fireball' });
  assert.equal(fireball.level, 3);
  s.dispose();
});
