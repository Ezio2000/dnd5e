# dnd5e-engine（JavaScript / TypeScript）

[DND5e Engine](../../README.md) 的 WebAssembly 绑定，没有依赖。`src/index.js` 是普通的 ES 模块，浏览器、Node（≥ 18）、Worker 均可直接使用。

先构建模块，它会被复制到本目录：

```sh
cmake --preset wasm && cmake --build --preset wasm
```

## 使用

```js
import { Engine } from 'dnd5e-engine';

const engine = await Engine.create();                 // 载入并编译规则，约 0.1 秒；整个应用一个即可
const game = engine.createSession({ seed: 42 });      // 一局游戏，数量不限
```

### 命令与事件

```js
const response = game.call({ op: 'attack', actor: 1, target: 2 });
```

`status` 为 `'ok'` 时，`events` 说明发生了什么；不合规则时是其他值，`error.reason` 给出原因，局面不变；为 `'pending'` 时引擎在等待决定，见下节。拒绝不是异常：它们是正常的回应。

查询也走同一个入口，不改变局面：

```js
const { entities, combat } = game.call({ op: 'state' });
const { actions, spells, economy } = game.call({ op: 'actions', actor: 1 });
```

全部命令、查询与事件见[接口文档](../../docs/api.md)；在 TypeScript 中它们都有精确的类型。

地图的网格由 `map` 命令的 `grid` 决定：`'square'`、`'hex'`、`'hex_flat'`，或不分格子、以尺计量的 `'free'`。引擎只谈列与行；怎样画六边形、怎样由点击算出格子，见 [`examples/shared/grid.js`](../../examples/shared/grid.js)。

### 决定

规则常常要在半途征求意见：是否使用反应、把伤害分给谁。`resolve()` 把问题交给你的函数，直到命令完成：

```js
const result = await game.resolve({ op: 'end_turn' }, async (decision, eventsSoFar) => {
  await play(eventsSoFar);                            // 先把目前发生的事呈现给玩家
  return showDialog(decision);                        // 回答；返回 undefined 则撤回整条命令
});
```

回答的形式取决于 `decision.kind`：`confirm` 用布尔值，`option` 用序号或 `label`，`entities` 用 id，`point` 用 `[x, y]`，`number` 用数字，多选用数组。不必等待时可以用 `resolveSync()`。也可以自己处理：`call()` 得到 `'pending'` 后，再 `call({ op: 'answer', value })` 或 `call({ op: 'cancel' })`。

### 自定义内容与函数

```js
const engine = await Engine.create({
  packs: { 'homebrew.grim': await (await fetch('homebrew.grim')).text() },
  functions: { moon_phase: { signature: 'day:int -> int', call: (day) => day % 8 } },
});
```

内容有误时抛出 `ContentError`，`diagnostics` 列出文件、行、列与原因。`rules: 'bg3_house'` 在 SRD 之上启用内置的[《博德之门 3》式玩法](../../docs/bg3_house.md)，`srd: false` 则不载入任何内置规则。宿主函数须只依赖参数，因为命令在每次回答后会重放。

### 存档

```js
const bytes = game.save();                            // Uint8Array，原生版本也能读取
engine.createSession().load(bytes);
game.hash;                                            // 局面指纹，联机时用来核对
```

### 模块的位置

默认读取本包目录中的 `dnd5e.wasm`。用打包工具时可以自行指定：

```js
import wasm from 'dnd5e-engine/dnd5e.wasm?url';       // Vite
const engine = await Engine.create({ wasm });
```

`wasm` 可以是地址、`Response`、字节或已编译的 `WebAssembly.Module`；多个 Worker 共用同一个 `Module` 可省去重复编译。

用完后调用 `game.dispose()` 与 `engine.dispose()` 释放内存。

## 开发

```sh
node --test                 # 测试
node scripts/generate-types.mjs          # 由引擎的自描述生成 src/protocol.d.ts
node scripts/generate-types.mjs --check  # 检查是否为最新
```
