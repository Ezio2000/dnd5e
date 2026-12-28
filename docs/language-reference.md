# 内容语言参考

由 `grimdoc` 根据编译器自己的词汇表生成，请勿手工修改。语法与教程见 [content-authoring.md](content-authoring.md)。

## 事件

`on 事件 [as 角色]` 中不写 `as` 时取第一个角色；`observer` 指在场的其他生物。

| 事件 | 角色 | 可用的上下文 | 可作 `trigger` |
|---|---|---|---|
| `begin` | `self` |  |  |
| `end` | `self` |  |  |
| `turn_start` | `self` `source` `observer` | who | ✓ |
| `turn_end` | `self` `source` `observer` | who | ✓ |
| `round_start` | `self` |  |  |
| `combat_start` | `self` |  |  |
| `combat_end` | `self` |  |  |
| `d20_roll` | `roller` `opponent` `observer` | d20 test | ✓ |
| `d20_rolled` | `roller` `opponent` `observer` | d20 test | ✓ |
| `init_roll` | `self` | d20 test | ✓ |
| `init_rolled` | `self` | d20 test | ✓ |
| `attack_declared` | `attacker` `target` `observer` | d20 test, attack | ✓ |
| `attack_roll` | `attacker` `target` `observer` | d20 test, attack | ✓ |
| `attack_rolled` | `attacker` `target` `observer` | d20 test, attack | ✓ |
| `attack_hit` | `attacker` `target` `observer` | d20 test, attack | ✓ |
| `attack_miss` | `attacker` `target` `observer` | d20 test, attack | ✓ |
| `attack_done` | `attacker` `target` `observer` | d20 test, attack, damage | ✓ |
| `save_roll` | `roller` `source` `observer` | d20 test | ✓ |
| `save_rolled` | `roller` `source` `observer` | d20 test | ✓ |
| `check_roll` | `roller` `opponent` `observer` | d20 test | ✓ |
| `check_rolled` | `roller` `opponent` `observer` | d20 test | ✓ |
| `death_roll` | `self` | d20 test | ✓ |
| `death_rolled` | `self` | d20 test | ✓ |
| `damage_roll` | `dealer` `target` `observer` | attack, damage |  |
| `damage_rolled` | `dealer` `target` `observer` | attack, damage | ✓ |
| `take_damage` | `target` `dealer` `observer` | attack, damage | ✓ |
| `damaged` | `target` `dealer` `observer` | attack, damage | ✓ |
| `unhurt` | `target` `dealer` `observer` | attack, damage | ✓ |
| `zero_hp` | `target` `dealer` `observer` | attack, damage | ✓ |
| `death` | `target` `dealer` `observer` | attack, damage | ✓ |
| `heal` | `target` `healer` `observer` | healing |  |
| `healed` | `target` `healer` `observer` | healing |  |
| `declare` | `actor` | use |  |
| `use` | `actor` `target` `observer` | use | ✓ |
| `used` | `actor` `target` `observer` | use | ✓ |
| `cast` | `actor` `target` `observer` | use | ✓ |
| `after_cast` | `actor` `target` `observer` | use | ✓ |
| `spend_slot` | `actor` | use |  |
| `apply` | `target` `source` `observer` | that |  |
| `gained` | `target` `source` `observer` | that | ✓ |
| `lost` | `target` `source` `observer` | that |  |
| `moved` | `mover` `observer` | movement | ✓ |
| `move_end` | `mover` `observer` | movement | ✓ |
| `fall` | `mover` `observer` | movement | ✓ |
| `turned` | `mover` `observer` | movement | ✓ |
| `displaced` | `mover` `observer` | movement | ✓ |
| `appear` | `zone` | who |  |
| `enter` | `zone` | who |  |
| `leave` | `zone` | who |  |
| `start_inside` | `zone` | who |  |
| `end_inside` | `zone` | who |  |
| `step_inside` | `zone` | who |  |
| `short_rest` | `self` |  |  |
| `long_rest` | `self` |  |  |
| `bad_rest` | `self` |  |  |
| `ten_minutes` | `self` |  |  |
| `midnight` | `self` |  |  |
| `hour` | `self` |  |  |
| `dawn` | `self` |  |  |
| `day` | `self` |  |  |

## 字段

上下文为空的字段随处可用。

