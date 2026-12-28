// {"op": "schema"}: the JSON interface describes itself. Requests are checked against this description; bindings, type
// definitions and the check of the documentation are generated from it. There is one place to edit.
#include "api/call.h"

// Parameters are written as "name:type", "name:type!" when required. Types: `int`, `bool`, `text`, `dice`
// ("2d6+3"), `point` ([x, y, z, map]), `points`, `direction` ([dx, dy]), `creature`, `item`, `effect`, `zone`
// (ids), `creatures`, `ints`, `choices` (prepared answers by prompt), `kind` (of definitions), `any`, `a|b|c` (one
// of these words), `a|b|c*` (one or a list of them), `@kind` and `@kind*` (one and several definition ids of a kind).
// Every command takes `choices` as well.
typedef struct op_doc {
    const char *op, *params, *text;
} op_doc;

static const op_doc COMMANDS[] = {
    {"zone", "zone:@zone! at:point direction:direction target:creature actor:creature seconds:int dc:int level:int",
     "Puts an area into the world: a trap, a cloud, the weather of a map. target = what it moves with, actor = "
     "whose it is."},
    {"map", "map:int! width:int! height:int! terrain:@terrain light:dark|dim|bright grid:square|hex|hex_flat|free",
     "Creates (or replaces) a map of 5-foot cells. Maps have numbers from 1, and each has a grid of its own: squares, "
     "hexagons in rows of which the odd ones are shifted to the right by half a cell (hex), or hexagons in columns of "
     "which the odd ones are shifted down (hex_flat). On a free map nobody keeps to any cells: size, places and "
     "heights are in feet there, and creatures stand and walk wherever they like."},
    {"terrain", "terrain:@terrain cells:points from:point to:point direction:direction rise:int heights:ints "
     "kinds:ints at:point width:int map:int height:int light:int",
     "Changes cells: their terrain, their elevation in 5-foot steps (free maps: in feet), their light (0 = as the map, "
     "1 dark, 2 dim, 3 bright). Either those listed in `cells`, or a rectangle with the corners `from` and `to`, which "
     "rises by `rise` in a direction (else along its longer side) if it is a ramp. For whole landscapes, `heights` or "
     "`kinds` (numbers in terrain_names, see map_info) go row by row from `at`, `width` cells in each."},
    {"spawn", "monster:@monster! at:point name:text team:int controller:int level:int",
     "Brings in a creature or object from a stat block. level = level of the spell for scaling stat blocks."},
    {"create_character", "class:@class! name:text at:point team:int controller:int species:@species level:int "
     "alignment:lawful_good|neutral_good|chaotic_good|lawful_neutral|neutral|chaotic_neutral|lawful_evil|neutral_evil|"
     "chaotic_evil|unaligned wealth:bool",
     "Creates a character; whatever `choices` leaves open is asked. wealth = extra money for starting at level 5 or "
     "higher."},
    {"place", "actor:creature! at:point!", "Puts a creature somewhere without moving it there."},
    {"remove", "target:creature!", "Takes a creature out of the game."},
    {"set", "property:text! value:int! target:creature item:item map:int",
     "Sets the charges of an item; hp, max_hp, ac, temp_hp, team, controller, surprised, inspired, xp, money_cp, flying, alignment, exhaustion, "
     "initiative (first among equals) or treat_as_character of a creature; lair, underwater, strong_wind, heavy_rain, "
     "sunlight or light of a map; or the time."},
    {"option", "option:@option! value:int!", "Changes a house rule."},
    {"force_dice", "dice_results:ints!",
     "Fixes the results of the next dice, after those fixed before; an empty list forgets them."},
    {"start_combat", "targets:creatures", "Rolls Initiative for everybody, or for these."},
    {"end_combat", "", "Ends the fight."},
    {"join_combat", "target:creature!", "Rolls Initiative for a newcomer."},
    {"end_turn", "actor:creature", "Ends the current turn and starts the next. With shared turns, `actor` says whose."},
    {"face", "actor:creature! at:point direction:direction", "Looks toward a point or in a direction."},
    {"move", "actor:creature! to:point path:points mode:walk|climb|swim|fly|burrow jump:bool",
     "Moves along the cheapest path, along a given one, or in a single jump. Without a mode a creature goes on foot, or "
     "flies if it is in the air, wants to be there or won't get there on foot; under water it swims."},
    {"attack", "actor:creature! target:creature at:point item:item ammunition:item "
     "mode:two_handed|thrown|light|improvised*",
     "Attacks with a weapon, or with an Unarmed Strike when no item is named; at = the section of a wall to strike "
     "instead of a target. Several modes may be given as a list; "
     "improvised = used contrary to its design, such as a bow swung like a club."},
    {"use", "actor:creature! action:@action! target:creature targets:creatures at:point direction:direction "
     "item:item force:bool",
     "Takes an action, Bonus Action or free action of a creature, its items or its surroundings. force ignores a "
     "missing trigger."},
    {"cast", "actor:creature! spell:@spell! level:int ritual:bool target:creature targets:creatures at:point "
     "direction:direction item:item force:bool",
     "Casts a spell with a slot of `level`, from an item when one is given. force waives slots and components."},
    {"ready", "actor:creature! action:@action item:item spell:@spell level:int when:manual|approach|attack|cast|move "
     "range:int target:creature trigger:text",
     "Readies an action, an attack (action attack, with a weapon as item), a spell or, without any of them, movement "
     "until something happens within `range` feet. target = the only creature it waits for."},
    {"trigger_ready", "actor:creature! target:creature targets:creatures at:point direction:direction",
     "What the creature was waiting for happens now. target, at = whom or where it strikes, or where it moves."},
    {"stand", "actor:creature!", "Stands up."},
    {"drop_prone", "actor:creature!", "Drops prone."},
    {"mount", "actor:creature! target:creature! independent:bool", "Mounts a creature."},
    {"dismount", "actor:creature!", "Dismounts."},
    {"land", "actor:creature!", "Flies down to the ground."},
    {"release", "actor:creature! target:creature!", "Lets go of a grappled creature."},
    {"end_concentration", "actor:creature!", "Stops concentrating."},
    {"dismiss", "actor:creature effect_id:effect zone_id:zone",
     "Ends an effect or area of the actor's own; without an actor the game master ends any."},
    {"give_item", "target:creature! item:@item! base:@item spell:@spell quantity:int unidentified:bool",
     "Creates an item. base = the kind of weapon or armor a generic magic item is made of; spell = what a Spell Scroll "
     "holds."},
    {"transfer", "actor:creature! item:item! target:creature quantity:int",
     "Hands an item over, or drops it when nobody is named."},
    {"pick_up", "actor:creature! item:item!", "Picks up an item within reach."},
    {"stow", "actor:creature! item:item! container:item quantity:int",
     "Puts an item into a container, or takes it out when none is named."},
    {"equip", "actor:creature! item:item! slot:main_hand|off_hand|both_hands|armor|head|eyes|neck|cloak|body|arms|"
     "hands|belt|feet|ring|orbit|carried", "Wields or dons an item."},
    {"unequip", "actor:creature! item:item!", "Sheathes or doffs an item."},
    {"attune", "actor:creature! item:item! now:bool", "Attunes to an item during the next Short Rest, or at once."},
    {"end_attunement", "actor:creature! item:item!", "Ends the attunement to an item."},
    {"identify", "actor:creature! item:item! now:bool", "Identifies an item during the next Short Rest, or at once."},
    {"light_item", "actor:creature! item:item! on:bool!", "Lights or puts out a torch, lamp or the like."},
    {"buy", "actor:creature! item:@item! base:@item spell:@spell quantity:int", "Buys at list price."},
    {"sell", "actor:creature! item:item! quantity:int", "Sells: treasure at full price, equipment for half."},
    {"craft", "actor:creature! item:@item! base:@item targets:creatures keep_time:bool",
     "Crafts an item with the help of `targets`. keep_time leaves the clock alone."},
    {"scribe", "actor:creature! spell:@spell! keep_time:bool", "Writes a Spell Scroll."},
    {"short_rest", "targets:creatures!", "Takes a Short Rest."},
    {"long_rest", "targets:creatures! hours:int resume:bool review:bool",
     "Takes a Long Rest. hours = when something interrupts it, resume = goes on with an interrupted one. review asks "
     "about picks that may change, such as Weapon Mastery."},
    {"advance_time", "seconds:int!", "Lets time pass outside combat."},
    {"travel", "targets:creatures! biome:@biome! pace:slow|normal|fast hours:int actor:creature road:bool "
     "forage:bool gallop:bool speed:int vehicle:@vehicle",
     "Travels overland. actor = who navigates and forages; gallop = mounts cover twice the distance in the first hour; "
     "speed = Speed of special movement such as Wind Walk; vehicle = the ship that carries everybody."},
    {"consume", "actor:creature! food:int water:int",
     "Eats and drinks, in tenths of a pound and tenths of a gallon."},
    {"award_xp", "targets:creatures! amount:int!", "Splits Experience Points."},
    {"level_up", "actor:creature! class:@class force:bool",
     "Gains a level. force ignores missing Experience Points."},
    {"prepare", "actor:creature! class:@class spells:@spell*!", "Chooses the prepared spells."},
    {"copy_spell", "actor:creature! spell:@spell! item:item",
     "Copies a spell into the spellbook, from another spellbook or from a scroll (item)."},
    {"inspire", "target:creature!", "Grants Heroic Inspiration."},
    {"check", "actor:creature! skill:text! ability:@ability tool:@item task:@tag dc:int advantage:int sight:bool "
     "hearing:bool at:point target:creature",
     "Makes an ability check. skill also takes an ability or a tool; sight, hearing = the senses it relies on, at = the "
     "place looked at."},
    {"save", "actor:creature! ability:text! dc:int advantage:int effect:@effect target:creature",
     "Makes a saving throw. effect = what it is meant to avert, target = who forces it."},
    {"damage", "target:creature at:point dice:dice! type:@damage_type actor:creature",
     "Deals damage to a creature, an object or the section of a wall at a point."},
    {"heal", "target:creature! dice:dice! actor:creature", "Restores Hit Points."},
    {"apply", "target:creature! effect:@effect! seconds:int dc:int stacks:int actor:creature",
     "Puts a condition or another effect on a creature."},
    {"unapply", "target:creature! effect:@effect!", "Ends a condition or another effect."},
    {"expose", "target:creature! effect:@effect! level:int dc:int actor:creature",
     "Contact with a poison, contagion, curse or hazard, saving throw included."},
    {"kill", "target:creature! actor:creature", "Kills outright."},
    {"revive", "target:creature! hp:int", "Returns a creature to life."},
    {"teleport", "target:creature! to:point!", "Moves a creature instantly."},
    {"push", "target:creature! actor:creature at:point feet:int!",
     "Pushes away from the actor or from a point; negative feet pull."},
    {"roll", "actor:creature dice:dice!", "Rolls dice."},
    {"roll_table", "actor:creature table:@table!", "Rolls on a random table and applies the result."},
};
static_assert(countof(COMMANDS) == DND_CMD_COUNT - 1);

