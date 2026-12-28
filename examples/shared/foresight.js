// An opponent that thinks one step ahead. It knows no rules either: it asks the engine what would come of everything
// it could do and takes what hurts the other side most. Thus it finds out on its own that a shove over the edge kills,
// that a barrel next to the enemy is worth an arrow, and that a cloud of fumes explodes.
import { approach, isTurnOf, quickAnswer } from './tactics.js';

const IDLE = new Set(['dash', 'dodge', 'ready', 'search', 'study', 'influence', 'utilize']);

const OUT = 8; // what it is worth that somebody is out of the fight, besides the Hit Points

/** What a course of events is worth to a side: harm done to others, weighed by how likely it is, minus harm to friends. */
export function worth({ events, chances = [] }, state, team) {
  const known = new Map(state.entities.map((e) => [e.id, { ...e }]));
  const luck = (id) => chances.reduce((p, c) => { // attacks on it must hit, and it mustn't resist
    if (c.who === id && c.kind !== 'attack') return p * (100 - c.percent) / 100;
    return c.against === id && c.who !== id ? p * c.percent / 100 : p;
  }, 1);
  let sum = 0;
  for (const e of events) {
    const id = e.target ?? e.who, victim = known.get(id);
    if (!victim || victim.object || victim.dead) continue;
    const sign = victim.team === team ? -1.5 : 1;
    if (e.type === 'damage') {
      sum += sign * luck(id) * (Math.min(e.amount, victim.hp) + (e.hp === 0 && victim.hp > 0 ? OUT : 0));
      victim.hp = e.hp;
    } else if (e.type === 'died') {
      sum += sign * luck(id) * (victim.hp + (victim.hp > 0 ? OUT : 0));
      victim.dead = true;
    } else if (e.type === 'condition' && e.active) {
      sum += sign * luck(id) * 2;
    } else if (e.type === 'healing') {
      sum -= sign * (e.amount / 2 + (victim.hp === 0 ? 3 : 0)); // to put an end to the enemy is better than to patch up
      victim.hp = e.hp;
    }
  }
  return sum;
}

/** Everything the creature could do right now, as requests. */
export function* ideas(session, state, actor) {
  const { actions, spells } = session.call({ op: 'actions', actor });
  const me = state.entities.find((e) => e.id === actor);
  const places = state.entities.filter((e) => !e.dead && e.id !== actor && e.team !== me.team).map((e) => e.position);
  const aim = function* (spec, request) {
    if (!spec.available || spec.triggered || spec.no_target) return;
    if (['creature', 'creature_or_object', 'object'].includes(spec.target))
      for (const target of session.call({ ...request, op: 'targets' }).targets) yield { ...request, target };
    else if (spec.from_self)
      for (const [x, y] of places) yield { ...request, direction: [x - me.position[0], y - me.position[1]] };
    else if (spec.target === 'area') for (const at of places) yield { ...request, at };
  };
  for (const w of me.character ? session.call({ op: 'attacks', actor }).attacks : []) // monsters have theirs among the actions
    for (const e of state.entities) if (w.item && !e.dead && e.id !== actor) yield { op: 'attack', actor, item: w.item, target: e.id };
  for (const a of actions)
    if (!IDLE.has(a.action) && ['attack', 'action', 'bonus'].includes(a.cost))
      yield* aim(a, { op: 'use', actor, action: a.action, item: a.item });
  for (const s of spells) yield* aim(s, { op: 'cast', actor, spell: s.spell });
}

/** Plays the whole turn of a creature; `report` receives the events of every step and may take its time. */
export async function playAhead(session, actor, report, decide = quickAnswer) {
  const run = async (request) => {
    const response = session.resolveSync(request, decide);
    if (response.events.length > 0) await report(response.events);
    return response.status === 'ok';
  };
  for (let steps = 0; steps < 8; steps++) {
    const state = session.call({ op: 'state' }), me = state.entities.find((e) => e.id === actor);
    if (!me || me.dead || me.hp === 0 || !state.combat.active || !isTurnOf(state, actor)) return;
    if (me.conditions?.includes('prone')) await run({ op: 'stand', actor });
    let best = null, most = .5;
    for (const request of ideas(session, state, actor)) {
      const ahead = session.preview(request);
      const value = ahead.status === 'ok' ? worth(ahead, state, me.team) : 0;
      if (value > most) [best, most] = [request, value];
    }
    if (best && await run(best)) continue;
    const enemies = state.entities.filter((e) => !e.dead && !e.object && e.hp > 0 && e.team !== me.team)
      .map((e) => ({ ...e, feet: session.call({ op: 'distance', actor, target: e.id }).feet })).sort((a, b) => a.feet - b.feet);
    if (enemies.length === 0 || !(await approach(session, actor, enemies[0], run))) break;
  }
  await run({ op: 'end_turn', actor });
}