| 字段 | 类型 | 上下文 | 说明 |
|---|---|---|---|
| `self` | ent |  | 脚本为谁运行：行动者，或效果的承受者 |
| `source` | ent |  | 造成该效果或区域的生物 |
| `it` | ent | filter | 筛选条件正在检视的候选者 |
| `effect` | eff | effect | 正在运行的效果实例 |
| `zone` | zone | zone | 正在运行的区域 |
| `item` | item |  | 来源物品 |
| `thing` | ent |  | 借出该动作的物件 |
| `slot` | int |  | 施法所用环阶；`expose` 时为给定的等级 |
| `up` | int |  | 升环数：所用环阶减法术本身环阶 |
| `tier` | int |  | 戏法随角色等级提升的档次：1 至 4 |
| `dc` | int |  | 豁免 DC |
| `spell_mod` | int |  | 施法属性调整值 |
| `pb` | int |  | 熟练加值 |
| `level` | int |  | 角色等级 |
| `class_level` | int |  | 该特性所属职业的等级 |
| `round` | int |  | 当前轮数 |
| `now` | int |  | 战役开始以来的秒数 |
| `in_combat` | bool |  | 正在战斗 |
| `my_turn` | bool |  | 正是自己的回合 |
| `in_lair` | bool |  | 所在地图是巢穴 |
| `forced` | bool |  | 生物正被推动或拉动 |
| `actor` | ent | use | 执行动作或施法的生物 |
| `targets` | ents | use | 选定的目标 |
| `target` | ent |  | 其中第一个 |
| `point` | point |  | 选定的位置 |
| `spell` | spell |  |  |
| `action` | action | use |  |
| `cast_by` | ent |  | 被回应的法术由谁施放 |
| `cast_spell` | spell |  | 被回应的法术 |
| `cast_slot` | int |  | 被回应的法术的环阶 |
| `targets_only_me` | bool |  | 该法术只以自己为目标 |
| `by_area` | bool |  | 被回应的法术或动作影响一片区域 |
| `slot_expended` | int | use | 消耗的法术位环阶；戏法与免费施放为 0 |
| `with_action` | bool | use |  |
| `with_magic_action` | bool | use |  |
| `with_bonus_action` | bool | use |  |
| `use_range` | int | use |  |
| `spell_seconds` | int | use | 法术持续的秒数 |
| `charges_spent` | int | use | 消耗的充能 |
| `is_ritual` | bool | use |  |
| `spell_ability` | ability |  |  |
| `as_class` | class |  |  |
| `with_components` | bool | use |  |
| `with_gestures` | bool | use |  |
| `deals_damage` | bool | use |  |
| `roller` | ent | d20 test |  |
| `opponent` | ent | d20 test |  |
| `ability` | ability | d20 test |  |
| `skill` | skill | d20 test |  |
| `d20` | int | d20 test | 生效的那枚 d20 |
| `total` | int | d20 test | 骰值加上加值 |
| `target_number` | int | d20 test | DC 或 AC |
| `success` | bool | d20 test |  |
| `has_advantage` | bool | d20 test |  |
| `has_disadvantage` | bool | d20 test |  |
| `vs_magic` | bool | d20 test | 对抗任何魔法 |
| `vs_spell` | bool | d20 test |  |
| `vs_concentration` | bool | d20 test | 为维持专注而做的豁免 |
| `relies_on_sight` | bool | d20 test | 依赖视觉的检定 |
| `relies_on_hearing` | bool | d20 test | 依赖听觉的检定 |
| `social` | bool | d20 test | 对某生物做的魅力检定 |
| `task` | tag | d20 test | 检定的目的，是 climb 之类的标签 |
| `proficient` | bool | d20 test |  |
| `attacker` | ent | attack |  |
| `weapon` | item | attack | 所用武器 |
| `ammo` | item | attack | 射出的弹药 |
| `is_attack` | bool | attack |  |
| `melee` | bool | attack |  |
| `ranged` | bool | attack |  |
| `with_weapon` | bool | attack |  |
| `with_spell` | bool | attack |  |
| `unarmed` | bool | attack |  |
| `finesse` | bool | attack |  |
| `heavy` | bool | attack |  |
| `light` | bool | attack |  |
| `two_hands` | bool | attack |  |
| `one_hand` | bool | attack |  |
| `thrown` | bool | attack |  |
| `opportunity` | bool | attack |  |
| `by_attack_action` | bool | attack |  |
| `extra_light` | bool | attack |  |
| `crit` | bool | attack |  |
| `hit` | bool | attack |  |
| `weapon_type` | damage | attack |  |
| `attack_ability` | ability | attack |  |
| `attack_number` | int | attack | 本回合已做的攻击次数 |
| `attack_die` | int | attack | 攻击时的 d20，掷伤害时也可读 |
| `dealer` | ent | damage |  |
| `amount` | int |  | 当前的伤害或治疗量 |
| `from_spell` | bool | damage |  |
| `from_magic` | bool | damage |  |
| `by_spell` | spell |  |  |
| `forces_save` | bool | use |  |
| `adds_targets` | bool | use |  |
| `falling` | bool | damage |  |
| `overkill` | int | damage | 超出 0 点生命值的伤害 |
| `healer` | ent | healing |  |
| `healing_slot` | int | healing |  |
| `form` | monster | form choice | 正在考虑的数据卡 |
| `who` | ent | who | 回合或区域事件所指的生物 |
| `that` | eff | that | 正在施加或失去的效果 |
| `mover` | ent | movement |  |
| `distance_fallen` | int | movement | 坠落的尺数 |
| `distance_moved` | int | movement |  |

## 属性

写作 `对象.属性`，例如 `target.hp`、`weapon.bonus`、`spell.level`。

| 属于 | 属性 |
|---|---|
| ent | `hp`: int, `max_hp`: int, `temp_hp`: int, `ac`: int, `level`: int, `cr`: int, `pb`: int, `speed`: int, `size`: size, `type`: ctype, `str`: int, `dex`: int, `con`: int, `int`: int, `wis`: int, `cha`: int, `exhaustion`: int, `dead`: bool, `bloodied`: bool, `is_object`: bool, `is_pc`: bool, `point`: point, `concentrating`: bool, `concentration`: spell, `inspired`: bool, `moved_this_turn`: int, `hit_dice`: int, `summoner`: ent, `armor`: int, `has_shield`: bool, `flying`: bool, `in_water`: bool, `underwater`: bool, `spell_mod`: int, `spell_dc`: int, `spell_attack`: int, `in_combat`: bool, `cr8`: int, `weight`: int, `load`: int, `stat_block`: monster, `mount`: ent |
| item | `bonus`: int, `damage_type`: damage, `charges`: int, `def`: itemdef, `is_magic`: bool, `holder`: ent, `equipped`: bool, `hooded`: bool |
| eff | `source`: ent, `target`: ent, `def`: effect, `level`: int, `is_magic`: bool, `spell`: spell, `dc`: int, `stacks`: int |
| zone | `source`: ent, `point`: point, `host`: ent, `secret`: bool, `size`: int, `level`: int |
| spell | `level`: int, `school`: school, `concentration`: bool, `ritual`: bool, `cost`: int |
| monster | `cr`: int, `cr8`: int, `size`: size, `type`: ctype, `hp`: int, `fly_speed`: int, `swim_speed`: int |

## 可修正的数值

用于 `bonus`、`penalty`、`set`、`floor`、`cap`、`mult`、`advantage`、`disadvantage` 等。

`ability` `pb` `ac` `speed` `max_hp` `init` `attack` `damage` `save` `check` `d20` `death_save` `concentration` `spell_dc` `spell_attack` `crit_range` `reach` `attacks` `darkvision` `blindsight` `tremorsense` `truesight` `xray` `telepathy` `size` `carry` `passive` `resist` `vulnerable` `immune` `ignore_resist` `reduce` `immune_condition` `prof_skill` `expertise` `half_prof` `prof_save` `prof_weapon` `prof_armor` `prof_item` `language` `min_d20` `jump` `overruns` `breath` `cover` `attunement` `prepared_spells` `cantrips` `attack_ability` `check_ability` `weapon_dice` `hit_die_healing`

## 标志

用于 `flag x` 或 `flags [x y]`。

`cant_act` `no_reaction` `no_bonus_action` `no_concentration` `speed_zero` `cant_speak` `cant_see` `cant_hear` `devils_sight` `cant_cast` `crawl_only` `unaware` `unseen` `cant_approach_source` `cant_harm_source` `no_opportunity` `cant_opportunity` `ignore_difficult` `hover` `breathe_water` `cant_breathe_air` `no_breath` `water_walk` `spider_climb` `evasion` `no_heal` `no_crit_against` `incorporeal` `ethereal` `free_movement` `no_divination` `no_sleep` `maximize_healing` `ignore_loading` `no_close_range_penalty` `no_long_range_penalty` `ignore_cover` `two_weapon_fighting` `cast_in_armor` `somatic_with_hands_full` `cant_move` `controlled` `antimagic` `silenced` `no_teleport` `shared_space` `enterable` `climb_free` `one_action_or_bonus` `one_attack` `move_or_act` `siege` `no_fall_damage` `max_hp_safe` `healed_to_maximum` `no_action` `only_dash` `no_magic_action` `cant_attack` `cant_be_moved` `sees_invisible` `sees_ethereal` `revealed_to_source` `sealed` `untargetable` `no_shapechange` `inside_source` `shield_hovers`

