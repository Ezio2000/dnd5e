import assert from 'node:assert/strict';
import { execFile } from 'node:child_process';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { promisify } from 'node:util';

const arena = fileURLToPath(new URL('../../../examples/node/arena.mjs', import.meta.url));
const play = async (...args) => (await promisify(execFile)(process.execPath, [arena, ...args])).stdout;

test('the example of the arena plays to the end, the same way every time', async () => {
  const [a, b, c] = await Promise.all([play('7'), play('7'), play('3', 'young_red_dragon,mage', 'roc,ghost,knight')]);
  assert.equal(a, b);
  for (const text of [a, c]) assert.match(text, /(红方|蓝方|无人)获胜，共 \d+ 轮，状态哈希 [0-9a-f]+\n$/);
});
