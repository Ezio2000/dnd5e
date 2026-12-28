// A simple opponent. It knows no rules at all: it reads what the engine offers and tries it.

const living = (state) => state.entities.filter((e) => !e.dead && !e.object && e.hp > 0);

/** Answers whatever comes up during a computer-controlled turn. */
export function quickAnswer(decision) {
  switch (decision.kind) {
    case 'confirm': return true;
    case 'number': return decision.max;
    case 'point': return decision.origin.slice(0, 2);
    case 'direction': return [1, 0];
    case 'dice': return Array(decision.min).fill(Math.ceil(decision.max / 2));
    default: {
      const options = decision.options.map((o, i) => (decision.kind === 'entities' ? o.entity : i));
      // Where `repeat` allows it, several rays may share a target.
      return Array.from({ length: Math.max(decision.min, 1) }, (_, i) => options[decision.repeat ? i % options.length : i]);
    }
  }
}

/** Plays the whole turn of a creature; `report` receives the events of every step. */
export function playTurn(session, actor, report, decide = quickAnswer) {
  const run = (request) => {
    const response = session.resolveSync(request, decide);
    if (response.events.length > 0) report(response.events);
    return response.status === 'ok';
  };
  for (let steps = 0; steps < 12; steps++) {
    const state = session.call({ op: 'state' });
    const me = state.entities.find((e) => e.id === actor);
    if (!me || me.dead || me.hp === 0 || !state.combat.active || !isTurnOf(state, actor)) return;
    const enemies = living(state).filter((e) => e.team !== me.team)
      .map((e) => ({ ...e, feet: session.call({ op: 'distance', actor, target: e.id }).feet }))
      .sort((a, b) => a.feet - b.feet);
    if (enemies.length === 0) break;
    if (me.conditions?.includes('prone')) run({ op: 'stand', actor });
    if (!strike(session, actor, enemies, run)) {
      if (!approach(session, actor, enemies[0], run)) break;
    }
  }
  run({ op: 'end_turn', actor });
}

/** With shared turns, several creatures may act at the same time. */
export const isTurnOf = (state, id) => state.combat.turn === id || Boolean(state.combat.sharing?.includes(id));

/** Goes toward an enemy as far as the movement lasts; under one that flies, if there is no way up. */
export function approach(session, actor, enemy, run) {
  let way = session.call({ op: 'path', actor, target: enemy.id });
  if (!way.found) way = session.call({ op: 'path', actor, to: enemy.position, within: 5 });
  return way.found && way.movement_left > 0 && run({ op: 'move', actor, path: way.path, mode: way.mode });
}

const damaging = (a) => a.available && !a.triggered && !a.no_target && ['attack', 'action', 'bonus'].includes(a.cost)
  && ['creature', 'creature_or_object'].includes(a.target) && a.who !== 'ally' && a.who !== 'willing';

// Attacks first, the costliest spells before the cheap ones; whatever is refused leads to the next idea.
function strike(session, actor, enemies, run) {
  const menu = session.call({ op: 'actions', actor });
  const attacks = menu.actions.filter((a) => damaging(a) && a.cost === 'attack' && !/grapple|shove/.test(a.action));
  for (const enemy of enemies)
    for (const a of attacks)
      if (run({ op: 'use', actor, action: a.action, item: a.item, target: enemy.id })) return true;
  const weapons = session.call({ op: 'attacks', actor }).attacks.filter((w) => w.item && w.wielded);
  for (const w of weapons)
    if (run({ op: 'attack', actor, item: w.item, target: enemies[0].id })) return true;
  return false;
}