## 武器属性

`martial` `simple` `melee` `ranged` `ammunition` `finesse` `heavy` `light` `loading` `reach` `thrown` `two_handed` `versatile` `improvised` `natural` `unarmed` `firearm` `two_handed_unless_mounted`

## 函数

参数写作 `名称:类型`，`=` 后是默认值；调用时可以用 `名称: 值` 指定。

### 选择

| 函数 | 说明 |
|---|---|
| `confirm(prompt:str, of:ent=0) -> bool` | Asks a yes/no question. |
| `pick(from:ents, count:int=1, prompt:str=0, optional:bool=0) -> ents` | Lets the actor choose creatures from a list; optional allows fewer. |
| `pick_one(from:ents, prompt:str=0) -> ent` | Lets the actor choose one creature. |
| `pick_number(lo:int, hi:int, prompt:str=0) -> int` | Asks for a number. |
| `pick_damage(from:ints=0) -> damage` | Chooses a damage type from a list. |
| `pick_ability(from:ints=0) -> ability` | Chooses an ability. |
| `pick_skill(from:ints=0) -> skill` | Chooses a skill. |
| `has_proficiencies(t:ent) -> bool` | Is proficient with some skill or tool. |
| `pick_proficiency() -> int` | Chooses one of its own skill or tool proficiencies; -1 if it has none. |
| `check_uses(proficiency:int) -> bool` | The check at hand uses this skill or tool, as chosen by pick_proficiency().（需要上下文：d20 test） |
| `pick_creature_type(from:ints=0) -> ctype` | Chooses a creature type. |
| `pick_creature_types(from:ints=0) -> int` | Chooses one or more creature types: a set that a variable can hold, see `types_in`. |
| `pick_language(from:ints=0) -> language` | Chooses a language. |
| `pick_direction() -> int` | Chooses a compass direction: 0 north, 2 east, 4 south, 6 west. |
| `pick_effect(from:ints, prompt:str=0) -> effect` | Chooses one of several effects. |
| `pick_point(range:int, seen:bool=1, from:ent=0, by:ent=0) -> point` | Chooses a point within range of the actor or of another creature; by = who decides instead of the actor. |
| `pick_monster(type:ctype, max_cr8:int, max_size:size=5, fly:bool=1) -> monster` | Chooses a stat block by creature type and Challenge Rating (in eighths). |
| `pick_any_monster(max_cr8:int, max_size:size=5, except:ints=0, only:ints=0) -> monster` | Chooses a stat block of any creature type but the listed ones, or only of these. |
| `pick_form() -> monster` | Chooses one of the forms learned with `choose form`. |
| `pick_spell(list:class, max:int, min:int=0) -> spell` | Chooses a spell of a class list by level; spells cast as Reactions are left out. |
| `pick_prepared(max:int) -> spell` | Chooses one of the actor's own leveled spells. |
| `pick_any_spell(max:int, min:int=0) -> spell` | Chooses any spell of these levels. |
| `pick_item(filter:int=0, of:ent=0, except:item=0) -> item` | Chooses a carried item: 0 any, 1 weapon, 2 armor, 3 magic item, 4 nonmagical weapon, 5 nonmagical ammunition or blade, 6 potion, 7 weapon or ammunition. |
| `carried(t:ent, filter:int=0) -> int` | Number of carried items of a kind, see `pick_item`. |

### 查询

