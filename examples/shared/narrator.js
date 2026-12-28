// Turns events into sentences. All that a user interface adds to the engine is presentation.

const DAMAGE = {
  acid: '强酸', bludgeoning: '钝击', cold: '寒冷', fire: '火焰', force: '力场', lightning: '闪电', necrotic: '暗蚀',
  piercing: '穿刺', poison: '毒素', psychic: '心灵', radiant: '光耀', slashing: '挥砍', thunder: '雷鸣',
};
const CONDITIONS = {
  blinded: '目盲', charmed: '魅惑', deafened: '耳聋', exhaustion: '力竭', frightened: '恐慌', grappled: '受擒',
  incapacitated: '失能', invisible: '隐形', paralyzed: '麻痹', petrified: '石化', poisoned: '中毒', prone: '倒地',
  restrained: '束缚', stunned: '震慑', unconscious: '昏迷',
};
const CHECKS = { save: '豁免', check: '检定', death_save: '死亡豁免', initiative: '先攻' };
const ABILITIES = { str: '力量', dex: '敏捷', con: '体质', int: '智力', wis: '感知', cha: '魅力' };

export const pretty = (id) => (id ?? '').split('.').at(-1).replaceAll('_', ' ').replace(/\b\w/g, (c) => c.toUpperCase());

/**
 * `name` gives the name of a creature, `word` that of a rule, such as 'fire_bolt'.
 * @returns {{ text: string, tone: 'turn' | 'hit' | 'miss' | 'good' | 'bad' | 'info' }[]}
 */
export function narrate(events, name, word = pretty) {
  const lines = [];
  const say = (tone, text) => lines.push({ tone, text });
  for (const e of events) {
    switch (e.type) {
      case 'round_started': say('turn', `第 ${e.round} 轮`); break;
      case 'turn_started': say('turn', `${name(e.who)} 的回合`); break;
      case 'attack':
        say(e.hit ? 'hit' : 'miss', `${name(e.attacker)} 以 ${word(e.cause) || '徒手'} 攻击 ${name(e.target)}：`
          + `${e.total} 对 AC ${e.ac}，${e.critical ? '重击！' : e.hit ? '命中' : '未命中'}`);
        break;
      case 'd20_test':
        if (e.kind === 'attack' || e.kind === 'initiative') break;
        say(e.success ? 'good' : 'bad', `${name(e.who)} ${ABILITIES[e.ability] ?? ''}${CHECKS[e.kind]}：${e.total}`
          + `${e.target_number ? ` 对 DC ${e.target_number}，${e.success ? '成功' : '失败'}` : ''}`);
        break;
      case 'damage':
        if (e.amount > 0) say('bad', `${name(e.target)} 受到 ${e.amount} 点${DAMAGE[e.damage_type] ?? ''}伤害（剩余 ${e.hp}）`);
        break;
      case 'healing': say('good', `${name(e.target)} 恢复 ${e.amount} 点生命（${e.hp}）`); break;
      case 'condition':
        say(e.active ? 'bad' : 'good', `${name(e.who)} ${e.active ? '陷入' : '摆脱'}${CONDITIONS[e.condition] ?? word(e.condition)}`);
        break;
      case 'spell_cast': say('info', `${name(e.who)} 施放 ${word(e.spell)}`); break;
      case 'action': if (e.cost !== 'attack') say('info', `${name(e.who)} 使用 ${word(e.action)}`); break;
      case 'pushed': if (e.from.join() !== e.to.join()) say('info', `${name(e.who)} 被迫移到 (${e.to[0]}, ${e.to[1]})`); break;
      case 'teleported': if (e.to[2] !== undefined && e.to[3] === e.from[3]) say('info', `${name(e.who)} 瞬间移到别处`); break;
      case 'note': if (e.key === 'lost_in_the_depths') say('bad', `${name(e.who)} 坠入深渊`); break;
      case 'fell': say('bad', `${name(e.who)} 坠落 ${e.feet} 尺`); break;
      case 'temp_hp': if (e.amount) say('good', `${name(e.target)} 有 ${e.amount} 点临时生命`); break;
      case 'terrain_changed': if (e.terrain) say('info', `(${e.at[0]}, ${e.at[1]}) 变为 ${word(e.terrain)}`); break;
      case 'zone_breached': say('info', `(${e.at[0]}, ${e.at[1]}) 处的墙被打穿`); break;
      case 'died': say('bad', `${name(e.who)} 倒下了`); break;
      case 'combat_ended': say('turn', '战斗结束'); break;
      default: break;
    }
  }
  return lines;
}