static const op_doc QUERIES[] = {
    {"answer", "value:any!",
     "Answers the pending decision: true/false, a label, an index, a number, \"#ID\", or a list of them."},
    {"cancel", "", "Takes back the command that asks, with everything it did so far."},
    {"preview", "command:any!",
     "What would come of a command if all went well for its actor: the events and, in `chances`, how likely each roll "
     "is to succeed. Nothing happens. Dice show their average, questions get the simplest answer unless `choices` has "
     "one."},
    {"state", "", "Clock, combat, creatures, areas and items on the ground."},
    {"map_info", "map:int light:bool", "Grid, terrain, elevation and, on request, light of every cell."},
    {"sheet", "actor:creature!", "Everything about a creature."},
    {"actions", "actor:creature!", "What a creature can do now, and why not."},
    {"attacks", "actor:creature!", "Attack bonus and damage with each weapon."},
    {"path", "actor:creature! to:point target:creature within:int mode:walk|climb|swim|fly|burrow",
     "The cheapest path to a cell, or to within some feet of it, and the mode it takes; or up to a creature, near enough "
     "to touch it unless `within` says otherwise."},
    {"reachable", "actor:creature! mode:walk|climb|swim|fly|burrow budget:int",
     "Cells in reach as [x, y, cost], without a mode by whatever means the creature has."},
    {"targets", "actor:creature! action:@action spell:@spell item:item",
     "Whom an action or a spell could be aimed at right now."},
    {"distance", "actor:creature! target:creature!", "Distance in feet."},
    {"can_see", "actor:creature! target:creature!", "Whether the actor sees the target."},
    {"encounter", "", "XP of the monsters against the party's budgets."},
    {"definition", "kind:kind! id:text!", "One entry of the compendium."},
    {"definitions", "kind:kind! details:bool from:int count:int", "All entries of a kind."},
    {"save_game", "", "The whole game as text."},
    {"load_game", "data:text!", "Replaces the game by a saved one."},
    {"hash", "", "Fingerprint of the state: equal games have equal hashes."},
    {"version", "", "Version of the engine."},
    {"schema", "", "This description."},
};