| 函数 | 说明 |
|---|---|
| `roll(d:dice) -> int` | Rolls dice and announces the result. |
| `min(a:int, b:int) -> int` | Smaller of two numbers. |
| `max(a:int, b:int) -> int` | Larger of two numbers. |
| `abs(a:int) -> int` | Absolute value. |
| `half(d:dmg) -> dmg` | The rolled result is halved. |
| `maximized(d:dmg) -> dmg` | Uses the maximum instead of rolling. |
| `no_crit(d:dmg) -> dmg` | Dice that a Critical Hit doesn't double. |
| `typed(d:dice, type:damage) -> dmg` | Dice with a computed damage type. |
| `dice(n:int, sides:int) -> dice` | NdS from computed numbers. |
| `count(l:ents) -> int` | Number of entries in a list. |
| `random_of(l:ents) -> ent` | One entry of the list, chosen by a die. |
| `exploding(n:int, sides:int, extra:int) -> dice` | Rolls dice now; every maximum adds another die, up to `extra`. The result is a fixed number. |
| `mod(a:ability, of:ent=0) -> int` | Ability modifier (of self by default). |
| `score(a:ability, of:ent=0) -> int` | Ability score. |
| `trained_with(t:ent, what:str) -> bool` | Proficiency with all weapons or armor of a kind: simple, martial, light_armor, medium_armor, heavy_armor, shields. |
| `hands_free(t:ent=0) -> int` | Number of hands that hold nothing. |
| `hit_die(t:ent=0) -> int` | Sides of a creature's (largest) Hit Die. |
| `immune_to(t:ent, d:damage) -> bool` | Has Immunity to a type of damage. |
| `resists(t:ent, d:damage) -> bool` | Has Resistance or Immunity to a type of damage. |
| `is_species(t:ent, s:species) -> bool` | Belongs to a species of player characters. |
| `base_score(a:ability, of:ent=0) -> int` | Ability score before items, spells and other effects. |
| `wears(t:ent, d:itemdef) -> bool` | Has such an item equipped (and attuned, where needed). |
| `has(t:ent, what:effect, from:ent=0) -> bool` | Has a condition or effect, optionally from one source. |
| `effect_on(t:ent, what:effect, from:ent=0) -> eff` | The effect instance, or none. |
| `tagged(t:ent, tag:str) -> bool` | Has any effect with this tag. |
| `effect_tagged(t:ent, tag:str) -> eff` | An effect with this tag, or none. |
| `is_evil(t:ent) -> bool` | The creature's alignment is evil. |
| `is_kind(t:ent, tag:tag) -> bool` | Stat block tag such as goblinoid or shapechanger. |
| `distance(a:ent, b:ent) -> int` | Feet between two creatures. |
| `distance_to(a:ent, p:point) -> int` | Feet between a creature and a point. |
| `feet_between(p:point, q:point) -> int` | Feet between two points. |
| `dead_for(t:ent) -> int` | Seconds since the creature died, not counting time preserved. |
| `side_of(z:zone, t:ent) -> int` | Side of a wall the creature is on: -1, 0 (in line) or 1. For round areas: inside, on or outside a ring half as wide. |
| `senses_truly(a:ent, b:ent) -> bool` | Perceives with Blindsight or Truesight. |
| `sees_point(a:ent, p:point) -> bool` | Whether the creature can see a point. |
| `bears_magic(t:ent) -> bool` | Under a magical effect or carrying a magic item. |
| `away(t:ent) -> bool` | Currently on another plane or otherwise out of the scene. |
| `in_storm(t:ent) -> bool` | Outdoors in strong wind and heavy rain. |
| `occupied(p:point) -> bool` | Something solid or a creature fills the space. |
| `in_sunlight(t:ent) -> bool` | Stands in sunlight, natural or magical. |
| `on_terrain(t:ent, what:terrain) -> bool` | Stands on this kind of terrain. |
| `terrain_near(p:point, what:terrain, feet:int=5) -> bool` | There is such terrain within some feet of a point. |
| `movement_left(t:ent) -> int` | Feet of movement the creature has left this turn. |
| `stored_dice(v:var) -> dmg` | Reads dice kept in a variable. |
| `never_sleeps(t:ent) -> bool` | Doesn't sleep, or is immune to Exhaustion. |
| `imposes(e:eff, what:effect) -> bool` | The effect confers this condition. |
| `marked(e:eff, tag:str) -> bool` | The effect has this tag, given or by what it is: curse, poison... |
| `in_same_zone(a:ent, b:ent, z:zone) -> bool` | Both creatures are inside the zone. |
| `flagged(t:ent, flag:str) -> bool` | A behaviour flag is set for the creature. |
| `can_see(a:ent, b:ent) -> bool` | Whether the first creature can see the second. |
| `line_of_sight(a:ent, b:ent) -> bool` | Unobstructed line, ignoring light and eyes. |
| `can_hear(a:ent, b:ent) -> bool` | Whether the first creature can hear the second. |
| `is_ally(a:ent, b:ent) -> bool` | Same side (a creature is its own ally). |
| `is_enemy(a:ent, b:ent) -> bool` | Opposing sides. |
| `sources_of(t:ent, e:effect) -> ents` | Those from whom a creature has an effect. |
| `older(a:ent, b:ent) -> bool` | The first creature came into the game before the second: settles ties. |
| `creatures_with(e:effect, from:ent=0) -> ents` | Everybody under an effect (of one source), even on other maps and planes. |
| `objects_near(t:ent, feet:int) -> ents` | Objects within some distance. |
| `creatures_near(t:ent, feet:int) -> ents` | Other creatures within a distance. |
| `both(a:ents, b:ents) -> ents` | Two lists joined, without duplicates. |
| `summons_of(t:ent) -> ents` | Creatures it has summoned. |
| `grappled_by(t:ent) -> ents` | Creatures it holds in a grapple. |
| `carried_by(t:ent) -> ents` | Creatures attached to it or swallowed by it. |
| `allies_near(t:ent, feet:int) -> ents` | Allies within a distance, not the creature itself. |
| `enemies_near(t:ent, feet:int) -> ents` | Enemies within a distance. |
| `creatures_at(p:point, radius:int) -> ents` | Creatures in a sphere. |
| `creatures_in_cube(p:point, side:int) -> ents` | Creatures in a cube around a point. |
| `types_in(set:int) -> ints` | The creature types in a set made by `pick_creature_types`. |
| `creatures_in_line(from:ent, to:point, length:int, width:int=5) -> ents` | Other creatures in a line that starts at a creature and points toward a place. |
| `creatures_in(z:zone) -> ents` | Creatures inside a zone. |
| `level_in(k:class, of:ent=0) -> int` | Levels in a class. |
| `col(name:str) -> int` | Class table column at the current class level.（需要上下文：effect） |
| `is_proficient(t:ent, s:skill) -> bool` | Proficient in a skill. |
| `speaks(t:ent, l:language) -> bool` | Knows a language. |
| `understands(t:ent, speaker:ent) -> bool` | Shares a language with somebody, or is reached by that creature's telepathy. |
| `on_list(s:spell, k:class) -> bool` | The spell is on the class list or was learned through the class. |
| `speed_by(m:mode, of:ent=0) -> int` | Speed for a movement mode. |
| `base_speed() -> int` | Own walking Speed before bonuses. |
| `chosen(of:effect=0) -> var` | Value picked for this feature's latest choice.（需要上下文：effect） |
| `is_chosen(x:var) -> bool` | Whether this was picked for the feature, at any time.（需要上下文：effect） |
| `knows_mastery(w:item) -> bool` | May use the weapon's mastery property. |
| `check_with(what:itemdef) -> bool` | The check at hand is made with the help of this item.（需要上下文：d20 test） |
| `carries_flame(t:ent) -> bool` | Carries something that burns with an open flame. |
| `snuff(t:ent, all:bool=0)` | Puts out the open flames a creature carries; all = lanterns too. |
| `toggle_hood(i:item) -> bool` | Lowers or raises the hood of a lantern; true if it is down now. |
| `metal_gear(t:ent, worn:bool=0) -> bool` | Holds a metal weapon or, if worn is true, wears metal armor. |
| `weapon_is(w:item, prop:str) -> bool` | Weapon property test. |
| `item_is(i:item, d:itemdef) -> bool` | Item is of this type. |
| `item_weight(i:item) -> int` | Pounds that one piece of it weighs. |
| `held(t:ent=0, off:bool=0) -> item` | Weapon in the main hand, or the one in the other hand. |
| `owns(t:ent, d:itemdef) -> item` | An item of this type the creature carries. |
| `skilled_with(t:ent, w:item) -> bool` | Is proficient with this very weapon. |
| `proficient_with(t:ent, d:itemdef) -> bool` | Proficiency with a tool, weapon or armor. |
| `rule(o:option) -> int` | Value of a rules option. |
| `light_level(t:ent) -> int` | 0 magical darkness, 1 dark, 2 dim, 3 bright. |
| `hour_of_day() -> int` | 0 to 23. |

### 检定、伤害与治疗

