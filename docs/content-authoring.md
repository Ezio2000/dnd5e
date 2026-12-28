# 用 Grimoire 编写内容

Grimoire 是引擎的内容语言，文件后缀 `.grim`。内置的 SRD 5.2.1 全部用它写成，所以 [`content/srd521/`](../content/srd521) 就是最好的范例集。词汇的完整清单见[语言参考](language-reference.md)。

- [第一个法术](#第一个法术) · [检查与载入](#检查与载入) · [修改现有内容](#修改现有内容)
- [定义](#定义) · [动作](#动作) · [法术](#法术) · [效果](#效果) · [区域](#区域) · [物品](#物品) · [怪物](#怪物) · [职业与特性](#职业与特性) · [其他](#其他)
- [脚本](#脚本) · [常见写法](#常见写法)

## 第一个法术

```grim
spell frost_lance "Frost Lance" {
  text "一支冰枪刺向目标，并让它行动迟缓。"
  level 1; school evocation; classes [sorcerer wizard]
  components V S
  range 90
  target creature seen
  use {
    if spell_attack(target) {
      damage(target, (3 + up)d8 cold)
      apply(target, chilled, until: end_of(target), free: true)
    }
  }
}

effect chilled "Chilled" {
  penalty speed 10
}
```

花括号里每行一个**属性**，也可以用分号隔开。`use { … }` 是法术生效时运行的脚本：做一次法术攻击，命中则造成 3d8 寒冷伤害，每升一环多 1d8（`up` 是升环数），并施加效果 `chilled` 直到目标下回合结束。

法术位、专注、反制法术、重击翻倍、掩护、抗性、人物卡与图鉴，都由引擎处理，脚本里只写这个法术特有的部分。

## 检查与载入

```sh
grimc my.grim                 # 在 SRD 之上检查；报告文件、行、列
grimc --bare core.grim …      # 不带 SRD，单独检查一套规则
dnd5e-cli --pack my.grim      # 载入后逐行收发 JSON，便于试验
```

程序中用 `dnd_content_add()`，JavaScript 中用 `Engine.create({ packs: { 'my.grim': text } })`。

## 修改现有内容

```grim
patch monster ogre { hp 90; speed 50 }            // 只改这些属性，其余保留

patch spell fireball { range 300 }

override item torch "Everburning Torch" {         // 整个换掉
  cost 5 gp; weight 1; light 20 20; slot off_hand
  simple melee; damage 1 fire
}

monster elder_ogre "Elder Ogre" extends ogre {    // 以现有定义为起点
  size huge; hp 150; ac 14
}
```

后载入的内容可以修改先载入的。重复定义同一个名字而不写 `patch` 或 `override` 是错误，避免无意的冲突。

## 定义

```
种类 名字 ["显示名"] [(参数)] [extends 基础] { 属性… }
```

| 类别 | 种类 |
|---|---|
| 效果 | `effect` `condition` `feature` `trait` `feat` `curse` `contagion` `poison` `hazard` |
| 动作 | `action` `bonus_action` `reaction` `free_action` `attack` `legendary_action` `lair_action` |
| 魔法与区域 | `spell` `zone` |
| 物品 | `item` `weapon` `armor` `shield` `tool` `ammunition` `potion` `scroll` `ring` `rod` `staff` `wand` `wondrous` `treasure` `mount_gear` |
| 生物 | `monster` `object` |
| 角色 | `class` `subclass` `species` `background` |
| 其他 | `table` `fn` `resource` `option` `service` `vehicle` `biome` |
| 基础词汇 | `ability` `skill` `damage_type` `school` `creature_type` `language` `mastery` `terrain` `tag` |

定义可以嵌套：写在怪物里的攻击、写在法术里的效果都只属于它，名字是 `父.子`（`frost_lance.chilled`）。引用时在自己的范围内写短名即可；不同种类重名时写 `item@net`、`monster@net`。

通用属性：`text "…"` 说明；`tags [a b]` 标签，供其他内容查询；`narrative` 表示效果由主持人裁定，引擎只发出 `narrative` 事件。

单位直接写在数字后：`30 ft`（可省略）、`1 minute`、`8 hours`、`10 gp`、`1 mile`。骰子写作 `2d6 + 3`，个数可以是表达式：`(2 + up)d8`。

## 动作

```grim
action whirling_blade "Whirling Blade" {
  cost action                       // action bonus reaction free object attack legendary N move N
  uses pb per long                  // turn round short long dawn day combat ever；另有 recharge 5、cooldown 1 hour
  requires held(self) != none "needs_a_weapon"
  area emanation 10 enemies         // 以自己为中心 10 尺内的敌人
  dc 8 + pb + mod(dex)
  use {
    each t in targets {
      if !save(t, dex) { damage(t, 2d6 slashing) }
    }
  }
}
```

**目标**：`target none | self | creature | object | any | corpse | point | item`，后面可以加
`count N`、`any_number`、`optional`（一个都不选也行）、`ally`、`enemy`、`other`、`willing`、`seen`、`held_inside`（也够得着被怪物吞没、裹住的生物）、`max_size large`、`within 30`（彼此距离）、`where 条件`（候选者为 `it`）、`or_point`（选地点也行，此时 `target` 为 `none`）。`point` 后面写 `exact` 则必须正好是那一点，否则中途有遮挡时会落在遮挡物的近侧。

几个动作共用同一份次数时，写在一个动作里，其余的写 `shares 那个动作`。`cost object` 是摆弄一件东西：每回合第一次免费，之后算“运用”动作。

**范围**：`area sphere R | cube S | cone L | line L 宽 | cylinder R 高 | emanation R | wall 长 高 [厚] | ring R 高`。

**反应**写明触发时机：

```grim
reaction riposte "Riposte" {
  trigger attack_miss as target when melee
  use { strike(self, attacker, held(self)) }
}
```

多个时机用 `|` 隔开，各带各的 `when`：`trigger attack_hit as target | cast as observer when self in targets`。

**攻击**（多用于怪物）自带检定与伤害：

```grim
attack tail_spike "Tail Spike" {
  melee_or_ranged +7 reach 10 range 60 120
  hit 2d8 + 4 piercing, 1d6 poison
  on_hit { if !save(target, con, 14) { apply(target, poisoned, dur: 1 minute, dc: 14) } }
}
```

## 法术

在动作的基础上增加：`level`、`school`、`classes`、`ritual`、`components V S M "材料" [cost 100 gp] [consumed]`、`duration`。

```grim
spell searing_ward "Searing Ward" {
  level 2; school abjuration; classes [cleric paladin]
  components V S M "a pinch of ash"
  duration concentration 1 minute   // instant（默认）、10 minutes、dispelled、special
  range 30
  target creature willing count 1 + up
  use { each t in targets { apply(t, warded) } }

  effect warded "Searing Ward" {
    bonus ac 1
    on attack_hit as target when melee { damage(attacker, 1d6 fire) }
  }
}
```

法术中 `apply()` 与 `create_zone()` 产生的东西自动随法术结束（专注中断、被驱散、到期）；若应当独立存在，加 `free: true`。

## 效果

效果是附着在生物身上的一切。常用属性：

```grim
effect battle_trance "Battle Trance" (bonus_dice) {     // 参数由 apply(…, var: 3) 给出
  duration 1 minute
  bonus attack 1d4 when with_weapon                      // 只在条件成立时
  bonus damage 2
  advantage save.wis
  disadvantage attack as target                          // 别人攻击自己时
  resist [cold fire]
  immune_condition [frightened]
  floor speed.walk 40                                    // 至少 40
  set ability.str 21                                     // 若更低则视为 21
  flag no_opportunity
  conditions [invisible]
  vars hits = 0, foe: ent                                // 自己的变量，可以注明类型

  on attack_hit once turn { add_damage(1d6 psychic); hits += 1 }
  on damaged when amount >= 20 { end }                   // 结束本效果
  save_ends con dc 15                                    // 每回合结束时豁免

  bonus_action shout "War Shout" {                       // 持续期间可用的动作
    use { each t in enemies_near(self, 30) { frighten(t, until: end_of(self)) } }
  }
}
fn frighten(t: ent, until: until) { apply(t, frightened, until: until, free: true) }
```

变量与参数默认按数值保存，用到什么类型就当作什么。要访问它的属性时须注明类型，如 `(shape: monster)` 之后才能写 `shape.hp`，因为生物、物品、数据卡都有同名的属性。

`while charmed` 用于“处于魅惑状态期间……”：效果附带这一状态，其余一切都系于它，对该状态免疫的生物整体不受影响，暂时免疫时效果休眠；各自独立的状态则写在 `conditions […]` 里。

`active 条件` 使整个效果只在条件成立时起作用，例如灵光的来源失能时失效。

`multi` 允许同一效果多份并存；`keep` 重复施加时保留原有的一份；`endures` 表示专注保持到法术时限结束后，效果不再需要专注，直到被解除。

**钩子** `on 事件 [as 角色] [once turn|round|short|long|dawn|combat] [ask "提示"] [when 条件] { … }`。带 `ask` 的先征求玩家同意，适合“你可以……”。钩子里能读到当前检定、攻击、伤害的字段，也能改变它们：

| 时机 | 能做什么 |
|---|---|
| `d20_roll` `attack_roll` `save_roll` `check_roll` | `advantage()` `disadvantage()` `bonus(n)` `succeed()` `fail()` |
| `d20_rolled` `attack_rolled` … | `bonus(n)` `reroll()` `set_d20(n)` |
| `damage_roll` | `add_damage(…)` `maximize()` `set_damage_type(…)` |
| `take_damage` | `reduce(n)` `negate()` `scale_damage(…)` |
| `apply` | `cancel()` 阻止效果生效 |

## 区域

```grim
zone acid_mist "Acid Mist" {
  area sphere 15
  obscured light
  difficult
  once_per_turn
  on enter|start_inside when !who.is_object { save_half(who, con, 2d6 acid) }
  inside { disadvantage check.perception }               // 身处其中者获得的效果
}
```

在脚本中用 `create_zone(acid_mist, at: point)` 放置；`on: self` 让它跟随生物。`affects allies|enemies|others|chosen` 限定影响谁。区域也可以有动作、光照、墙体（`blocks_move`、`blocks_sight`、`cover total`）；加上 `expels`，区域出现时把只有一部分在内的生物推到外面，力场笼就是这样。墙可以打穿：`section 10 ice_wall_section` 说明每 10 尺一段由哪个物体（`object`，带有 AC、生命值、抗性）代表，它被摧毁时墙上留下缺口；脚本用 `breach(zone, point, 尺数)` 直接开口，如蛛网烧掉的一块。写了 `endures` 的区域在法术维持到时限后永久留存（石墙）。地形同理：`terrain door "Door" { blocks_move; cover total; breaks wooden_door floor }`，被打破后变成 `floor`。`create_zone(ward, var: 值)` 在区域生效之前就给它的第一个变量赋值，之后再改用 `set_zone_var`。陷阱是 `secret` 的区域，用 `detect perception 15` 说明如何发现。

## 地表

写了 `surface` 的区域铺在地面上：`area` 只说明它最多流多远，实际覆盖哪些格子由墙壁与地势决定。飞在空中的生物碰不到它。

```grim
zone oil_puddle "Oil" {
  surface
  area sphere 10
  element oil                                            // 它是什么，供别的地表与之反应
  difficult
  lasts 10 rounds                                        // 没有另外指明时持续多久
  reacts fire -> burning_puddle spreads                   // 一处着火，相连的整片都烧起来
}
zone burning_puddle "Burning Oil" {
  surface; hazard                                        // hazard：自己找路的生物会绕开
  area sphere 10; element fire; lasts 3 rounds
  reacts [water cold] -> none releases steam_cloud       // 被扑灭，升起一团蒸汽
  on appear|enter|start_inside { damage(who, 1d4 fire) }
}
zone steam_cloud "Steam" { area sphere 10; obscured heavy; lasts 2 rounds; reacts wind -> none }
```

- `reacts 元素 -> 区域` 说明碰到什么会变成什么：`none` 是消失，不写箭头则保持原样、只运行脚本。`spreads` 让相连的同种地表一起变；`for 2 rounds` 指定新地表的时长；`releases` 在上方留下一团云；最后可以加一段脚本，其中 `zone` 是新的区域，变为 `none` 时则是旧的。
- 元素是伤害类型、`water` 与 `wind`（下雨与起风时引擎会用到）、某种区域的 `element`，或用 `tag wind "Wind"` 声明的词。受到伤害的生物脚下、伤害性范围效果之内的地面自动接触相应的元素；有 `element` 的普通区域（一堵火墙）出现时也一样。脚本用 `strike_ground(point, "wind", 尺数)` 直接触发。
- 新的地表泼在旧的上面时，先看旧的对新的有没有反应，再看新的对旧的，都没有就取而代之。
- `leaves 区域` 是时间到了以后留下的东西，如带电的水重新变回水。
- 不是地表的区域（云雾）整个一起反应。
- 地形也能参与：`terrain shallow_water "Shallow Water" { liquid; surface pond }` 让池塘像 `pond` 那样反应，而水永远在那里。`bottomless` 的地形是深渊，坠入者一去不返。
- 脚本用 `surface_at`、`surface_kind`、`ground_is`、`stands_in` 查询，用 `clean_ground` 清除。

## 世界的规矩

写了 `innate` 的效果属于每一个生物，无论角色、怪物还是变形之后的模样，适合改变通则的房规：

```grim
effect high_ground "High Ground" {
  innate
  bonus attack 2 when height_over(self, target) >= 10
}
```

## 物品

```grim
weapon thunder_maul "Thunder Maul" {
  rarity rare; attunement
  base maul; magic_bonus 1                               // 以某种武器为基础；也可写 base weapon martial melee
  charges 5; recharge 1d4 + 1 dawn
  text "命中时可消耗 1 点充能，造成雷鸣伤害并击退目标。"

  on attack_hit ask "thunder_maul" when weapon == item && item.charges > 0 {
    use_charges(item, 1)
    add_damage(2d6 thunder)
    push(target, 10)
  }
}

potion stone_skin_brew "Stoneskin Brew" {
  rarity uncommon; consumable; weight 1/2; cost 150 gp
  bonus_action drink "Drink" {
    target creature with_self; range touch
    use { apply(target, stone_brewed, dur: 10 minutes, free: true) }
  }
}
effect stone_brewed "Stoneskin Brew" { resist [bludgeoning piercing slashing]; penalty speed 10 }
```

除物品自身的属性（价格、重量、槽位、伤害、护甲、充能……）外，其余属性构成“佩戴者获得的效果”，在装备并同调后生效；写在 `while_carried { }` 中的只需携带。`casts fireball charges 3` 让物品施放法术，后面还可以写 `level 5`、`dc 15`、`attack 7`、`per_level 1 max 9`（多花充能以更高环阶施放）、`uses 1 per dawn`、`self`（只对自己）、`area 60`（改变范围大小）、`where 条件`（限定目标）。佩戴中的物品的 `tags` 也算作佩戴者的标签。

## 怪物

```grim
monster ash_wolf "Ash Wolf" {
  size large; type elemental; alignment "Neutral Evil"
  ac 14; init +3; hp 45 6d10 + 12; speed 50
  abilities 17 15 14 6 12 8
  saves dex 5; skills perception 5 stealth 5
  resist [cold]; immune [fire]; immune_condition [exhaustion]
  senses darkvision 60 passive 15
  languages none
  cr 3 xp 700 pb 2

  trait smoulder "Smoulder" {
    on damaged as target when melee { damage(dealer, 1d6 fire) }
  }
  multi bite*2
  attack bite "Bite" {
    melee +5 reach 5
    hit 1d10 + 3 piercing, 1d6 fire
  }
  action ember_howl "Ember Howl" {
    recharge 5
    area cone 30; dc 12
    use { save_half(targets, dex, 6d6 fire) }
  }
}
```

`multi` 描述多重攻击：`multi bite, claw*2`、`multi (bow|sword)*3`。传奇动作写 `legendary 3` 与 `legendary_action`。常见特性可以引用：`trait pack_tactics`、`trait regeneration(10)`。

## 职业与特性

```grim
subclass ember_guard "Ember Guard" of fighter {
  level 3 [kindled_blade]                                // 各等级获得的特性
  level 7 [ash_step]

  feature kindled_blade "Kindled Blade" {
    resource embers { max pb; long all }                 // 数量与恢复方式
    bonus_action kindle "Kindle" {
      spend kindled_blade.embers
      use { apply(self, kindled, dur: 1 minute, free: true) }
    }
  }
  feature ash_step "Ash Step" { bonus speed 10; resist [fire] }
}
effect kindled "Kindled Blade" {
  on damage_roll when with_weapon { add_damage(1d6 fire) }
}
```

特性就是永久的效果。角色创建与升级中的选择写作 `choose`：

```grim
feat scholar_of_ash "Scholar of Ash" {
  category general; level 4
  requires self.int >= 13 "needs_intelligence_13"
  choose skill 1 from [arcana history nature religion]
  choose cantrip 1 list wizard
  grant_spell burning_hands uses 1 per long ability int
}
```

`species`、`background`、`class` 的写法见 `origins.grim` 与 `class_*.grim`。

## 其他

```grim
table camp_events "Camp Events" {
  dice 1d6
  row 1..3 "一夜平安。"
  row 4..5 "有人偷走了口粮。" { narrate("清点一下口粮。") }
  row 6 "篝火旁多了一枚金币。" item@gold_piece
}

fn cantrip_dice(sides: int, bonus: int = 0) -> dice = dice(tier, sides) + bonus

option gritty_healing = 0        // 新的可选规则，脚本中用 rule(gritty_healing) 读取
```

## 脚本

```grim
action demonstration "Demonstration" {
  universal
  use {
    let n = roll(2d4)                                // 类型由右侧推断；也可写 let n: int = …
    n += 1
    if n > 6 && self.hp < self.max_hp { heal(self, n) } else if n == 3 { note("three") }

    each t in creatures_near(self, 30) where is_enemy(self, t) { note("foe", t.hp, t) }
    for i in 1..3 { note("count", i) }               // 含两端
    while n > 0 { n -= 2; if n == 2 { break } }

    choose "stance" {                                // 向玩家提问
      "guard" { apply(self, dodging_stance, until: start_of(self)) }
      "rush" when speed_by(walk) > 0 { bonus_speed(self) }
    }
  }
}
effect dodging_stance "Guarded Stance" { bonus ac 2 }
effect rushing "Rush" { bonus speed 15 }
fn bonus_speed(t: ent) { apply(t, rushing, until: end_of(t), free: true) }
```

- 运算：`+ - * / %`（除法向下取整），`== != < <= > >=`，`&& || !`，`条件 ? 甲 : 乙`，`x in [a b]`。
- 骰子可以相减：`5 - 1d4`、`bonus attack -1d4`；面数不同的骰子不能合成一个表达式，分别 `roll()` 后再相加。
- 伤害带类型：`2d6 fire`；多种伤害用列表：`[2d6 fire, 1d8 cold]`；类型是变量时用 `typed(3d6, kind)`。
- `end` 结束正在运行的效果或区域，也结束脚本，应写在最后。
- 属性可以续行：行尾是运算符，或下一行以运算符、字符串、`when`、`where` 开头。
- 循环与递归有上限；超出时命令失败，局面不变。
- 脚本不接触坐标，同样的内容在方格、六边形与自由地图上都能用。不要假定一步是 5 尺：`on moved` 里用 `distance_moved` 取得走过的距离。方向是罗盘的八个方位：0 为北，顺时针到 7；`set_terrain`、`dig`、`breach` 所说的方块，在六边形地图上是中心落在其中的格子。

## 常见写法

| 想要 | 写法 |
|---|---|
| 豁免减半 | `save_half(targets, dex, 8d6 fire)` |
| 筛选 | `each t in targets where t.hp > 10 { … }`，或 `enemies_near(self, 30) where it.size <= large` |
| 豁免，失败则附加状态 | `if !save(target, wis) { apply(target, frightened) }` |
| 每回合结束再豁免 | 效果中写 `save_ends wis` |
| 每回合一次的额外伤害 | `on damage_roll once turn when … { add_damage(…) }` |
| “你可以用反应……” | `reaction … { trigger …; use { … } }` |
| 灵光 | 区域 `area emanation 10; affects allies; inside { … }`，特性中 `on begin { create_zone(x, on: self) }` |
| 24 小时内不再受影响 | `immunize(target, "key")` 与 `immunized(target, "key")` |
| 召唤 | `summon(wolf, at: point)`；随法术伸缩的数据卡用表达式：`ac 11 + slot` |
| 变形 | 效果中 `on begin { transform(stat_block) }` |
| 用别的属性攻击 | `attack_ability cha when weapon == blade`（可用，取较好的），`replace_attack_ability by spell_ability`（必须用） |
| 用别的属性检定 | `check_ability [stealth survival] str when …` |
| 获得掩护 | `set cover 1`（1 半身，2 四分之三） |
| 选择一种或多种生物类型 | `create_zone(ward, var: pick_creature_types([creature_type@fey creature_type@fiend]))`，区域中 `affects any when who.type in types_in(kinds)` |
| 主持人裁定 | `narrative "说明"` |

不确定某个机制怎么写时，在 `content/srd521/` 中搜索最相近的法术或特性。