typedef struct param {
    sv name, type;
    bool required;
} param;

static bool next_param(const char **text, param *out)
{
    const char *p = *text;
    while (*p == ' ')
        p++;
    out->name = (sv){.p = p};
    while (*p != '\0' && *p != ':')
        p++;
    out->name.n = (u32)(p - out->name.p);
    if (*p == '\0')
        return false;
    out->type = (sv){.p = ++p};
    while (*p != '\0' && *p != ' ')
        p++;
    out->type.n = (u32)(p - out->type.p);
    out->required = p[-1] == '!';
    out->type.n -= out->required;
    *text = p;
    return true;
}

// --- requests are what the description says --------------------------------------------------------------------------
static const op_doc *find_op(sv op, bool *command)
{
    *command = true;
    for (u32 i = 0; i < countof(COMMANDS); i++)
        if (sv_is(op, COMMANDS[i].op))
            return &COMMANDS[i];
    *command = false;
    for (u32 i = 0; i < countof(QUERIES); i++)
        if (sv_is(op, QUERIES[i].op))
            return &QUERIES[i];
    return nullptr;
}

static bool one_of(sv words, sv word)
{
    for (u32 at = 0; at < words.n;) {
        u32 end = at;
        while (end < words.n && words.p[end] != '|')
            end++;
        if (word.n > 0 && word.n == end - at && memcmp(word.p, words.p + at, word.n) == 0)
            return true;
        at = end + 1;
    }
    return false;
}