| 函数 | 说明 |
|---|---|
| `save(t:ent, a:ability, dc:int=-1, adv:int=0) -> bool` | Saving throw; true on success. DC defaults to the spell's or ability's; adv 1 = Advantage, -1 = Disadvantage. |
| `save_margin(t:ent, a:ability, dc:int=-1) -> int` | Saving throw; total minus DC. |
| `against(condition:effect) -> bool` | The save avoids or ends this condition.（需要上下文：d20 test） |
| `check(t:ent, s:skill, dc:int, adv:int=0, against:ent=0, task:tag=0) -> bool` | Skill check; the task (climb, swim, ...) matters to some features. |
| `check_total(t:ent, s:skill, adv:int=0) -> int` | Skill check without a DC. |
| `ability_check(t:ent, a:ability, dc:int, adv:int=0) -> bool` | Plain ability check. |
| `tool_check(t:ent, tool:itemdef, dc:int, s:skill=255) -> bool` | Ability check with a tool; a skill that goes with it as well gives Advantage. |
| `best_skill(t:ent, a:skill, b:skill) -> skill` | The better of two skills. |
| `best_save(t:ent, a:ability, b:ability) -> ability` | The better of two saves. |
| `passive(t:ent, s:skill) -> int` | The passive score with a skill: 10 and whatever helps or hinders. |
| `spell_attack(t:ent, melee:bool=0, adv:int=0) -> bool` | Spell attack roll; damage() on the target then belongs to it.（需要上下文：use） |
| `was_crit() -> bool` | The latest spell attack was a Critical Hit.（需要上下文：use） |
| `rolled_doubles() -> bool` | The latest damage roll showed a number more than once.（需要上下文：use） |
| `strike(who:ent, t:ent, with:item=0, adv:int=0, no_mod:bool=0, flying:bool=0, hurled:bool=0) -> bool` | A full weapon attack outside the Attack action; a flying weapon strikes on its own at any distance, a hurled one is thrown even if it isn't made for that. |
| `can_strike(who:ent, t:ent, with:item=0) -> bool` | Whether strike() could be made: in range, not behind Total Cover... |
| `unarmed_strike(who:ent, t:ent) -> bool` | A full Unarmed Strike. |
| `drink(potion:item, potency:int=0) -> bool` | The actor drinks a potion they carry; potency in halves (1 = half, 4 = twice the effect), 255 = for good. |
| `splash(potion:item, on:ents) -> bool` | Breaks a potion of the actor over some creatures, who get what drinking it would do; false if it is no drink. |
| `perform(a:action, t:ent=0) -> bool` | Uses another action of the actor at no cost; false if it wasn't possible. |
| `damage(t:ent, d:dmgs, always:bool=0) -> int` | Deals damage; returns the amount taken. |
| `damage_all(t:ents, d:dmgs) -> int` | Rolls once, damages everyone. |
| `save_half(t:ents, a:ability, d:dmgs, dc:int=-1, worse:ents=0) -> ents` | Everyone saves: full damage or half. Returns those who failed; `worse` have Disadvantage. |
| `save_negates(t:ents, a:ability, d:dmgs, dc:int=-1, worse:ents=0) -> ents` | Everyone saves: full damage or none. Returns those who failed; `worse` have Disadvantage. |
| `heal(t:ent, d:dice) -> int` | Restores Hit Points. |
| `set_hp(t:ent, n:int)` | Sets current Hit Points. |
| `temp_hp(t:ent, d:dice)` | Grants Temporary Hit Points. |
| `clear_temp_hp(t:ent)` | Removes Temporary Hit Points. |
| `drain_max_hp(t:ent, n:int)` | Lowers the Hit Point maximum until a Long Rest. |
| `restore_max_hp(t:ent, n:int=0)` | Undoes drain_max_hp (0 = entirely). |
| `lose_hp(t:ent, n:int)` | Hit Points lost without being damaged. |
| `kill(t:ent)` | Kills outright. |
| `destroy(t:ent)` | Destroys an object, or kills a creature without leaving a body. |
| `revive(t:ent, hp:int=1, needs_body:bool=1) -> bool` | Returns a dead creature to life; false if it can't be. |
| `preserve(t:ent, on:bool)` | Halts or resumes the decay that limits raising the dead. |
| `nourish(t:ent, drink:bool=0)` | Provides a day's food (and water). |
| `short_rest_for(t:ent)` | The benefits of a Short Rest at once. |
| `drop_held(t:ent)` | The creature drops what it holds. |
| `stabilize(t:ent)` | Stabilizes a dying creature. |
| `exhaust(t:ent, levels:int=1)` | Adds (or with a negative number removes) Exhaustion. |
| `advantage()` | Advantage on this roll.（需要上下文：d20 test） |
| `disadvantage()` | Disadvantage on this roll.（需要上下文：d20 test） |
| `cancel_disadvantage()` | Removes all Disadvantage.（需要上下文：d20 test） |
| `cancel_advantage()` | Removes all Advantage.（需要上下文：d20 test） |
| `bonus(d:dice) -> int` | Adds a number or dice to this roll.（需要上下文：d20 test） |
| `reroll(adv:bool=0)` | Rolls the d20 again (with Advantage) and uses the new roll.（需要上下文：d20 test） |
| `set_d20(n:int)` | Replaces the number on the d20.（需要上下文：d20 test） |
| `set_target_number(n:int)` | Replaces the number that has to be reached.（需要上下文：d20 test） |
| `succeed()` | The test succeeds.（需要上下文：d20 test） |
| `fail()` | The test fails.（需要上下文：d20 test） |
| `crit()` | This hit is a Critical Hit.（需要上下文：attack） |
| `cancel_crit()` | This hit is an ordinary hit.（需要上下文：attack） |
| `destroy_ammunition()` | The piece of ammunition shot can't be recovered.（需要上下文：attack） |
| `plain_ammunition()` | The piece of ammunition shot is no longer magical.（需要上下文：attack） |
| `ignore_cover(most:int=2)` | In attack_declared: Half Cover (1) or up to Three-Quarters Cover (2) doesn't protect the target.（需要上下文：attack） |
| `ignore_long_range()` | In attack_declared: no Disadvantage due to long range.（需要上下文：attack） |
| `redirect_attack(t:ent)` | The attack just declared is made against another creature.（需要上下文：attack） |
| `redo_attack() -> bool` | Rerolls a missed attack; true if it now hits.（需要上下文：d20 test, attack） |
| `add_damage(d:dmg)` | Extra damage of this attack; untyped = the weapon's type.（需要上下文：attack） |
| `set_damage_type(t:damage)` | Changes the weapon's damage type.（需要上下文：attack） |
| `use_mastery(m:mastery)` | Replaces the weapon's mastery property for this attack.（需要上下文：attack） |
| `min_die(n:int, weapon:bool=1)` | Treats lower damage dice as this number.（需要上下文：damage） |
| `maximize()` | All damage dice show their maximum.（需要上下文：damage） |
| `reroll_damage(weapon:bool=0, must_use:bool=0)` | Rolls damage again, keeping the better roll.（需要上下文：damage） |
| `reduce(n:int)` | Reduces this damage by a number.（需要上下文：damage） |
| `scale_damage(num:int, den:int=1)` | Multiplies this damage by a fraction.（需要上下文：damage） |
| `negate()` | This damage is not taken.（需要上下文：damage） |
| `dealt_type(t:damage) -> int` | Amount of one damage type.（需要上下文：damage） |
| `taken_type(t:damage) -> int` | Amount of one damage type after Resistance and other reductions.（需要上下文：damage） |
| `has_type(t:damage) -> bool` | Includes a damage type.（需要上下文：damage） |
| `survive(hp:int=1)` | Instead of dropping to 0, the creature has this many Hit Points.（需要上下文：damage） |
| `cancel(wasted:bool=0)` | Prevents the event: the spell is countered, the effect isn't applied, the fall is safe. A countered spell doesn't expend its slot unless what it cost is wasted. |
| `set_healing(n:int)` | Changes the Hit Points about to be restored.（需要上下文：healing） |

