# DND5e Engine

用 C23 从零写成的 D&D 5e 规则引擎，实现 SRD 5.2.1。它是纯逻辑的：接收命令，按规则推演，返回事件；不含界面、不联网、不读时钟。同一份代码编译为原生库和一个独立的 WebAssembly 模块，两者的结果逐字节一致。

- **完整。** 12 个职业 1–20 级、9 个种族、339 个法术、330 张怪物与动物数据卡、全部魔法物品，以及战斗、施法、探索、休息、旅行、制作、陷阱、环境、骑乘等规则。逐章清单见[覆盖情况](docs/coverage.md)。
- **可扩展。** 内核只懂机制，全部内容都用配套的 Grimoire 语言写成，包括 SRD 自身。增加、修改、替换任何内容都不必改动 C 代码；也可以完全不用 SRD，写一套自己的规则。
- **桌面与电脑两种玩法。** 默认按 SRD 裁决；启用内置的 `bg3_house` 规则包，就是《博德之门 3》那类游戏的玩法：盟友共享回合，附赠动作推撞与跳跃，高地优势，油会起火、水会导电，投掷、涂抹、潜行与武器技，营地补给。见[《博德之门 3》式玩法](docs/bg3_house.md)。
- **网格自选，也可以没有网格。** 每张地图可以是方格、尖顶或平顶的六边形，也可以是以尺计量、地形高低起伏、任意走位的自由地图，同一局里可以混用；移动、占位、掩护、范围与寻路都随之计算。
- **与前端解耦。** 只有命令、查询、事件、问题四个概念。C 接口与 JSON 接口能力相同，接口能描述自己，TypeScript 类型由此生成。
- **确定性。** 相同的种子与命令得到相同的对局，可重放、可回滚、可联机校验；任何时刻都能存档，包括等待玩家决定的时候。
- **经过验证。** 约一万项场景检查逐条对照 SRD 原文，覆盖 95% 以上的内容脚本；每个法术、每件魔法物品、每张数据卡的每个动作都实际执行过；全部场景与大量随机对局在原生与 wasm 上回放，结果逐字节一致。
- **轻巧。** 核心不依赖 C 标准库与操作系统；wasm 模块 1.6 MB（gzip 后约 0.5 MB），不需要 Emscripten。

## 一瞥

JavaScript / TypeScript（浏览器、Node、任何有 WebAssembly 的地方）：

```js
import { Engine } from './bindings/js/src/index.js';

const engine = await Engine.create();                                                   // { rules: 'bg3_house' } 则是另一种玩法
const game = engine.createSession({ seed: 42 });

game.call({ op: 'map', map: 1, width: 20, height: 12, light: 'bright' });              // grid: 'hex' 则为六边形，'free' 则不分格子
game.call({ op: 'spawn', monster: 'goblin_boss', at: [8, 5, 0, 1], team: 2 });
await game.resolve({
  op: 'create_character', class: 'wizard', name: '赛弗', at: [3, 5, 0, 1], team: 1,
  choices: { species: 'elf', class_cantrips: ['fire_bolt', 'light', 'mage_hand'] },   // 其余选择会逐一询问
}, askThePlayer);

const { events } = await game.resolve({ op: 'cast', actor: 2, spell: 'fire_bolt', target: 1 }, askThePlayer);
// → spell_cast、d20_test、attack、damage …… 前端据此播放动画、写战报
```

C：

```c
dnd_content *content;
dnd_content_create(NULL, &content);
dnd_content_add_srd(content);
dnd_content_link(content);

dnd_session *game;
dnd_session_create(content, &(dnd_config){ .seed = 42 }, &game);
puts(dnd_call(game, "{\"op\":\"spawn\",\"monster\":\"owlbear\"}", 34));
```

自定义内容：

```grim
spell ember_step "Ember Step" {
  level 2; school conjuration; classes [sorcerer wizard]
  components V; cost bonus
  range 30; target point ground seen
  use {
    each t in enemies_near(self, 5) { if !save(t, dex) { damage(t, 2d6 fire) } }
    teleport(self, point)
  }
}

patch monster ogre { hp 90; resist [fire] }
```

## 构建

需要 GCC ≥ 15 或 Clang ≥ 19（用到了 C23 的 `#embed` 与 `constexpr`）、CMake ≥ 3.25、Ninja。系统默认的编译器较旧时，在第一条命令前指明，如 `CC=gcc-15 cmake --preset release`。

```sh
cmake --preset release && cmake --build --preset release     # 库、工具、示例、测试
ctest --preset release -j

cmake --preset wasm && cmake --build --preset wasm           # 只需 Clang 与 wasm-ld
(cd bindings/js && node --test)
```

`cmake --install` 之后，其他项目可以用 `find_package(dnd5e)` 并链接 `dnd5e::dnd5e`。头文件兼容 C99 与 C++11。

编译出的工具：`dnd5e-cli` 从标准输入逐行读取 JSON 请求；`grimc` 检查内容文件；`grimdoc` 生成语言参考。

```sh
echo '{"op":"definition","kind":"spell","id":"fireball"}' | build/release/dnd5e-cli
```

## 示例

| | |
|---|---|
| [`examples/browser`](examples/browser) | 浏览器里的战棋小演示，可以切换网格：在仓库根目录运行 `python3 -m http.server`，打开 `/examples/browser/` |
| [`examples/bg3_house`](examples/bg3_house) | 用 `bg3_house` 规则在自由地图上打一场伏击：共享回合、推下深渊、点燃油桶，指针所到之处都能预览后果。同样启动后打开 `/examples/bg3_house/` |
| [`examples/node/arena.mjs`](examples/node/arena.mjs) | 两队怪物在终端里对战：`node examples/node/arena.mjs 7 knight,priest ogre,bugbear_warrior hex` |
| [`examples/c/skirmish.c`](examples/c/skirmish.c) | 只用 C 接口的小规模战斗 |

## 文档

- [接口](docs/api.md)：命令、查询、事件、问题、可选规则、存档
- [《博德之门 3》式玩法](docs/bg3_house.md)：`bg3_house` 规则包有什么，前端怎么接
- [编写内容](docs/content-authoring.md)：从第一个法术到职业、怪物、陷阱
- [语言参考](docs/language-reference.md)：全部事件、字段、数值、函数
- [架构](docs/architecture.md)：引擎如何工作，如何保证一致
- [覆盖情况](docs/coverage.md)：SRD 逐章对照，交由主持人裁定的部分
- [JavaScript 绑定](bindings/js/README.md)

## 许可

`content/srd521/` 取材于 Wizards of the Coast LLC 的《System Reference Document 5.2.1》，按 [CC-BY-4.0](https://creativecommons.org/licenses/by/4.0/legalcode) 使用，署名见 [NOTICE.md](NOTICE.md)。使用本引擎的产品如包含这些内容，也需要保留该署名。本项目与 Wizards of the Coast、Larian Studios 无关，也未获其认可。
