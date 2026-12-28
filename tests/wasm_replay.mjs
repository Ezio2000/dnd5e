// Plays transcripts of native runs (`scenario --transcript OUT FILE...`) again in the WebAssembly build and
// compares every response byte for byte.
//   node tests/wasm_replay.mjs TRANSCRIPT...
import { readFileSync } from 'node:fs';
import { basename } from 'node:path';
import { Engine } from '../bindings/js/src/index.js';

const srd = await Engine.create({ wasm: process.env.DND_WASM });
let requests = 0;
let failures = 0;
for (const file of process.argv.slice(2)) {
  const lines = readFileSync(file, 'utf8').split('\n');
  let session = null;
  let engine = srd;
  let rules = 'srd';
  let marked = null;
  for (let i = 0; i < lines.length && failures < 5; i++) {
    const line = lines[i];
    if (line === '') continue;
    if (line.startsWith('rules ')) {
      rules = line.slice(6);
    } else if (line.startsWith('pack ')) {
      const text = JSON.parse(line.slice(5));
      const packs = text === '' ? [] : [{ name: basename(file), text }];
      engine = await Engine.create({ wasm: process.env.DND_WASM, rules, packs });
    } else if (line.startsWith('seed ')) {
      session?.dispose();
      session = engine.createSession({ seed: BigInt(line.slice(5)) });
    } else if (line === 'mark') {
      marked = session.save();
    } else if (line === 'back') {
      session.load(marked);
    } else if (line === 'reload') {
      const copy = engine.createSession({ seed: 99 });
      copy.load(session.save());
      session.dispose();
      session = copy;
    } else {
      const expected = lines[++i];
      const actual = session.callText(line);
      requests++;
      if (actual === expected) continue;
      failures++;
      let at = 0;
      while (actual[at] === expected[at]) at++;
      const around = (text) => text.slice(Math.max(at - 60, 0), at + 60);
      console.error(`${file}:${i}: ${line.slice(0, 200)}\n  native ...${around(expected)}\n  wasm   ...${around(actual)}`);
    }
  }
  session?.dispose();
  if (engine !== srd) engine.dispose();
}
console.log(`${requests} requests replayed, ${failures} differences`);
process.exit(failures === 0 && requests > 0 ? 0 : 1);