### 效果

| 函数 | 说明 |
|---|---|
| `apply(t:ent, what:effect, dur:int=0, until:until=0, dc:int=0, level:int=0, stacks:int=0, var:var=0, free:bool=0, linked:bool=0, tied_to:eff=0, by:ent=0) -> eff` | Applies an effect. Within a spell it shares the spell's duration, DC and Concentration unless free. It ends with the effect that applies it (linked) or with another one (tied_to). `by`: somebody else is its source, e.g. the creature one is charmed by. |
| `expose(t:ent, what:effect, level:int=1, dc:int=0, by:ent=0)` | Contact with a poison, contagion, curse or trap: runs its `exposure`, where `self` is the victim, `actor` whom it came from, `slot` the level and `dc` a DC other than the usual one. |
| `remove(t:ent, what:effect) -> bool` | Ends an effect or condition. |
| `remove_tagged(t:ent, tag:str) -> bool` | Ends all effects with a tag (curse, poison...). |
| `end()` | Ends this effect or zone. |
| `end_effect(e:eff)` | Ends a specific effect. |
| `end_spell()` | Ends the spell behind this effect for everyone. |
| `end_concentration(t:ent)` | Breaks a creature's Concentration. |
| `start_of(t:ent) -> until` | Until the start of the creature's next turn. |
| `end_of(t:ent) -> until` | Until the end of the creature's next turn. |
| `this_turn() -> until` | Until the end of the current turn. |
| `until_short_rest() -> until` | Until the next Short or Long Rest. |
| `until_long_rest() -> until` | Until the next Long Rest. |
| `until_dawn() -> until` | Until the next dawn. |
| `set_var(e:eff, slot:int, value:var)` | Writes a variable of another effect. |
| `get_var(e:eff, slot:int) -> var` | Reads a variable of another effect. |
| `extend(e:eff, seconds:int)` | New duration counted from now. |
| `until_end_of(e:eff, t:ent)` | The effect lasts until the end of the creature's next turn. |
| `remove_by_type(t:ent, what:effect, types:ints) -> bool` | Ends a condition imposed by creatures of the listed types. |
| `lose_stack(e:eff)` | One level less of a stacking effect; it ends with the last one. |
| `grapple(t:ent, dc:int, reach:int=5, by:ent=0, limbs:int=0) -> eff` | Seizes a creature, at most `limbs` of them at a time if given. |
| `dispel(t:ent, level:int) -> bool` | Dispel Magic on a creature. |
| `dispel_at(p:point, level:int) -> bool` | Dispel Magic on the spells that cover a point. |
| `dispel_zone(z:zone)` | Ends the spell that made a zone. |
| `immunize(t:ent, key:str, dur:int=86400, from:ent=0)` | The creature can't be affected by this ability of the actor (or `from`) for a while (24 hours). |
| `immunized(t:ent, key:str, from:ent=0) -> bool` | It was made immune to that ability of the actor (or `from`). |
| `hide(t:ent, total:int)` | Hides with a Stealth total. |
| `can_hide(t:ent) -> bool` | Circumstances allow hiding. |

### 空间、区域与召唤

