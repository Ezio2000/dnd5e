// The Chinese words for what the engine names by ids. Whatever is missing here goes by its English name.
import { pretty } from '../shared/narrator.js';

export const NAMES = {
  shove: '推撞', leap: '跳跃', throw_item: '投掷物品', hurl: '举起投掷', dip: '涂抹武器', set_ablaze: '点火',
  help: '救援', hide: '躲藏', pick_pocket: '扒窃', dash: '冲刺', disengage: '撤离', dodge: '闪避', search: '搜索',
  unarmed_grapple: '擒抱', escape_grapple: '挣脱', stand: '起身', gash: '割裂', sweep: '横扫',
  pommel_blow: '剑柄敲击', skull_rattler: '震荡一击', knock_down: '击倒', numbing_blow: '麻木一击', feint: '佯攻',
  disarming_blow: '缴械', leg_strike: '断筋', deep_thrust: '贯刺', rushing_strike: '冲锋', take_aim: '瞄准',
  stubborn_swing: '不甘的一击', 'oil.throw': '投掷油瓶', 'oil.pour': '倒油', 'caltrops.spread': '撒铁蒺藜',
  'alchemists_fire.throw': '投掷炼金火', 'smoke_flask.throw': '投掷烟雾瓶', 'spark_flask.throw': '投掷电火瓶',
  'water_flask.throw': '投掷水瓶', 'acid_vial.throw': '投掷酸液', 'healing_potion.drink': '喝治疗药水',
  'rope.bind': '捆绑', 'fighter.second_wind.breathe': '回气', 'fighter.action_surge.surge': '动作激增',
  'healers_kit.treat': '急救', 'ball_bearings.spill': '撒滚珠', cunning_dash: '灵巧冲刺',
  cunning_disengage: '灵巧撤离', cunning_hide: '灵巧躲藏', 'rogue.steady_aim.aim': '稳固瞄准', nimble_fingers: '快手',
  divine_spark: '神圣火花', turn_undead: '驱散亡灵', 'life_domain.preserve_life.preserve': '维持生命',
  'holy_water.throw': '投掷圣水', healing_potion: '治疗药水', spear: '矛', greatsword: '巨剑', longsword: '长剑',
  shortsword: '短剑', dagger: '匕首', flail: '连枷', longbow: '长弓', shortbow: '短弓', javelin: '标枪',
  mace: '硬头锤', quarterstaff: '长棍', warhammer: '战锤', maul: '巨锤', scimitar: '弯刀', fire_bolt: '火焰箭',
  ray_of_frost: '冷冻射线', shocking_grasp: '电爪', grease: '油腻术', magic_missile: '魔法飞弹',
  burning_hands: '燃烧之手', thunderwave: '雷鸣波', web: '蛛网术', misty_step: '迷踪步', shield: '护盾术',
  sacred_flame: '圣火术', healing_word: '治愈真言', cure_wounds: '疗伤术', create_or_destroy_water: '造水 / 枯水',
  guiding_bolt: '光导箭', bless: '祝福术', bane: '灾祸术', aid: '援助术', resistance: '提升抗性', guidance: '神导术',
  lesser_restoration: '次级复原术', light: '光亮术', mage_hand: '法师之手', invisibility: '隐形术',
  scorching_ray: '灼热射线', create: '造水', destroy: '枯水', wet: '浸湿', burning: '着火', bleeding: '流血',
  dazed: '晕眩', unsteady: '不稳', hidden: '隐匿', prone: '倒地', corroded: '腐蚀', high_ground: '高低差',
};

export const NOTES = {
  lost_in_the_depths: '坠入深渊', spotted: '被发现了', went_out: '熄灭了', surprised: '措手不及',
  caught_stealing: '发觉了扒手', kept_its_feet: '站稳了脚跟',
};

export const REFUSALS = {
  out_of_range: '太远了', total_cover: '被挡住了', no_path: '走不过去', not_enough_movement: '移动力不够',
  no_movement: '移动力用完了', cannot_see_target: '看不见', cannot_jump_that_high: '跳不了那么高',
  nothing_to_dip_into: '附近没有火、毒或酸', too_heavy_to_throw_that_far: '扔不了那么远',
  in_plain_sight: '敌人正看着', invalid_target: '目标不合适', no_valid_target: '目标不合适',
  action_already_used: '动作用过了', bonus_action_already_used: '附赠动作用过了',
};

export const PROMPTS = {
  opportunity_attack: '发动借机攻击？', react: '作出反应？', item: '哪一件？', slot: '用哪一环法术位？',
  point: '点选一个位置',
};

/** The word for a rule: by its full id, by the last part of it, or by the name the engine gives it. */
export const label = (id, name) => NAMES[id] ?? NAMES[id?.split('.').at(-1)] ?? name ?? pretty(id);
