# 接口

同一套能力有两种用法：结构化的 C 接口，和一个收发 JSON 文本的函数 `dnd_call()`。JavaScript 绑定建立在后者之上。

- [概念](#概念)：[预览](#预览) · [六边形地图](#六边形地图) · [自由地图](#自由地图)
- [C 接口](#c-接口)
- [JSON 接口](#json-接口)：[命令](#命令) · [查询](#查询) · [事件](#事件) · [问题](#问题) · [状态码](#状态码)
- [可选规则](#可选规则)
- [存档](#存档)

## 概念

**内容**（`dnd_content`）是编译好的规则与图鉴，链接后不再改变，可供任意多局游戏共用。**会话**（`dnd_session`）是一局正在进行的游戏。

**id 与定义。** 生物、物品、效果、区域用数字 id 引用，0 表示“无”；失效的 id 永远不会指向别的东西。规则元素用名字引用：`"fireball"`、`"goblin_warrior"`，嵌套定义形如 `"knight.greatsword"`。

**空间。** 地图由 5 尺格组成，每张地图各自选择网格：方格，或尖顶、平顶的六边形（见[下文](#六边形地图)）；也可以不分格子，让生物自由站位（见[自由地图](#自由地图)）。位置是 `[x, y, z, 地图]`，`z` 以 5 尺为一级：省略 `z` 即地面，移动时则保持在空中或水中的现有高度；省略地图即该生物所在的地图，没有则为 1 号。体型大的生物以坐标最小的一格定位。距离按格计算，斜向同价。地图编号 0 表示不用网格（“剧场式”）：大家彼此相邻，攻击与法术照常进行。范围以所给的点为中心：球与圆柱按半径，立方体按边长；边长为偶数格时，多出的一格在坐标较大的一侧。锥形、直线与从自身发出的立方体由施放者的位置沿 `direction` 展开。

**墙与门。** `attack`、`cast`（可以物体为目标的法术）与 `damage` 可以用 `at` 指明一格墙、门、窗、铁栏、家具，引擎便在那里放一个代表它的物体（带有 AC 与生命值），此后也可以用它的编号攻击；它被摧毁时地形随之改变（`terrain_changed`）。门另有 `open_door`（每回合一次免费）与 `pick_door_lock` 两个动作，用 `at` 指明是哪一扇。

法术造成的墙是区域。冰墙、石墙同样可以打穿：摧毁一段时发出 `zone_breached`，这一段从此可以通行，`state` 的 `zones[].gaps` 列出所有缺口。

场景中其他可以破坏的东西用 `spawn` 放置：`tiny_object`、`small_object`、`medium_object`、`large_object`，易碎的在前面加 `fragile_`；`set` 可以改变它的 `ac` 与 `max_hp`。

**命令要么成功，要么什么都不发生。** 不合规则的命令返回负的状态码与原因（如 `out_of_range`、`action_already_used`），局面保持不变。

**问题。** 命令执行到需要决定时会停下提问（`pending`）。用 `answer` 继续，用 `cancel` 整个撤回。等待期间仍可查询、可存档。

**谁来回答。** 问题带有 `controller`：该生物的 `controller` 编号，0 为主持人；被支配的生物归支配者。引擎不管理玩家身份，只如实转告。

**地表。** 泼在地上的油和水、燃烧或结冰的地面是一种特殊的区域：没有形状，由它覆盖的格子组成（`state` 的 `zones[].cells` 与 `surface` 事件）。它会绕过墙壁流淌，同一格只有一种，后来的取代先前的，或者与之反应：油遇火燃成一片，水遇寒冷结冰、遇闪电带电、遇火化为蒸汽。伤害生物也会波及它脚下的地面，范围法术没有打中任何人同样如此；云雾也能起反应。有哪些地表、怎样反应由内容包决定，见[编写内容](content-authoring.md#地表)；SRD 自身没有定义反应。

**共享回合。** 启用 `shared_turns` 后，先攻顺序中连续的盟友一起开始回合，`state` 的 `combat.sharing` 列出此刻可以行动的人。直接用他们的 `actor` 下命令即可，不必声明切换；每人各自 `end_turn`。

### 预览

`preview` 用来回答“如果我这么做会怎样”：鼠标悬停时显示命中率、法术波及谁、推下悬崖落在哪里、这条路会不会挨借机攻击。

```json
{"op": "preview", "command": {"op": "attack", "actor": 1, "target": 2}}
```

响应里的 `events` 就是命令真的执行时会有的事件，前提是一切对行动者一方有利：己方的攻击与检定成功，对方的豁免失败、攻击落空。骰子取平均值；问题按最简单的方式回答（不使用可选能力），可以用命令的 `choices` 指定；敌人总会借机攻击。`chances` 依次列出途中的每次掷骰，`percent` 是掷骰者成功的概率：

```json
{"status": "ok", "events": [...],
 "chances": [{"kind": "attack", "who": 1, "against": 2, "percent": 65, "advantage": 0, "bonus": 5, "target_number": 13}]}
```

局面、骰子与存档都不受影响。C 接口是 `dnd_preview()` 与 `dnd_chances()`，JavaScript 是 `session.preview(command)`。

### 六边形地图

`map` 命令的 `grid` 决定这张地图的网格。各张地图互不影响，同一局里可以混用，生物也可以在它们之间传送。

| `grid` | 格子 | 相邻的格子 |
|---|---|---|
| `square`（默认） | 方格 | 周围八格 |
| `hex` | 尖顶六边形，排成横行，奇数行右移半格 | `[x±1, y]`；偶数行另有 `[x-1, y±1]` `[x, y±1]`，奇数行另有 `[x, y±1]` `[x+1, y±1]` |
| `hex_flat` | 平顶六边形，排成竖列，奇数列下移半格 | `[x, y±1]`；偶数列另有 `[x±1, y-1]` `[x±1, y]`，奇数列另有 `[x±1, y]` `[x±1, y+1]` |

位置仍是列与行，`width` × `height` 的地图仍是矩形，命令、查询与事件的格式不变。`hex_flat` 就是行列互换的 `hex`。与方格不同的是：

- **移动与距离。** 六个方向每格都是 5 尺，没有斜向，也就没有斜穿墙角的问题。
- **占位。** 大型占 3 格：所在格、右邻格与两者下方之间的一格（平顶：所在格、下邻格与两者右侧之间的一格）；超大型占 7 格：所在格与周围六格；巨型占 12 格：大型的三格与它们周围的一圈。
- **掩护。** 从攻击者最有利的一角向目标的六个角连线，挡住一至三条是半身掩护，四条以上是四分之三掩护，全部挡住是完全掩护。视线恰好沿两格之间的边经过时，两侧都挡住才算挡住。
- **方向。** `[dx, dy]` 照地图上的样子写：`hex` 上横向以半格、纵向以一行为单位，`[1,0]` `[1,1]` `[-1,1]` `[-1,0]` `[-1,-1]` `[1,-1]` 指向六个邻格，`[0,1]` 是正南，从两个邻格之间穿过；`hex_flat` 上横向以一列、纵向以半格为单位。从格 a 指向格 b，`hex` 上是 `[2(bx-ax) + (by&1) - (ay&1), by-ay]`，`hex_flat` 上是 `[bx-ax, 2(by-ay) + (bx&1) - (ax&1)]`。罗盘方位照旧是八个，没有邻格的两个方位沿锯齿形前进。
- **范围。** 同样看格子中心是否在范围内：20 尺的球是 61 格，20 尺的立方体是 4×4 格（中心恰在边上的，只算坐标较大的一侧）。锥形张开 60°，长度按格计算。
- **格角。** 范围也可以以格角为中心，这时在位置后补上第五个数：`[x, y, z, 地图, 角]`。方格只有 1，即坐标最小的一角；六边形有 1（上方的角，平顶为左方）与 2（下方的角，平顶为右方），其余的角属于相邻的格子。事件与 `state` 中的位置只有前四个数。
- **逐格报告。** `terrain_changed`、`zone_breached` 与 `state` 的 `zones[].gaps` 不用方块，而是逐格列出，`size` 都是 5。

以格宽为单位，格心在屏幕上的位置是 `(x + (y&1)/2, y·√3/2)`（`hex`）或 `(x·√3/2, y + (x&1)/2)`（`hex_flat`）。[`examples/shared/grid.js`](../examples/shared/grid.js) 有现成的换算：格心与角点、点选、占位、方向。

### 自由地图

`grid` 为 `free` 的地图上没有看得见的格子，适合《博德之门 3》那样自由走位、地形高低起伏的玩法。规则照旧，命令、查询与事件的格式也不变，变的是单位和形状：

- **单位是尺。** 地图的宽与高、位置的 x 和 y、高度 z 与地形的海拔都以 1 尺为单位，全部是整数。引擎内部用 1 尺见方的小格记录地形，这也是位置的精度。
- **体型是圆。** 生物的位置是身体的中心。中型及以下占直径 3 尺的圆，大型 6 尺，超大型 10 尺，巨型 15 尺；身高依次按 5、10、15、20 尺计。身体之间不能重叠。
- **距离是直线。** 从身体边缘量到身体边缘，高低差也计算在内，不足 1 尺的进位；紧贴着是 1 尺。球、锥形、直线与立方体都是真正的几何形状，可以朝任意方向；身体有一部分在范围内就会被波及。
- **走法。** `move` 的 `to` 由引擎寻路；`path` 则是一串拐点，两点之间走直线，因此可以直接交给它前端自己的寻路结果。花费按实际长度计，精确到千分之一尺；`moved` 事件每走完一段直线、或途中被打断时发出一个。借机攻击在离开触及范围的那一刻触发；“每移动 5 尺”的效果按累计路程计算。
- **坡、台阶与悬崖。** 45° 以内的坡不多花移动力。再陡的，或 5 尺以内的台阶，可以直接走上去，每升高 1 尺按攀爬计价；下降 5 尺以内也不会摔。更高的悬崖要用 `mode: "climb"` 攀爬，或者跳、飞。
- **视线从眼睛出发。** 膝盖高的起伏不挡视线，土坡与墙会挡。掩护看目标的左、中、右三处在高、低两个高度上有几处被挡：一至三处是半身掩护，更多是四分之三，全挡住是完全掩护；近旁的矮墙与路上的其他生物也算。
- **推与摔。** 被推开的生物沿准确的方向滑出去，过了边缘最多再飞 5 尺就坠落：越得过裂缝，越不过峡谷。
- **会变的地形。** 门、窗、树这样的东西占好几个小格，开关与破坏时整个一起变。`terrain_changed` 说明的是：自 `at` 起边长 `size` 尺的方块内，原来是 `was` 的部分变成了 `terrain`。区域的缺口（`zone_breached` 与 `gaps`）以 `at` 为中心。

成片的地形不必逐格列出：`terrain` 可以用 `from`、`to` 指明一个矩形，加上 `rise` 就是坡道；`heights` 与 `kinds` 则逐行给出整块地形的海拔与种类。

```json
{"op": "map", "map": 1, "width": 200, "height": 160, "grid": "free"}
{"op": "terrain", "from": [60, 0], "to": [79, 40], "height": 0, "rise": 15}
{"op": "terrain", "from": [80, 0], "to": [140, 40], "height": 15}
{"op": "terrain", "terrain": "wall", "from": [30, 50], "to": [31, 90]}
```

每个地点只有一层地面：桥下能走人、屋里分楼层，都请用不同的地图表示。

## C 接口

```c
#include <dnd5e/dnd5e.h>

dnd_content *content;
dnd_content_create(NULL, &content);        // NULL：默认分配器
dnd_content_add_srd(content);              // 内置的 SRD 5.2.1
dnd_content_add_bg3_house(content);             // 可选：内置的《博德之门 3》式玩法
dnd_content_add(content, "my.grim", text, length);
if (dnd_content_link(content) != DND_OK)   // 逐条查看诊断
    for (uint32_t i = 0; i < dnd_content_diagnostic_count(content); i++) {
        dnd_diagnostic d = dnd_content_diagnostic(content, i);
        fprintf(stderr, "%s:%u: %s\n", d.file, d.line, d.message);
    }

dnd_session *game;
dnd_config config = { .seed = 42 };
dnd_session_create(content, &config, &game);

dnd_command c = { .type = DND_CMD_SPAWN, .def = dnd_content_find(content, "monster", "ogre"),
                  .point = { .x = 5, .y = 5, .map = 1 }, .has_point = true, .a = 1 };
dnd_status st = dnd_submit(game, &c);

while (st == DND_PENDING) {                // 引擎在提问
    const dnd_decision *q = dnd_pending(game);
    int64_t answer = ask_the_player(q);
    st = dnd_answer(game, &answer, 1);
}
dnd_event e;
while (dnd_next_event(game, &e))           // 发生了什么
    show(&e);
```

- 每种命令使用 `dnd_command` 的哪些成员，见头文件中 `DND_COMMAND_LIST` 旁的注释。
- `dnd_get_entity`、`dnd_list_entities`、`dnd_list_actions`、`dnd_list_spells`、`dnd_find_path`、`dnd_distance`、`dnd_can_see` 提供结构化查询；更细的资料（人物卡、图鉴）用 `dnd_call()`。
- `dnd_config.decide` 可以注册回调，当场回答问题；返回 `DND_PENDING` 则照常停下。
- 事件与问题中的指针在下一次 `submit` / `answer` / `cancel` 前有效。
- 一个会话同一时间只能由一个线程使用；不同会话互不相干，可以共享同一份内容。
- 自定义分配器 `dnd_allocator` 用一个函数完成分配、调整与释放，并总是得到旧的大小。内存耗尽返回 `DND_E_NOMEM`，局面不变。

完整示例见 [`examples/c/skirmish.c`](../examples/c/skirmish.c)。

### 宿主函数

```c
static dnd_status moon_phase(void *user, const int64_t *args, uint32_t n, int64_t *result)
{
    *result = phase_on_day(user, args[0]);
    return DND_OK;
}
dnd_content_add_function(content, "moon_phase", "day:int -> int", moon_phase, calendar);
```

此后脚本中可以写 `when moon_phase(now / 86400) == 4`。函数须只依赖参数：命令在每次回答后会重放。

## JSON 接口

`dnd_call(session, 文本, 长度)` 接受一个请求对象，返回一个响应对象；返回的文本在下一次调用前有效。

```json
{"op": "attack", "actor": 1, "target": 2, "item": 5}
```
```json
{
  "status": "ok",
  "events": [
    {"type": "d20_test", "kind": "attack", "who": 1, "against": 2, "d20": 15, "total": 20, "target_number": 15,
     "success": true, "terms": [{"from": "dex", "value": 3}, {"from": "proficiency", "value": 2}], "cause": "shortbow"},
    {"type": "attack", "attacker": 1, "target": 2, "weapon": 5, "total": 20, "ac": 15, "cover": 0, "hit": true},
    {"type": "damage", "target": 2, "dealer": 1, "damage_type": "piercing", "amount": 7, "hp": 3}
  ]
}
```

引擎能描述自己：`{"op":"schema"}` 返回下面所有表格的机器可读版本。TypeScript 类型由它生成。

### 命令

粗体为必填。“生物”“物品”等为数字 id；带 `` `kind` `` 字样的参数取图鉴中的名字。`item` 写数字是已有的物品，写名字是一种物品。表外的参数、错误的类型、缺少的必填项都会被拒绝，并在 `error.parameter` 中指明。

#### 布置场景

| 命令 | 参数 | 作用 |
|---|---|---|
| `map` | **map**：整数，**width**：整数，**height**：整数，terrain：`terrain`，light：`dark` / `dim` / `bright`，grid：`square` / `hex` / `hex_flat` / `free` | 创建（或替换）一张由 5 尺格组成的地图，或一张以尺计量的自由地图，编号从 1 起。`grid` 是这张地图的网格：方格（默认）、尖顶六边形、平顶六边形，见“六边形地图”。 |
| `terrain` | terrain：`terrain`，cells：位置列表，from：位置，to：位置，direction：方向，rise：整数，heights：整数列表，kinds：整数列表，at：位置，width：整数，map：整数，height：整数，light：整数 | 修改格子的地形、海拔（5 尺为一级，自由地图上为尺）与光照（0 随地图，1 黑暗，2 微光，3 明亮）。用 `cells` 逐格列出，或用 `from`、`to` 指明矩形的两角，`rise` 是坡道升高多少（沿 `direction`，否则沿较长的一边）；`heights`（海拔）或 `kinds`（`map_info` 中 `terrain_names` 的序号）自 `at` 起逐行给出整块地形，每行 `width` 格。 |
| `zone` | **zone**：`zone`，at：位置，direction：方向，target：生物，actor：生物，seconds：整数，dc：整数，level：整数 | 在世界中放置一个区域：陷阱、云雾、整张地图的天气。`target` 为它跟随的生物，`actor` 为归属者，`level` 供陷阱等按等级伸缩。 |
| `spawn` | **monster**：`monster`，at：位置，name：文本，team：整数，controller：整数，level：整数 | 按数据卡放入一个生物或物件。`level` 供随法术环阶伸缩的召唤物使用。 |
| `create_character` | **class**：`class`，name：文本，at：位置，team：整数，controller：整数，species：`species`，level：整数，alignment：`lawful_good` / `neutral_good` / `chaotic_good` / `lawful_neutral` / `neutral` / `chaotic_neutral` / `lawful_evil` / `neutral_evil` / `chaotic_evil` / `unaligned`，wealth：布尔 | 创建角色；`choices` 未涵盖的选择会逐一询问。`wealth` 给予较高起始等级（5 级起）的额外金钱。 |
| `place` | **actor**：生物，**at**：位置 | 直接把生物放到某处，不算移动。 |
| `remove` | **target**：生物 | 将生物移出游戏。 |
| `set` | **property**：文本，**value**：整数，target：生物，item：物品，map：整数 | 设置属性。物品：`charges`；生物与物体：`hp` `max_hp` `ac`（0 表示照数据卡与护甲计算） `temp_hp` `team` `controller` `surprised` `inspired` `xp` `money_cp` `flying` `alignment` `exhaustion` `initiative`（同先攻值时排在最前）`treat_as_character`；地图：`lair` `underwater` `strong_wind` `heavy_rain` `sunlight` `light`；全局：`time`。 |
| `option` | **option**：`option`，**value**：整数 | 修改可选规则，见下文“可选规则”。 |
| `force_dice` | **dice_results**：整数列表 | 指定接下来若干次骰子的结果（实体骰、测试），接在先前指定的之后；空列表则全部作废。 |

#### 战斗与行动

| 命令 | 参数 | 作用 |
|---|---|---|
| `start_combat` | targets：生物列表 | 为所有生物（或 `targets`）掷先攻，战斗开始。 |
| `end_combat` | — | 结束战斗。 |
| `join_combat` | **target**：生物 | 让新来者掷先攻加入。 |
| `end_turn` | actor：生物 | 结束当前回合，进入下一个。启用共享回合时，`actor` 指明结束谁的回合。 |
| `face` | **actor**：生物，at：位置，direction：方向 | 转身面向某处或某个方向。移动、攻击与施法时生物会自己转过去；朝向只在启用 `sight_cones` 时有意义。 |
| `move` | **actor**：生物，to：位置，path：位置列表，mode：`walk` / `climb` / `swim` / `fly` / `burrow`，jump：布尔 | 沿最省的路线移动到 `to`，或沿指定的 `path`，或一次跳跃（`jump`）。不指明 `mode` 时由生物自行选择：通常步行；身在空中、目标在空中或步行到不了时飞行（须有飞行速度）；水下一律游动。 |
| `attack` | **actor**：生物，target：生物，at：位置，item：物品，ammunition：物品，mode：`two_handed` / `thrown` / `light` / `improvised`（可为列表） | 用武器攻击；不写 `item` 即徒手打击。不写 `target` 而写 `at`，则攻击该处的一段墙（见“空间”）。`mode` 可以是列表，如 `["thrown","light"]`；`improvised` 表示不按武器本来的用法使用，如抡起弓打人。怪物数据卡上的攻击用 `use`。 |
| `use` | **actor**：生物，**action**：`action`，target：生物，targets：生物列表，at：位置，direction：方向，item：物品，force：布尔 | 执行动作、附赠动作或自由动作，来源可以是生物自己、它的物品或周围环境。`force` 忽略缺失的触发条件。 |
| `cast` | **actor**：生物，**spell**：`spell`，level：整数，ritual：布尔，target：生物，targets：生物列表，at：位置，direction：方向，item：物品，force：布尔 | 以 `level` 环法术位施法；给出 `item` 时由物品施放。`force` 免除法术位与成分。 |
| `ready` | **actor**：生物，action：`action`，item：物品，spell：`spell`，level：整数，when：`manual` / `approach` / `attack` / `cast` / `move`，range：整数，target：生物，trigger：文本 | 准备动作、武器攻击（`action` 为 `attack`，`item` 为武器）或法术，都不写则准备移动；等待 `when` 所述的事在 `range` 尺内发生，`target` 表示只等待这一个生物。 |
| `trigger_ready` | **actor**：生物，target：生物，targets：生物列表，at：位置，direction：方向 | 所等待的事由主持人宣布发生。`target`、`at` 指明攻击或施法的对象与地点，或移动的去处。 |
| `stand` | **actor**：生物 | 从倒地起身。 |
| `drop_prone` | **actor**：生物 | 主动倒地。 |
| `mount` | **actor**：生物，**target**：生物，independent：布尔 | 骑乘。`independent` 表示坐骑不受骑手控制。 |
| `dismount` | **actor**：生物 | 下马。 |
| `land` | **actor**：生物 | 降落到地面。 |
| `release` | **actor**：生物，**target**：生物 | 放开被擒抱的生物。 |
| `end_concentration` | **actor**：生物 | 停止专注。 |
| `dismiss` | actor：生物，effect_id：效果，zone_id：区域 | 结束自己造成的效果或区域；不写 `actor` 则由主持人结束任意一个。 |

#### 物品与金钱

| 命令 | 参数 | 作用 |
|---|---|---|
| `give_item` | **target**：生物，**item**：`item`，base：`item`，spell：`spell`，quantity：整数，unidentified：布尔 | 凭空给予物品。`base` 指明通用魔法物品由哪种武器或护甲制成，如焰舌 + `longsword`；`spell` 为法术卷轴（`spell_scroll`）所载的法术。 |
| `transfer` | **actor**：生物，**item**：物品，target：生物，quantity：整数 | 交给他人；不写 `target` 即丢在地上。 |
| `pick_up` | **actor**：生物，**item**：物品 | 捡起触及范围内的物品。 |
| `stow` | **actor**：生物，**item**：物品，container：物品，quantity：整数 | 放入容器；不写 `container` 即取出。 |
| `equip` | **actor**：生物，**item**：物品，slot：`main_hand` / `off_hand` / `both_hands` / `armor` / `head` / `eyes` / `neck` / `cloak` / `body` / `arms` / `hands` / `belt` / `feet` / `ring` / `orbit` / `carried` | 持握或穿戴。 |
| `unequip` | **actor**：生物，**item**：物品 | 收起或脱下。 |
| `attune` | **actor**：生物，**item**：物品，now：布尔 | 在下次短休中同调，`now` 则立刻完成。 |
| `end_attunement` | **actor**：生物，**item**：物品 | 解除同调。 |
| `identify` | **actor**：生物，**item**：物品，now：布尔 | 在下次短休中鉴定，`now` 则立刻完成。 |
| `light_item` | **actor**：生物，**item**：物品，**on**：布尔 | 点燃或熄灭火把、提灯等。 |
| `buy` | **actor**：生物，**item**：`item`，base：`item`，spell：`spell`，quantity：整数 | 按标价购买；`base`、`spell` 同 `give_item`。 |
| `sell` | **actor**：生物，**item**：物品，quantity：整数 | 出售：财宝全价，装备半价。 |
| `craft` | **actor**：生物，**item**：`item`，base：`item`，targets：生物列表，keep_time：布尔 | 制作物品，`targets` 为协助者。`keep_time` 不推进时间。 |
| `scribe` | **actor**：生物，**spell**：`spell`，keep_time：布尔 | 抄写法术卷轴。 |

#### 时间与旅行

| 命令 | 参数 | 作用 |
|---|---|---|
| `short_rest` | **targets**：生物列表 | 短休。 |
| `long_rest` | **targets**：生物列表，hours：整数，resume：布尔，review：布尔 | 长休。`hours` 为休息多少小时后被打断，`resume` 继续被打断的长休；`review` 会询问可以更换的选择，如武器精通。 |
| `advance_time` | **seconds**：整数 | 在战斗外推进时间。 |
| `travel` | **targets**：生物列表，**biome**：`biome`，pace：`slow` / `normal` / `fast`，hours：整数，actor：生物，road：布尔，forage：布尔，gallop：布尔，speed：整数，vehicle：`vehicle` | 野外旅行，步速默认 `normal`。`actor` 负责导航与觅食；`gallop` 表示坐骑第一小时疾驰；`speed` 为御风而行等特殊移动的速度；`vehicle` 为众人搭乘的船只或载具。 |
| `consume` | **actor**：生物，food：整数，water：整数 | 进食饮水，单位为十分之一磅、十分之一加仑。 |

#### 成长

| 命令 | 参数 | 作用 |
|---|---|---|
| `award_xp` | **targets**：生物列表，**amount**：整数 | 平分经验值。 |
| `level_up` | **actor**：生物，class：`class`，force：布尔 | 升级。`force` 忽略经验值不足。 |
| `prepare` | **actor**：生物，class：`class`，**spells**：`spell` 列表 | 决定准备哪些法术。 |
| `copy_spell` | **actor**：生物，**spell**：`spell`，item：物品 | 把法术抄入法术书；`item` 为抄写的来源卷轴，无论成败都会耗尽。 |
| `inspire` | **target**：生物 | 给予英雄激励。 |

#### 主持人裁定

| 命令 | 参数 | 作用 |
|---|---|---|
| `check` | **actor**：生物，**skill**：文本，ability：`ability`，tool：`item`，task：`tag`，dc：整数，advantage：整数，sight：布尔，hearing：布尔，at：位置，target：生物 | 属性检定。`skill` 也接受属性或工具；`tool` 为辅助的工具；`task` 说明目的（如 `climb`）；`sight`、`hearing` 表示依赖视觉、听觉，`at` 为所看的地方。 |
| `save` | **actor**：生物，**ability**：文本，dc：整数，advantage：整数，effect：`effect`，target：生物 | 豁免检定。`effect` 为所要抵御的效果（如 `poisoned`，影响对特定状态的优势），`target` 为迫使它豁免的生物。 |
| `damage` | target：生物，at：位置，**dice**：骰式，type：`damage_type`，actor：生物 | 对生物、物体或 `at` 处的一段墙造成伤害。 |
| `heal` | **target**：生物，**dice**：骰式，actor：生物 | 恢复生命值。 |
| `apply` | **target**：生物，**effect**：`effect`，seconds：整数，dc：整数，stacks：整数，actor：生物 | 施加状态或其他效果，不做豁免。`dc` 是日后豁免的难度，省略时取 `actor` 的法术豁免 DC，没有则为 10。 |
| `unapply` | **target**：生物，**effect**：`effect` | 结束状态或其他效果。 |
| `expose` | **target**：生物，**effect**：`effect`，level：整数，dc：整数，actor：生物 | 接触毒药、疫病、诅咒或危害，含豁免；`level`、`dc` 可选。省略 `dc` 时用它自带的难度，没有的话同 `apply`。 |
| `kill` | **target**：生物，actor：生物 | 直接杀死。 |
| `revive` | **target**：生物，hp：整数 | 复活。 |
| `teleport` | **target**：生物，**to**：位置 | 传送。 |
| `push` | **target**：生物，actor：生物，at：位置，**feet**：整数 | 推离 `actor` 或某点；尺数为负则拉近。 |
| `roll` | actor：生物，**dice**：骰式 | 掷骰。 |
| `roll_table` | actor：生物，**table**：`table` | 掷随机表并执行结果。 |

每个命令都接受 `choices`：预先回答命令途中的问题，键为问题的 `prompt`：

```json
{"op": "create_character", "class": "wizard", "name": "赛弗", "level": 1, "choices": {
  "species": "elf", "background": "sage", "ability_method": "manual", "abilities.int": 17,
  "wizard.skill": ["arcana", "history"], "class_equipment": "a"}}
```

选项用标签或下标作答，生物用编号或名字，点用坐标，确认用 `true` / `false`。没有自带目标的动作（如“咆哮并攻击一次”）把命令给出的 `target`、`at`、`direction` 交给它所施放的法术或所做的攻击。

同一个问题在一个命令里反复出现时，用列表的列表依次作答，用完后重复最后一个：`"animate_objects": [["large"], ["done"]]`。

答案不合法时发出 `preset_ignored` 事件并照常提问。

### 查询

查询不改变局面，等待回答期间也可以使用。

| 查询 | 参数 | 结果 |
|---|---|---|
| `answer` | **value**：任意 | 回答等待中的问题：`true`/`false`、选项名、序号、数字、`"#ID"`（代表该物品或生物的选项），或它们的列表。 |
| `cancel` | — | 撤回正在提问的命令，连同它已做的一切。 |
| `preview` | **command**：任意 | 预览另一条命令：假如对行动者一方来说一切顺利，会发生什么。局面不变，见[预览](#预览)。 |
| `state` | — | 时间、战斗、所有生物、区域与地上的物品。`combat.turn` 是当前行动者；它若已被移除则没有这一项，用 `end_turn` 轮到下一个。 |
| `map_info` | map：整数，light：布尔 | 网格 `grid`，每格的地形与海拔；`light` 为真时附光照。各格逐行排列。 |
| `sheet` | **actor**：生物 | 一个生物的全部资料。 |
| `actions` | **actor**：生物 | 现在能做什么，不能做的原因，以及行动经济。 |
| `attacks` | **actor**：生物 | 每件武器的攻击加值、伤害、触及与射程；`thrown` 表示射程是投掷出去的距离。 |
| `path` | **actor**：生物，to：位置，target：生物，within：整数，mode：`walk` / `climb` / `swim` / `fly` / `burrow` | 到某格（或其 `within` 尺内）最省的路线，以及所用的移动方式 `mode`。写 `target` 则走到那个生物身边，近得够得着它（或在 `within` 尺内）。能绕开火焰、酸液之类的地面时会绕开。 |
| `reachable` | **actor**：生物，mode：`walk` / `climb` / `swim` / `fly` / `burrow`，budget：整数 | 可到达的格子，形如 `[x, y, 花费]`；不指明 `mode` 时计入该生物的各种移动方式。 |
| `targets` | **actor**：生物，action：`action`，spell：`spell`，item：物品 | 某个动作或法术此刻可以指向谁。 |
| `distance` | **actor**：生物，**target**：生物 | 距离（尺）。 |
| `can_see` | **actor**：生物，**target**：生物 | 能否看见。 |
| `encounter` | — | 怪物经验值与队伍的遭遇预算。 |
| `definition` | **kind**：种类，**id**：文本 | 图鉴中的一个条目。 |
| `definitions` | **kind**：种类，details：布尔，from：整数，count：整数 | 某一类的全部条目。 |
| `save_game` | — | 整局游戏的文本存档。 |
| `load_game` | **data**：文本 | 读取存档。 |
| `hash` | — | 局面指纹。 |
| `version` | — | 引擎版本。 |
| `schema` | — | 接口的自描述，类型定义由此生成。 |

`actions` 的每一项带有 `available` 与 `reason`（不可用的原因）、`target`、`range`、`area` 等，足以生成菜单；`or_point` 表示选生物或选地点都可以，`no_target` 表示附近没有合适的目标，`triggered` 表示它是对某事的反应，引擎会在时机到来时询问。

`definition` 与 `definitions` 就是图鉴：法术、怪物、物品、职业等的全部机械数据，`kind` 可取：`ability` `skill` `damage_type` `school` `creature_type` `language` `mastery` `terrain` `tag` `resource` `effect` `action` `zone` `spell` `item` `monster` `class` `subclass` `species` `background` `table` `option` `fn` `service` `vehicle` `biome`。

地表与云雾的条目（`zone`）写明它的 `element`、持续的 `seconds`，以及 `reactions`：遇到什么（`to`）变成什么（`becomes`）、是否蔓延、上方升起什么（`releases`）。

### 事件

每个事件都有 `type`，可能有 `cause`（负责的规则元素）、`terms`（数值由哪些部分组成；`dice`、`sides` 为所掷的加值骰，`dice` 为负表示减去）、`rolls`（各骰结果）。值为空的成员省略：没有 `success` 即为失败。

事件足以还原局面：位置、生命值、状态、专注、区域、物品、金钱、效果的每次变化都有事件，前端可以只听事件而不必反复查询（随机对局测试时刻核对这一点）。`rest` 与 `level_gained` 之后资源整体更新，应重新查询人物卡。命令停在问题上时，已给出的事件是暂定的：`cancel`，或作答之后命令终被拒绝（响应带有 `error`），都使它们全部作废。

| 事件 | 成员 | 含义 |
|---|---|---|
| `entity_added` | `who` `name` `at` | 生物或物件加入 |
| `entity_removed` | `who` | 移出游戏 |
| `combat_started` | `participants` | 战斗开始 |
| `combat_ended` | `rounds` | 战斗结束 |
| `initiative` | `who` `total` `surprised` | 先攻结果 |
| `round_started` | `round` | 新一轮 |
| `turn_started` | `who` `round` | 回合开始 |
| `turn_ended` | `who` | 回合结束 |
| `d20_test` | `kind` `who` `against` `ability` `skill` `d20` `other` `advantage` `total` `target_number` `success` `revised` | d20 检定。`kind`：attack、save、check、initiative、death_save；`advantage` 为 1/0/-1，`other` 是舍去的那枚；`revised` 表示结果被事后改变 |
| `dice` | `purpose` `who` `sides` `bonus` `total` | 其他掷骰 |
| `attack` | `attacker` `target` `weapon` `total` `ac` `cover` `hit` `critical` | 攻击结果，`ac` 已计入掩护 |
| `damage` | `target` `dealer` `damage_type` `amount` `rolled` `temp_absorbed` `hp` `resisted` `vulnerable` `immune` `critical` | 受到的伤害；`rolled` 为减免前的数值 |
| `healing` | `target` `healer` `amount` `hp` | 恢复生命值 |
| `hp_changed` | `target` `hp` | 生命值因伤害与治疗以外的原因改变（如上限降低、击晕） |
| `temp_hp` | `target` `amount` | 临时生命值变为 `amount` |
| `downed` | `who` | 降至 0 点生命值 |
| `stabilized` | `who` | 伤势稳定 |
| `died` | `who` `killer` | 死亡 |
| `revived` | `who` `hp` | 复活 |
| `death_saves` | `who` `successes` `failures` | 死亡豁免累计 |
| `effect_gained` | `who` `source` `effect` `effect_id` `seconds` `stacks` | 获得效果 |
| `effect_lost` | `who` `effect` `effect_id` | 失去效果 |
| `condition` | `who` `condition` `active` | 状态开始或结束 |
| `concentration` | `who` `spell` `active` | 专注开始或结束；`spell` 为法术，或怪物所专注的动作 |
| `action` | `who` `action` `cost` `with_item` | 执行动作 |
| `spell_cast` | `who` `spell` `level` `slot_spent` `ritual` `with_item` | 施放法术 |
| `spell_failed` | `who` `spell` `reason` | 法术失败 |
| `moved` | `who` `from` `to` `cost` `mode` | 移动一格；`mode` 为 walk、climb、swim、fly、burrow、jump，或 mount（上马）、dismount（下马）、carried（随坐骑或携带者移动）、along（随施法者同行）、fall（坠落）、placed（主持人放置） |
| `teleported` | `who` `from` `to` | 传送 |
| `pushed` | `who` `from` `to` | 被推、拉、抬升或挤开；推拉每 5 尺一个事件 |
| `fell` | `who` `feet` | 坠落 |
| `turned` | `who` `degrees` | 因 `face` 命令转身；角度自正东起顺时针 |
| `zone_added` | `zone` `zone_type` `source` `at` `shape` `size` `width` `dir_x` `dir_y` | 区域出现 |
| `zone_moved` | `zone` `at` `dir_x` `dir_y` | 区域移动或转向 |
| `zone_removed` | `zone` | 区域消失 |
| `surface` | `zone` `zone_type` `map`，另有 `cells` | 一片地表自此覆盖这些格子：`cells` 逐行列出 `[x, y, 连续格数]` |
| `zone_breached` | `zone` `at` `size` | 区域缺了一块：自 `at` 起边长 `size` 尺的方块，如墙的一段被打穿；六边形地图上每格一个事件 |
| `form_changed` | `who` `form` | 变形 |
| `resource` | `who` `resource` `used` `maximum` | 资源使用量变化 |
| `spell_slot` | `who` `level` `left` `pact` | 法术位变化 |
| `item_gained` | `who` `gained` `item_type` `quantity` | 获得物品 |
| `item_lost` | `who` `lost` `item_type` `quantity` | 失去物品；容器易手时，里面的东西也各有一个事件 |
| `item_equipped` | `who` `equipped` `slot` | 装备 |
| `item_unequipped` | `who` `unequipped` | 卸下 |
| `item_stowed` | `who` `stowed` `container` | 放进容器；没有 `container` 时是取出来，或随容器损坏而散落 |
| `item_charges` | `who` `charged` `charges` | 充能变化 |
| `item_attuned` | `who` `attuned` `active` | 同调变化 |
| `item_identified` | `who` `identified` `item_type` | 鉴定完成 |
| `money` | `who` `change_cp` `total_cp` | 金钱变化（铜币） |
| `time_passed` | `seconds` `day` `second_of_day` | 时间流逝 |
| `rest` | `who` `kind` `finished` | 休息开始或完成 |
| `xp_gained` | `who` `amount` `total` `can_level_up` | 获得经验值 |
| `level_gained` | `who` `class_def` `class_level` `character_level` | 升级 |
| `feature_gained` | `who` `feature` | 获得特性 |
| `choice_made` | `who` `prompt` `chosen` | 角色选择 |
| `table_rolled` | `who` `table` `result` `text` | 随机表结果 |
| `check_result` | `who` `purpose` `success` `margin` | 有特定用途的检定结果 |
| `readied` | `who` `action` `trigger` | 动作已准备 |
| `traveled` | `miles_tenths` `hours` `pace` `lost` | 旅行结果 |
| `crafted` | `who` `item_type` `days` `cost_cp` | 制作完成 |
| `discovered` | `who` `zone` `zone_type` | 发现隐藏的陷阱等区域 |
| `terrain_changed` | `at` `size` `was` `terrain` `depth` | 脚本改变了地形：自 `at` 起边长 `size` 尺的方块变为 `terrain`，或下沉 `depth` 尺；六边形地图上每格一个事件，自由地图上只涉及方块内原来是 `was` 的部分 |
| `preset_ignored` | `who` `prompt` | `choices` 中的答案不合法，改为询问 |
| `note` | `who` `key` `rule` `value` | 其他值得显示的信息，`key` 为稳定的标识 |
| `narrative` | `who` `rule` `text` | 由主持人裁定的效果，`text` 为说明 |

### 问题

`status` 为 `pending` 时，响应带有 `decision`：

| 成员 | 含义 |
|---|---|
| `prompt` | 问题的稳定标识，如 `opportunity_attack`、`targets`、`slot`、`wizard.skill` |
| `kind` | 见下表 |
| `entity` `controller` | 为谁决定，由谁决定 |
| `rule` `subject` | 提问的规则元素，涉及的另一个生物 |
| `min` `max` `repeat` | 选几个；`number` 时为取值范围；能否重复选同一项 |
| `options` | 选项：`label`，以及 `def`、`entity`、`item` |
| `origin` `range` `in_sight` `area` `size` | 选择位置时的限制与影响范围 |

| `kind` | 回答 |
|---|---|
| `confirm` | `true` / `false` |
| `option` | 选项的序号、`label` 或 `"#ID"`；多选用列表 |
| `entities` | 生物 id，或其列表 |
| `point` | `[x, y]`、`[x, y, z]` |
| `direction` | `[dx, dy]`，长度不限；六边形地图上的单位见“六边形地图” |
| `number` | 数字 |
| `dice` | 实体骰的结果列表（可选规则 `manual_dice`） |

答案不合法时状态为 `bad_argument`，问题依旧，可以重新回答。

### 状态码

`ok` `pending` `bad_argument` `out_of_memory` `capacity` `parse_error` `link_error` `wrong_state` `not_found` `script_error` `limit_exceeded` `bad_format` `version_mismatch` `not_your_turn` `no_action` `no_bonus_action` `no_reaction` `no_movement` `incapacitated` `out_of_range` `no_line_of_sight` `blocked` `invalid_target` `no_spell_slot` `no_uses_left` `missing_component` `requirement_not_met` `spell_not_prepared` `hands_full` `not_enough_money` `already` `attunement` `no_ammunition` `dead`

失败的响应带有 `error`：`reason`（更具体的原因，如 `already_mounted`）、`rule`、`entity`、`value`（例如所需的距离）。请求本身有误时，`parameter` 指出是哪个参数；脚本错误另有 `file` 与 `line`。

## 可选规则

用 `option` 命令修改，随存档保存。内置的 `bg3_house` 规则包给其中许多项换了默认值，见[《博德之门 3》式玩法](bg3_house.md)。

| 名称 | 默认 | 含义 |
|---|---|---|
| `manual_dice` | 0 | 1：玩家输入自己的实体骰；2：所有骰子都由外部输入 |
| `initiative_scores` | 0 | 1：用先攻值代替掷骰 |
| `group_initiative` | 1 | 同阵营的相同怪物共用一次先攻 |
| `roll_monster_hp` | 0 | 1：掷怪物的生命值而非取平均 |
| `roll_hit_points` | 0 | 1：升级时掷生命骰而非取固定值 |
| `average_monster_damage` | 0 | 1：怪物数据卡上的伤害取平均值而不掷骰 |
| `ask_knock_out` | 0 | 1：近战击倒敌人时总是询问是否只是打昏；为 0 时，命令里写 `"choices":{"knock_out":"yes"}` 同样有效 |
| `ask_to_fail_saves` | 1 | 是否询问要主动豁免失败：0 从不，1 仅限盟友的无害效果，2 总是 |
| `inspiration_on_any_die` | 0 | 1：英雄激励也能重掷伤害骰、生命骰等 |
| `strict_hands` | 1 | 姿势与材料成分需要空手或法器 |
| `strict_materials` | 1 | 材料成分需要材料包或法器 |
| `strict_preparation` | 1 | 只有刚完成长休（或升级）才能更换准备的法术；0：随时可以 |
| `strict_saddles` | 0 | 1：骑乘会飞或会游泳的坐骑需要特制鞍具 |
| `carrying_capacity` | 1 | 负重超限时速度降低；0：不计负重 |
| `survival` | 0 | 1：记录饮食，缺乏时力竭 |
| `sell_percent` | 50 | 装备的回收价百分比 |
| `long_rest_hours` | 8 | 长休时长 |
| `long_rest_wait` | 16 | 两次长休之间至少隔几小时 |
| `initiative_die` | 20 | 先攻掷几面骰 |
| `shared_turns` | 0 | 1：先攻顺序中相邻的盟友共享回合，可以任意先后、交替行动 |
| `surprise_costs_a_turn` | 0 | 1：受突袭者在自己的第一个回合结束前什么都不能做，而不是先攻劣势 |
| `natural_checks` | 0 | 1：属性检定与豁免掷出 1 必定失败，掷出 20 必定成功 |
| `cover` | 1 | 0：只有完全掩护有意义，半身与四分之三掩护没有加值 |
| `attunement` | 1 | 0：魔法物品不需要同调 |
| `count_ammunition` | 1 | 0：普通箭矢取之不尽；魔法弹药用 `ammunition` 指明，仍会消耗 |
| `free_weapon_swaps` | 0 | 1：更换武器与盾牌不花任何东西 |
| `free_off_hand` | 0 | 1：副手武器的附赠攻击不必先用主手攻击 |
| `jumps_in_moves` | 1 | 0：跳跃不能作为移动的一部分（`move` 的 `jump`），须由内容包提供单独的动作 |
| `one_slot_per_turn` | 1 | 0：一个回合里可以施放多个 1 环以上的法术 |
| `ritual_minutes` | 10 | 仪式施法多花几分钟；0：战斗之外立即完成 |
| `open_scrolls` | 0 | 1：任何人都能使用任何法术卷轴 |
| `massive_damage` | 1 | 0：角色不会因伤害过大而当场死亡 |
| `short_rest_minutes` | 60 | 短休时长 |
| `short_rest_heals` | 0 | 大于 0：短休直接恢复最大生命值的这个百分比，不用生命骰 |
| `short_rests` | 0 | 大于 0：两次长休之间最多短休几次 |
| `rest_supplies` | 0 | 大于 0：长休时每人需要的营地补给，从背包中 `supplies` 不为零的物品里扣除；不够则只恢复一半 |
| `sight_cones` | 0 | 大于 0：生物的视野有多少度，用于判断躲藏者是否被看见（脚本函数 `watches`） |

## 存档

`dnd_save()` / `dnd_load()` 处理二进制存档，`save_game` / `load_game` 是其文本形式。存档包含随机数状态，读取后的发展与不中断时完全相同；等待回答时也能保存。存档只能由**同样的内容**读取（内容有指纹），原生与 WebAssembly 之间可以互换。读取前会检查校验和与内部结构，损坏的文件被拒绝，当前游戏不受影响。
