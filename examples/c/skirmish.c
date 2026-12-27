// Two parties fight it out, driven through the C API: commands go in, events and questions come out.
//   example_skirmish [SEED]
#include "dnd5e/dnd5e.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static void check(dnd_status status, const char *what)
{
    if (status == DND_OK)
        return;
    fprintf(stderr, "%s: %s\n", what, dnd_status_name(status));
    exit(1);
}

// Everything the engine wants to know. A game would show a dialog here; this program is in a hurry: it takes the
// first option, says yes to every offer and lets the engine know at once.
static dnd_status decide(void *user, const dnd_decision *d, int64_t *values, uint32_t capacity, uint32_t *count)
{
    (void)user;
    const uint32_t n = d->kind == DND_DECIDE_CONFIRM || d->min < 1 ? 1 : (uint32_t)d->min;
    if (n > capacity)
        return DND_E_LIMIT;
    for (uint32_t i = 0; i < n; i++)
        values[i] = d->kind == DND_DECIDE_CONFIRM    ? 1
                    : d->kind == DND_DECIDE_ENTITIES ? (int64_t)d->options[i].entity
                    : d->kind == DND_DECIDE_NUMBER   ? d->max
                                                     : (int64_t)i;
    *count = n;
    return DND_OK;
}

static const char *name_of(dnd_session *s, dnd_id id)
{
    static char names[4][64]; // several names in one printf()
    static int next;
    char *name = names[next++ % 4];
    dnd_entity e;
    snprintf(name, 64, "%s", dnd_get_entity(s, id, &e) == DND_OK ? e.name : "somebody");
    return name;
}

static void tell(dnd_session *s, const dnd_content *c)
{
    dnd_event e;
    while (dnd_next_event(s, &e))
        switch (e.type) {
        case DND_EV_ROUND_STARTED: printf("--- round %d\n", (int)e.u.round_started.round); break;
        case DND_EV_ATTACK:
            printf("%s attacks %s with %s: %d against AC %d, %s\n", name_of(s, e.u.attack.attacker),
                   name_of(s, e.u.attack.target), dnd_def_name(c, e.cause), (int)e.u.attack.total, (int)e.u.attack.ac,
                   e.u.attack.critical ? "a critical hit" : e.u.attack.hit ? "hit" : "miss");
            break;
        case DND_EV_DAMAGE:
            printf("  %s takes %d %s damage (%d left)\n", name_of(s, e.u.damage.target), (int)e.u.damage.amount,
                   dnd_def_name(c, e.u.damage.damage_type), (int)e.u.damage.hp);
            break;
        case DND_EV_DIED: printf("  %s dies\n", name_of(s, e.u.died.who)); break;
        default: break;
        }
}

static dnd_id spawn(dnd_session *s, const dnd_content *c, const char *monster, int x, int y, int team)
{
    dnd_command cmd = {0};
    cmd.type = DND_CMD_SPAWN;
    cmd.def = dnd_content_find(c, "monster", monster);
    cmd.point.x = (int16_t)x;
    cmd.point.y = (int16_t)y;
    cmd.point.map = 1;
    cmd.has_point = true;
    cmd.a = team;
    check(dnd_submit(s, &cmd), monster);
    dnd_event e;
    dnd_id id = 0;
    while (dnd_next_event(s, &e))
        if (e.type == DND_EV_ENTITY_ADDED)
            id = e.u.entity_added.who;
    return id;
}

// The nearest living enemy, 0 when none is left.
static dnd_id enemy_of(dnd_session *s, dnd_id me)
{
    dnd_id ids[64], best = 0;
    dnd_entity self, e;
    const uint32_t n = dnd_list_entities(s, ids, 64);
    if (dnd_get_entity(s, me, &self) != DND_OK)
        return 0;
    for (uint32_t i = 0; i < n && i < 64; i++)
        if (dnd_get_entity(s, ids[i], &e) == DND_OK && !e.dead && e.team != self.team &&
            (best == 0 || dnd_distance(s, me, ids[i]) < dnd_distance(s, me, best)))
            best = ids[i];
    return best;
}

// Uses the first attack of the stat block that is possible right now and finds an enemy in reach.
static bool strike(dnd_session *s, dnd_id me)
{
    dnd_action_info list[128];
    const uint32_t n = dnd_list_actions(s, me, list, 128);
    dnd_command cmd = {0};
    cmd.type = DND_CMD_USE;
    cmd.actor = me;
    cmd.target = enemy_of(s, me);
    for (uint32_t i = 0; i < n && i < 128 && cmd.target != 0; i++) {
        if (!list[i].available || list[i].cost[0] != 'a' || list[i].cost[1] != 't') // "attack"
            continue;
        cmd.def = list[i].action;
        if (dnd_submit(s, &cmd) == DND_OK)
            return true;
    }
    return false;
}

int main(int argc, char **argv)
{
    dnd_content *content = NULL;
    dnd_session *s = NULL;
    check(dnd_content_create(NULL, &content), "content");
    check(dnd_content_add_srd(content), "SRD");
    check(dnd_content_link(content), "link");
    dnd_config cfg = {0};
    cfg.seed = argc > 1 ? strtoull(argv[1], NULL, 10) : 2024;
    cfg.decide = decide;
    check(dnd_session_create(content, &cfg, &s), "session");

    dnd_command cmd = {0};
    cmd.type = DND_CMD_MAP;
    cmd.point.map = 1;
    cmd.a = 20;
    cmd.b = 12;
    cmd.c = 3; // bright light
    cmd.def = dnd_content_find(content, "terrain", "floor");
    check(dnd_submit(s, &cmd), "map");
    spawn(s, content, "knight", 3, 4, 1);
    spawn(s, content, "bandit_captain", 3, 7, 1);
    spawn(s, content, "ogre", 14, 4, 2);
    spawn(s, content, "bugbear_warrior", 14, 7, 2);
    cmd = (dnd_command){0};
    cmd.type = DND_CMD_START_COMBAT;
    check(dnd_submit(s, &cmd), "initiative");
    tell(s, content);

    for (int turns = 0; turns < 200; turns++) {
        const dnd_id me = dnd_current_turn(s), foe = enemy_of(s, me);
        if (foe == 0)
            break;
        dnd_entity target;
        if (dnd_get_entity(s, foe, &target) != DND_OK)
            break;
        cmd = (dnd_command){0}; // walk up to the enemy: refused when that is too far, which is fine
        cmd.type = DND_CMD_MOVE;
        cmd.actor = me;
        cmd.point = target.position;
        cmd.point.x = (int16_t)(cmd.point.x + (cmd.point.x > 8 ? -1 : 1));
        cmd.has_point = true;
        (void)dnd_submit(s, &cmd);
        tell(s, content);
        while (strike(s, me)) // Multiattack keeps going until the engine says that no attack is left
            tell(s, content);
        cmd = (dnd_command){0};
        cmd.type = DND_CMD_END_TURN;
        check(dnd_submit(s, &cmd), "end of turn");
        tell(s, content);
    }
    printf("state %016" PRIx64 "\n", dnd_state_hash(s));
    dnd_session_destroy(s);
    dnd_content_destroy(content);
    return 0;
}
