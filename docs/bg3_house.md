# 《博德之门 3》式玩法

SRD 是给桌面准备的：先攻逐人轮流，推人要占用攻击，跳跃算在移动里，地上的油只是“困难地形”。电脑上的 D&D（《博德之门 3》是最有名的例子）节奏更快，也更看重场景：盟友一起行动，附赠动作用来推撞与跳跃，水会导电、油会起火，高处占便宜，长休要带够补给。

引擎自带一套这样的规则，叫 `bg3_house`。它是普通的内容包（[`content/bg3_house/`](../content/bg3_house)），叠在 SRD 之上，随时可以不用、修改，或者只挑其中一部分。

## 启用

```js
const engine = await Engine.create({ rules: 'bg3_house' });
```

```c
dnd_content_add_srd(content);
dnd_content_add_bg3_house(content);     // 在 SRD 之后，自己的内容之前
```

命令行工具加 `--bg3_house`。之后的一切命令、查询、事件照旧，见[接口](api.md)。

最合适的地图是[自由地图](api.md#自由地图)（`"grid":"free"`）：以尺计量、任意走位、地形高低起伏。方格与六边形同样可以用，所有规则都成立。

## 玩法

### 回合

- 先攻只掷 d4，同一阵营往往排在一起；相邻的盟友**共享回合**，可以交替行动（`combat.sharing`）。
- 被突袭的生物在第一轮什么都做不了。
- 换武器、换盾牌不花动作，副手攻击不必先用主手，箭矢取之不尽，一个回合可以施放多个有环阶的法术。
- 任何人都能读任何卷轴，魔法物品不需要同调，施法不看成分；战斗之外的仪式立即完成。
- 检定与豁免掷出 1 必败、掷出 20 必成。没有“半身掩护”，只有挡住与没挡住。

### 动作

| 动作 | 花费 | |
|---|---|---|
| `shove` | 附赠动作 | 运动检定对被动的运动或杂技。推多远看力量与对方的体重；推下悬崖、推进火里。盟友与物件不会抵抗 |
| `leap` | 附赠动作，10 尺移动 | 越过缺口、火焰与人群。多远看力量，跳上高处有限度，从太高处跳下会受伤。`move` 的 `jump` 因此不能用了 |
| `throw_item` | 动作 | 把随身物品（`item`）扔向生物（`target`）或地点（`at`）。药水会碎开，对周围每个人生效，倒下的同伴也能这样救起来 |
| `hurl` | 动作 | 举起一个生物或物件（`target`）扔到 `at`，砸伤落点上的人。敌人可以挣脱 |
| `dip` | 附赠动作 | 把武器伸进旁边的火、毒或酸里（`at`），之后几轮的攻击附带相应伤害；下水就洗掉了 |
| `set_ablaze` | 附赠动作 | 用火把或着火的武器点燃脚边的东西 |
| `help` | 动作 | 扶起倒下的同伴（恢复 1 点生命），扑灭火焰，扯开蛛网，叫醒、拉起；对敌人则是牵制 |
| `hide` | 附赠动作 | 不在任何敌人眼皮底下才能躲。敌人只看得见面前 120 度以内；身在暗处或薄雾里时，隐匿检定要高过他们的被动察觉；背后与完全黑暗处不会被发现。走进视野、或敌人转过身来，就暴露了 |
| `pick_pocket` | 动作 | 趁人不注意摸走一件没有装备着的东西 |

### 武器技

手里拿着什么武器，`actions` 里就多出什么招式，每种每次短休一次，须熟练该武器：剑与斧能割裂（`gash`，流血）、横扫（`sweep`，最多三人），长剑有剑柄敲击（`pommel_blow`，晕眩）与冲锋（`rushing_strike`，跑过去再打，令对方不稳），钝器能震慑（`skull_rattler`）、击倒（`knock_down`），细剑有佯攻（`feint`），弓弩能射腿（`leg_strike`，减速）与瞄准（`take_aim`），重武器打空了也疼（`stubborn_swing`，反应）。怪物拿着武器时同样会用。

### 高低

比目标高 8 尺以上攻击 +2，低 8 尺以上 −2。推撞、跳跃、坠落与视线都按真实高度计算。`chasm` 地形是无底深渊，掉下去就没了，尸体也找不回来。

### 地表与云雾

| | 有什么用 | 遇到什么会变 |
|---|---|---|
| 水 `water_surface` | 浸湿 | 闪电 → 带电的水，寒冷 → 冰，火 → 蒸汽 |
| 血 `blood_surface` | 流血的生物倒下时留下 | 闪电 → 带电的血，寒冷 → 冰 |
| 油、烈酒、油脂 | 困难地形，油脂会滑倒人 | 火 → 整片燃烧 |
| 火 `burning_surface` | 灼烧，点燃生物；`dip` | 水 → 熄灭并升起蒸汽，寒冷 → 熄灭 |
| 冰 `ice_surface` | 困难地形，滑倒 | 火 → 水 |
| 酸 `acid_surface` | AC −2，直到被水洗掉 | 水 → 消失 |
| 毒 `poison_surface` | 中毒；`dip` | 水 → 消失 |
| 蛛网、泥泞、铁蒺藜 | 缠住、减速、扎脚 | 蛛网遇火燃尽 |
| 火药 `powder_surface` | | 火或闪电 → 爆炸 |
| 蒸汽、带电的蒸汽 | 浸湿；麻痹其中的人 | 闪电 → 带电，风 → 吹散 |
| 毒气 `poison_gas` | 中毒 | 火 → 爆炸，风 → 吹散 |
| 烟 `choking_smoke` | 完全遮蔽 | 风 → 吹散 |

浅水、深水、流水地形会像水面一样带电、结冰。法术照样参与：油腻术能点燃，蛛网遇火烧光，臭云遇火爆炸，造水术浇灭火焰、冲走酸液，火焰箭与冷冻射线可以直接瞄准地面。

**浸湿**的生物受到的火焰伤害减半、不会着火，寒冷与闪电伤害加倍。**着火**的生物每走一步都会点燃脚下的油。**倒地**会打断专注，并失去这个回合剩下的一切。

### 物件与投掷物

`oil_barrel`、`water_barrel`、`spirits_barrel`、`poison_barrel` 打破后流出里面的东西；`powder_barrel` 遇火即爆，能引爆旁边的另一桶。`brazier`、`standing_torch` 照明，打翻了会着火，泼了水就熄灭；`chandelier` 放在半空（`"at":[x, y, z]`），打断绳子就砸下来。它们都用 `spawn` 摆放，也都能推、能扔。

投掷瓶：`oil`、`alchemists_fire`、`acid_vial`、`water_flask`、`grease_flask`、`powder_bomb`、`frost_flask`、`spark_flask`、`smoke_flask`，各有自己的 `throw` 动作，可以扔向生物或地点。

### 休息

两次长休之间可以短休两次，不花时间，各恢复一半生命。长休要消耗营地补给：每人 10 份，来自 `rations`（10）与 `camp_supplies`（40）等；不够就只算半次休息（`rest` 事件的 `kind` 为 `partial`）。随时可以更换准备的法术。

## 接到前端

[`examples/bg3_house`](../examples/bg3_house) 是一个可以玩的场景：在仓库根目录运行 `python3 -m http.server`，打开 `/examples/bg3_house/`。它的对手（[`foresight.js`](../examples/shared/foresight.js)）不懂任何规则，只是把能做的事逐一预览一遍，挑后果最好的做，因此自己就会把人推下悬崖、射爆油桶。

以下只用到通用接口，换成 SRD 规则也一样工作。

**点击敌人：走近并攻击。** `path` 可以直接指向生物，路线停在够得着它的地方，并且会绕开火焰与陷坑：

```js
const { path, cost, movement_left } = game.call({ op: 'path', actor, target: enemy });
if (cost <= movement_left) {
  if (path.length > 0) await game.resolve({ op: 'move', actor, path }, ask);
  await game.resolve({ op: 'attack', actor, target: enemy, item: sword }, ask);
}
```

**悬停：命中率与后果。** 任何命令都能[预览](api.md#预览)。返回的事件里能看到推下悬崖落在哪里、一把火会烧着哪些格子、这条路会挨谁的借机攻击：

```js
const { events, chances } = game.preview({ op: 'use', actor, action: 'shove', target: enemy });
const percent = chances?.at(0)?.percent;                        // 没有掷骰就没有这一项
const lands = events.filter((e) => e.type === 'pushed').at(-1)?.to;
```

**画地表。** `surface` 事件给出某片地表现在覆盖的全部格子，按行写成 `[x, y, 个数]`；`zone_removed` 表示它没有了。没有格子的区域（云雾）按 `zone_added` 的形状与大小画。

**菜单。** `actions` 列出此刻能做的一切，不能做的带有 `reason`。`or_point` 表示既可以选生物也可以选地点，`range` 已按这个角色的力量算好。

**潜行。** `state` 里每个生物有朝向 `facing`（度，自正东起顺时针）；视野宽度是选项 `sight_cones`。用 `face` 让巡逻的守卫转身。

**探索时也用回合。** 只让己方参加战斗即可：`start_combat` 的 `targets` 写上队伍的人。

## 改成自己的

它的每一部分都可以单独改动，写在自己的包里即可：

```grim
patch option initiative_die = 20           // 先攻还是用 d20
patch option rest_supplies = 0             // 长休不用补给
patch action leg_strike { uses 3 per long }
patch zone burning_surface { lasts 5 rounds }
```

只想要其中几样时，不必启用整套规则：把 [`content/bg3_house/`](../content/bg3_house) 里需要的文件当作自己的包载入（`surfaces.grim` 与 `rules.grim` 互相依赖），或者照着写。地表、`innate` 效果与可选规则的写法见[编写内容](content-authoring.md#地表)。

本项目与《博德之门 3》及其开发商没有关系；这套规则只借鉴了这类游戏通行的玩法，没有使用其中的文字或素材。