| 函数 | 说明 |
|---|---|
| `push(t:ent, feet:int, from:ent=0, off:point=0) -> int` | Pushes straight away from a creature or a point; returns how many feet it went. |
| `pull(t:ent, feet:int, from:ent=0) -> int` | Pulls straight closer; returns how many feet it went. |
| `teleport(t:ent, p:point)` | Teleports to a point. |
| `bring_along(t:ent)` | Pulls a companion along to the actor's side without provoking. |
| `teleport_near(t:ent, o:ent)` | Teleports next to a creature. |
| `swap_places(a:ent, b:ent)` | Two creatures trade places. |
| `vanish(t:ent)` | Removes a creature to another plane for this effect's duration.（需要上下文：effect） |
| `come_back(t:ent)` | Returns a creature removed by vanish().（需要上下文：effect） |
| `add_movement(t:ent, feet:int)` | Extra movement this turn. |
| `spend_movement(t:ent, feet:int) -> bool` | Uses up movement; false, and nothing is used up, if there isn't enough left. |
| `lose_turn(t:ent)` | If it is the creature's turn, it can neither act nor move any more. |
| `leap_range(t:ent, feet:int) -> int` | How far a jump of so many feet gets with everything that changes how far the creature jumps. |
| `height_over(a:ent, b:ent) -> int` | Feet by which one stands higher than the other. |
| `ground_below(p:point) -> point` | Where something that fell from there would hit the ground. |
| `elevation(p:point) -> int` | Feet by which a point lies above the zero plane of its map. |
| `body_weight(t:ent) -> int` | Pounds that a creature or object weighs, with all it carries. |
| `watches(viewer:ent, t:ent) -> int` | How well a creature could be made out, hidden or not: 0 not at all, 1 dimly, 2 clearly. With the option sight_cones only what lies in front of the viewer counts. |
| `turn_to(t:ent, p:point)` | The creature looks toward a point. |
| `walk_to(t:ent, p:point, feet:int=0)` | Moves on its own feet next to a point. On its turn this uses its movement, otherwise it is free, up to its Speed. |
| `walk_up_to(t:ent, to:ent, within:int=5, feet:int=0)` | Moves until it is within some feet of another creature, by the same rules. |
| `flee(t:ent, from:ent)` | Runs away by the same rules. |
| `drive(t:ent, dir:int)` | Walks in a compass direction (0 north, clockwise to 7) by the same rules. |
| `leap_to(t:ent, p:point)` | Jumps in a straight line at no further cost. |
| `hurl_to(t:ent, p:point, onto:bool=0)` | Carries a creature or object to a point, even into the air; onto = also on top of others. |
| `lift(t:ent, feet:int)` | Raises (or with a negative number gently lowers) straight up. |
| `pull_toward(t:ent, p:point, feet:int)` | Pulls toward a point. |
| `carry(t:ent, by:ent)` | Attaches a creature to another one, or puts it inside; they move together. |
| `set_down(t:ent)` | Ends carry(). |
| `reposition(feet:int, safely:bool=0, by:mode=0, straight:bool=0)` | The actor moves up to this many feet to a point of its choice; safely = without Opportunity Attacks; straight = in straight lines, one after the other, through whatever it may pass. |
| `make_way(t:ent, feet:int=5) -> bool` | The creature leaves the actor's space for the nearest free one within some feet of it; false if there is none. |
| `send_away(t:ent)` | Takes a creature out of the scene, to another place or plane. |
| `place(t:ent, p:point)` | Brings a creature back from elsewhere. |
| `fall(t:ent, feet:int)` | Falls. |
| `charged(t:ent) -> int` | Feet moved in a straight line just now. |
| `create_zone(z:zonedef, at:point=0, dur:int=0, until:until=0, on:ent=0, size:int=0, facing:zone=0, var:var=0) -> zone` | Creates a zone at the chosen point or attached to a creature, pointing where another one points; var = its first variable. |
| `discover(s:skill, total:int, feet:int=10) -> int` | A Search or Study with this result reveals hidden traps close to the actor. |
| `reveal_zone(z:zone)` | A hidden zone becomes known to everybody. |
| `facing(z:zone) -> int` | Compass direction (0 north, clockwise) in which a zone points. |
| `step(t:ent, dir:int) -> bool` | Moves 5 feet in a compass direction, through other creatures' spaces; false if something solid is in the way. |
| `beside(p:point, feet:int, dir:int) -> point` | The point some feet away in a compass direction. |
| `set_terrain(at:point, feet:int, what:terrain)` | Changes the ground in a square around a point. |
| `terrain_at(p:point) -> terrain` | The terrain of a cell. |
| `dig(at:point, feet:int, depth:int)` | Lowers the ground in a square; whoever stands there falls. |
| `end_zone(z:zone)` | Removes a zone. |
| `move_zone(z:zone, to:point)` | Moves a zone. |
| `my_zone(z:zonedef, nth:int=1) -> zone` | A zone of this kind created by the actor. |
| `nearest_zone(z:zonedef, feet:int) -> zone` | The closest zone of a kind, whoever made it. |
| `take_over(z:zone, t:ent)` | The zone belongs to another creature, which may use its actions. |
| `pull_zone(z:zone, to:point, feet:int)` | Moves a zone toward a point. |
| `drift_zone(z:zone, feet:int, carry:bool=0)` | Moves a zone away from its creator; carry = with the creatures in it that are Huge at most. |
| `roll_zone(z:zone, to:point)` | Moves a zone toward a point until something solid stops it, with everybody inside. |
| `set_zone_size(z:zone, feet:int)` | Resizes a zone. |
| `shift_zone(z:zone, feet:int, dir:int)` | Moves a zone in a compass direction. |
| `turn_zone(z:zone, dir:int)` | Points a line, cone or wall in a compass direction. |
| `spare(z:zone, t:ents)` | The zone never affects these creatures. |
| `set_zone_var(z:zone, slot:int, value:var)` | Writes a variable of a zone. |
| `get_zone_var(z:zone, slot:int) -> var` | Reads a variable of a zone. |
| `breach(z:zone, at:point, feet:int=0) -> bool` | Takes a square out of a zone: a hole burned into a web, or a section of a wall (feet = 0). |
| `zone_at(p:point, tag:str) -> zone` | A zone with this tag that covers the point. |
| `end_zones(p:point, feet:int, tag:str) -> bool` | Ends zones with a tag that reach into a sphere. |
| `dispel_light(z:zone, level:int)` | Ends spells of light up to a level that touch the zone. |
| `dispel_darkness(z:zone, level:int)` | Ends magical darkness up to a level that touches the zone. |
| `strike_ground(p:point, what:str, feet:int=0, by:ent=0)` | The ground around a point, and clouds there, come into contact with fire, water, wind... and react to it. |
| `strike_ground_under(t:ent, what:str, by:ent=0)` | The same for the ground on which a creature stands. |
| `surface_at(p:point) -> zone` | What has been spilled there, burns or is frozen there. |
| `surface_kind(p:point) -> zonedef` | Its kind; the water of a pond counts as well. |
| `ground_is(p:point, what:str) -> bool` | The surface there is made of this element. |
| `stands_in(t:ent, what:str) -> bool` | The creature has its feet in a surface made of this element. |
| `clean_ground(p:point, feet:int=0)` | Takes surfaces off the ground within some feet of a point. |
| `summon(m:monster, at:point=0, level:int=0) -> ent` | Brings in an allied creature. |
| `dismiss(t:ent)` | Removes a summoned creature. |
| `transform(m:monster, mind:bool=0, skills:bool=0, features:bool=0, speech:bool=0, cast:bool=0)` | This effect's bearer assumes a stat block, keeping the listed parts of itself.（需要上下文：effect） |
| `revert_form(t:ent)` | A shape-shifted creature returns to its true form. |
| `assume(t:ent, m:monster)` | Changes a transformed creature into yet another shape. |
| `raise_corpse(t:ent, m:monster) -> ent` | A dead body rises as another creature. |
| `duplicate(t:ent) -> ent` | A copy of a creature under the actor's control. |
| `set_creature_type(t:ent, type:ctype)` | Changes a creature's type. |
| `reincarnate_as(t:ent, s:species)` | Replaces a character's species and its traits. |
| `set_side(t:ent, like:ent) -> int` | Joins another creature's side; `none` turns it against everyone. Returns the side it was on. |
| `restore_side(t:ent, side:int)` | Back to a side returned by set_side(). |

### 法术