// What is wrong with the value of a parameter, if anything.
static const char *judge_value(const json *v, sv type)
{
    static const struct {
        const char *name;
        u32 takes;
        const char *otherwise;
    } types[] = {
        {"int", 1u << J_NUM, "expected_a_number"}, {"bool", 1u << J_BOOL | 1u << J_NUM, "expected_true_or_false"},
        {"text", 1u << J_STR, "expected_text"}, {"dice", 1u << J_STR, "expected_text"},
        {"point", 1u << J_ARR | 1u << J_OBJ, "bad_point"}, {"points", 1u << J_ARR, "expected_a_list"},
        {"direction", 1u << J_ARR | 1u << J_OBJ, "bad_direction"}, {"creature", 1u << J_NUM, "expected_an_id"},
        {"creatures", 1u << J_ARR, "expected_a_list"}, {"item", 1u << J_NUM, "expected_an_id"},
        {"effect", 1u << J_NUM, "expected_an_id"}, {"zone", 1u << J_NUM, "expected_an_id"},
        {"ints", 1u << J_ARR, "expected_a_list"}, {"choices", 1u << J_OBJ, "expected_answers_by_prompt"},
        {"kind", 1u << J_STR, "expected_text"}, {"any", ~0u, ""},
    };
    for (u32 i = 0; i < countof(types); i++)
        if (sv_is(type, types[i].name))
            return (types[i].takes >> v->type & 1) != 0 ? nullptr : types[i].otherwise;
    const bool several = type.p[type.n - 1] == '*';
    if (type.p[0] == '@') {
        if (several)
            return v->type == J_ARR ? nullptr : "expected_a_list";
        return v->type == J_STR || v->type == J_NUM ? nullptr : "expected_a_name";
    }
    type.n -= several;
    for (const json *word = several && v->type == J_ARR ? v->child : v; word != nullptr; word = word->next) {
        if (word->type != J_STR || !one_of(type, word->str))
            return "unknown_word";
        if (word == v)
            break;
    }
    return nullptr;
}

