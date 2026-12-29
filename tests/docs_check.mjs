// The documentation is complete and its examples work: every operation, event and status is described in docs/api.md,
// every ```grim block compiles on top of the SRD.
import { readFileSync } from 'node:fs';
import { Engine } from '../bindings/js/src/index.js';

const read = (name) => readFileSync(new URL(`../docs/${name}`, import.meta.url), 'utf8');
const problems = [];
const engine = await Engine.create({ wasm: process.env.DND_WASM });
const session = engine.createSession({ seed: 1 });
const schema = session.call({ op: 'schema' });
const api = read('api.md');
for (const op of [...schema.commands, ...schema.queries]) {
  const row = api.split('\n').find((line) => line.startsWith(`| \`${op.op}\` |`));
  if (!row) problems.push(`api.md doesn't describe ${op.op}`);
  else
    for (const p of op.params) // `choices` goes with every command and is explained once
      if (p.name !== 'choices' && !row.includes(p.name)) problems.push(`api.md: ${op.op} lacks ${p.name}`);
}
const events = api.slice(api.indexOf('### 事件'));
for (const e of schema.events) {
  const row = events.split('\n').find((line) => line.startsWith(`| \`${e.type}\` |`));
  if (!row) problems.push(`api.md doesn't describe the event ${e.type}`);
  else for (const f of e.fields) if (!row.includes(`\`${f.name}\``)) problems.push(`api.md: ${e.type} lacks ${f.name}`);
}
for (const s of schema.statuses) if (!api.includes(`\`${s}\``)) problems.push(`api.md doesn't list the status ${s}`);
for (const o of session.call({ op: 'definitions', kind: 'option' }).definitions)
  if (!api.includes(`\`${o.id}\``)) problems.push(`api.md doesn't list the option ${o.id}`);

let examples = 0;
for (const [file, rules] of [['content-authoring.md'], ['../README.md'], ['bg3_house.md', 'bg3_house']]) {
  const packs = [...read(file).matchAll(/```grim\n([\s\S]*?)```/g)].map((m, i) => ({ name: `${file} example ${i + 1}`, text: m[1] }));
  examples += packs.length;
  try {
    (await Engine.create({ wasm: process.env.DND_WASM, rules, packs })).dispose();
  } catch (error) {
    problems.push(...(error.diagnostics ?? [{ file, line: 0, message: error.message }]).map((d) => `${d.file}:${d.line}: ${d.message}`));
  }
}
problems.forEach((p) => console.error(p));
console.log(`${examples} examples compiled, ${problems.length} problems`);
process.exit(problems.length === 0 ? 0 : 1);