| 函数 | 说明 |
|---|---|
| `left(r:resource) -> int` | Uses of a resource remaining. |
| `spend(r:resource, n:int=1) -> bool` | Spends a resource; false if there isn't enough. |
| `regain(r:resource, n:int=1)` | Restores a resource. |
| `regain_uses(a:action, n:int=1)` | Restores uses of an action. |
| `uses_left(a:action) -> int` | Uses of an action remaining. |
| `cool_down(a:action, seconds:int=0)` | The action can't be used again for a while: as long as after using it, unless told otherwise. |
| `store_spell(i:item, by:ent, most:int) -> bool` | A creature casts a spell of at most this level into an item; it is then cast from the `stored_spell` inside. |
| `stored_levels(i:item) -> int` | Levels of the spells stored in an item. |
| `highest_slot() -> int` | Level of the best spell slots the creature has, spent or not. |
| `slots(level:int) -> int` | Spell slots of a level remaining. |
| `lose_slot(level:int) -> bool` | Expends a slot without casting. |
| `gain_slot(level:int, n:int=1)` | Restores or creates a slot; level 0 = Pact Magic. |
| `pact_slots() -> int` | Unspent Pact Magic slots; lose_slot(0) spends one. |
| `pact_slots_max() -> int` | Number of Pact Magic slots. |
| `pact_slot_level() -> int` | Level of the Pact Magic slots. |
| `pick_slot(spent:bool=0, lo:int=1, hi:int=9) -> int` | Chooses an available (or expended) slot; the level is the result modulo 16, 0 = none. |
| `extra_action(t:ent, kind:int=0)` | Additional action: 0 any, 1 not Magic, 2 limited (Haste). |
| `lose_action(t:ent)` | The creature's action this turn is spent. |
| `take_extra_turns(t:ent, n:int)` | The creature takes this many turns in a row after the current one. |
| `taking_extra_turn(t:ent) -> bool` | The current turn is such an extra turn. |
| `spare_reactions(t:ent, n:int)` | Extra Reactions until its next turn, for Opportunity Attacks only. |
| `lose_reaction(t:ent)` | The creature can't take Reactions until its next turn. |
| `refresh_reaction(t:ent)` | The creature regains its Reaction. |
| `refresh_bonus_action(t:ent)` | The creature regains its Bonus Action. |
| `acted(t:ent, kind:int=0) -> bool` | Used this turn: 0 action, 1 Bonus Action, 2 Reaction, 3 cleave. |
| `mark_cleave(t:ent)` | Records the once-per-turn Cleave attack. |
| `attacks_made(t:ent) -> int` | Attack rolls made this turn. |
| `extra_attack(t:ent, n:int=1)` | More attacks within the current Attack action. |
| `regain_legendary(t:ent, n:int=1)` | Restores legendary action uses. |
| `inspire(t:ent) -> bool` | Grants Heroic Inspiration. |
| `concentrate(seconds:int=0)` | The actor must maintain Concentration on what this action brings about. |
| `cast(s:spell, level:int=0, t:ent=0, at:point=0, bare:bool=0)` | Casts a spell without a slot or Material components; bare = without any, as items do and stat blocks that say so. |
| `learn(s:spell)` | Adds an always-prepared spell. |
| `scale_range(times:int, touch:int=30)` | Multiplies the spell's range.（需要上下文：use） |
| `add_range(feet:int)` | Extends the spell's range.（需要上下文：use） |
| `cast_from(t:ent)` | The spell begins in that creature's space as if the caster were there.（需要上下文：use） |
| `scale_duration(times:int, most:int)` | Multiplies the spell's duration up to a limit.（需要上下文：use） |
| `as_bonus_action()` | The spell is cast with a Bonus Action.（需要上下文：use） |
| `may_quicken() -> bool` | The spell takes an action, and no spell of level 1+ was cast before it on this turn.（需要上下文：use） |
| `quicken()` | The spell is cast with a Bonus Action, and none of level 1+ after it on this turn.（需要上下文：use） |
| `as_action()` | The spell is cast with a Magic action.（需要上下文：use） |
| `without_components(only_material:bool=0)` | The spell needs no components other than costly ones, or just no material.（需要上下文：use） |
| `without_concentration()` | The spell needs no Concentration.（需要上下文：use） |
| `more_targets(n:int, within:int=0)` | The spell may target more creatures, all within some feet of the first.（需要上下文：use） |
| `raise_slot(n:int)` | The spell counts as a higher level.（需要上下文：use） |
| `swap_damage(from:ints, to:damage)` | Turns the listed damage types of the spell into another.（需要上下文：use） |
| `raise_dc(n:int)` | Raises the save DC of this spell or action.（需要上下文：use） |
| `set_duration(seconds:int)` | Changes the spell's duration.（需要上下文：use） |
| `reroll_dice(n:int)` | Rerolls up to this many of the lowest damage dice.（需要上下文：damage） |
| `damage_types() -> ints` | The types in the damage at hand.（需要上下文：damage） |
| `bounce(t:ent)` | The spell one is responding to affects somebody else as well, usually its caster. |
| `protect(t:ents)` | These targets succeed on their saves against the current spell and take no damage from it. |
| `heighten(t:ent)` | This target has Disadvantage on its saves against the spell.（需要上下文：use） |
| `keep_slot()` | The slot isn't expended.（需要上下文：use） |
| `release_readied()` | Carries out the readied action. |

### 其他

| 函数 | 说明 |
|---|---|
| `give(t:ent, d:itemdef, n:int=1) -> item` | Puts items into a creature's possession. |
| `give_scroll(t:ent, s:spell) -> item` | Puts a Spell Scroll into a creature's possession. |
| `consume(i:item, n:int=1)` | Uses up an item. |
| `equip(t:ent, i:item)` | Takes an item in hand or puts it on. |
| `pick_weapon_type(melee:bool=1) -> itemdef` | Chooses a nonmagical kind of weapon. |
| `enchant(i:item, n:int)` | Sets a temporary magic bonus. |
| `identify(i:item)` | Reveals an item's properties. |
| `break_curses(t:ent) -> bool` | Lets a creature part with cursed items. |
| `gain_charges(i:item, n:int)` | Restores charges. |
| `use_charges(i:item, n:int=1) -> bool` | Expends charges; false if too few. |
| `corrode_armor(t:ent)` | Worn nonmagical armor loses 1 AC; at AC 10 it is destroyed. |
| `corrode_weapon(i:item)` | A nonmagical weapon takes -1 to attack rolls; at -5 it is destroyed. |
| `retrieve(i:item)` | An item lying anywhere comes to the actor. |
| `spent_ammunition(t:ent) -> int` | Pieces of ammunition it has shot and not searched for. |
| `gather_ammunition(t:ent)` | Recovers half of them; the rest is lost. |
| `put_down(i:item, at:point, n:int=0)` | The item leaves its owner and lies there; of a stack, n pieces or all of it. |
| `lose_belongings(t:ent, magic:bool)` | All magic items of a creature vanish, or else its money and everything nonmagical. |
| `hand_over(i:item, t:ent)` | The item changes hands. |
| `turn_into(i:item, d:itemdef, n:int=1) -> item` | Some items of a stack become others; a generic magic item takes the old item as its base. |
| `turn_mundane(i:item)` | A magic item loses its magic: what is left is its base, if any. |
| `reshape(i:item, d:itemdef)` | A generic magic weapon takes the form of another base weapon. |
| `pay(t:ent, cp:int) -> bool` | Spends money; false if too poor. |
| `narrate(text:str)` | Tells the game master about an effect to adjudicate. |
| `note(key:str, value:int=0, of:ent=0)` | Informs the frontend. |
| `refuse(why:str)` | It can't be done after all: the command leaves no trace. |
| `roll_on(t:table, result:int=0) -> int` | Rolls on a random table, or looks up a result rolled before. |
| `spend_hit_die(t:ent) -> int` | Expends a Hit Die and returns the roll. |
| `regain_hit_dice(t:ent, n:int)` | Restores expended Hit Dice. |
| `raise_ability(t:ent, a:ability, n:int, cap:int=20)` | Permanently changes an ability score. |
| `pass_time(seconds:int)` | Advances the clock outside combat. |
| `set_weather(wind:bool, rain:bool)` | Strong wind and heavy rain where the actor is. |
| `join_combat(t:ent)` | Rolls Initiative for a newcomer. |
| `swap_initiative(a:ent, b:ent)` | Two creatures trade places in the turn order. |