status check_request(session *s, const json *req, sv op)
{
    bool command;
    const op_doc *doc = find_op(op, &command);
    if (doc == nullptr)
        return DND_OK; // whoever runs it will notice
    param p;
    for (const json *v = req->child; v != nullptr; v = v->next) {
        bool known = sv_is(v->key, "op");
        const char *wrong = nullptr;
        if (command && sv_is(v->key, "choices")) {
            known = true;
            wrong = v->type != J_NULL ? judge_value(v, sv_from("choices")) : nullptr;
        }
        for (const char *list = doc->params; !known && next_param(&list, &p);)
            if (sv_eq(p.name, v->key)) {
                known = true;
                wrong = v->type != J_NULL ? judge_value(v, p.type) : nullptr;
            }
        if (!known || wrong != nullptr)
            return refuse_param(s, v->key, known ? wrong : "unknown_parameter");
    }
    for (const char *list = doc->params; next_param(&list, &p);) {
        const json *v = req->child;
        while (v != nullptr && (v->type == J_NULL || !sv_eq(v->key, p.name)))
            v = v->next;
        if (p.required && v == nullptr)
            return refuse_param(s, p.name, "missing_parameter");
    }
    return DND_OK;
}

// --- the description itself ------------------------------------------------------------------------------------------
static void write_param(jw *w, param p)
{
    jw_open(w, '{');
    jw_key(w, "name");
    jw_str(w, p.name);
    jw_key(w, "type");
    jw_str(w, p.type);
    if (p.required)
        JW_BOOL(w, "required", true);
    jw_close(w, '}');
}

static void write_ops(jw *w, const char *key, const op_doc *list, u32 n, bool commands)
{
    jw_key(w, key);
    jw_open(w, '[');
    for (u32 i = 0; i < n; i++) {
        jw_open(w, '{');
        JW_STR(w, "op", list[i].op);
        JW_STR(w, "text", list[i].text);
        jw_key(w, "params");
        jw_open(w, '[');
        param p;
        for (const char *text = list[i].params; next_param(&text, &p);)
            write_param(w, p);
        if (commands)
            write_param(w, (param){.name = sv_from("choices"), .type = sv_from("choices")});
        jw_close(w, ']');
        jw_close(w, '}');
    }
    jw_close(w, ']');
}

status query_schema(session *s, jw *w)
{
    static const char *const kinds[] = {
#define X(k, word, ...) word,
        DEF_KIND_LIST(X)
#undef X
    };
    static const char *const decisions[] = {
#define X(name, text) text,
        DND_DECISION_LIST(X)
#undef X
    };
    static const char *const statuses[] = {
#define X(name, value, text) text,
        DND_STATUS_LIST(X)
#undef X
    };
    JW_STR(w, "version", dnd_version());
    write_ops(w, "commands", COMMANDS, countof(COMMANDS), true);
    write_ops(w, "queries", QUERIES, countof(QUERIES), false);
    write_event_schema(w);
    jw_key(w, "decisions");
    jw_open(w, '[');
    for (u32 i = 0; i < countof(decisions); i++)
        jw_cstr(w, decisions[i]);
    jw_close(w, ']');
    jw_key(w, "statuses");
    jw_open(w, '[');
    for (u32 i = 0; i < countof(statuses); i++)
        jw_cstr(w, statuses[i]);
    jw_close(w, ']');
    jw_key(w, "kinds");
    jw_open(w, '{');
    for (u32 i = 0; i < countof(kinds); i++)
        if (kinds[i][0] != '\0')
            JW_INT(w, kinds[i], (i64)s->db->by_kind[i].len);
    jw_close(w, '}');
    return DND_OK;
}
