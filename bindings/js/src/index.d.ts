import type {
  Answer, CommandRequest, DecisionKind, DefinitionId, DefinitionKind, Direction, EffectId, EntityId, GameEvent,
  ItemId, Point, QueryRequest, Status, ZoneId,
} from './protocol.js';

export * from './protocol.js';

export interface Diagnostic {
  file: string;
  line: number;
  column: number;
  warning: boolean;
  message: string;
}

/** Something is wrong with a content pack; `diagnostics` tells where. */
export class ContentError extends Error {
  readonly diagnostics: Diagnostic[];
}

export type WasmSource = string | URL | Response | BufferSource | WebAssembly.Module;

export interface HostFunction {
  /** In the engine's notation: 'a:int, target:ent -> bool'. */
  signature: string;
  /** Must depend on its arguments alone: commands are replayed after every decision. */
  call(...args: number[]): number | bigint | boolean | void;
}

export interface EngineOptions {
  /** Where the module comes from; by default dnd5e.wasm next to this package. */
  wasm?: WasmSource | Promise<WasmSource>;
  /** false leaves out the bundled SRD 5.2.1 content. */
  srd?: boolean;
  /** 'bg3_house' adds the bundled house rules for games that play like a computer role-playing game. Default 'srd'. */
  rules?: 'srd' | 'bg3_house';
  /** More content; later packs may patch or override earlier ones. */
  packs?: Record<string, string> | Array<{ name: string; text: string }>;
  /** Functions callable from content scripts. */
  functions?: Record<string, HostFunction>;
}

/** A compiled rule set. Any number of sessions may play by it. */
export class Engine {
  static create(options?: EngineOptions): Promise<Engine>;
  /** What the compiler said about the content; after a successful start only warnings. */
  readonly diagnostics: Diagnostic[];
  /** Equal seeds and equal commands give equal games, here and in native builds. */
  createSession(options?: { seed?: number | bigint }): Session;
  /** Frees the content. Dispose of the sessions first. */
  dispose(): void;
}

/** What the engine wants to know before it can go on with a command. */
export interface Decision {
  serial: number;
  kind: DecisionKind;
  /** Stable key, such as 'opportunity_attack' or 'wizard.skill'. */
  prompt: string;
  /** Creature the decision is made for. */
  entity: EntityId;
  /** Player responsible for it; 0 = game master. */
  controller: number;
  /** Rule element that asks. */
  rule?: DefinitionId;
  /** Whom it is about. */
  subject?: EntityId;
  min?: number;
  max?: number;
  /** The same option may be picked more than once. */
  repeat?: boolean;
  options?: Array<{ label: string; def?: DefinitionId; entity?: EntityId; item?: ItemId }>;
  origin?: Point;
  range?: number;
  in_sight?: boolean;
  area?: string;
  size?: number;
  width?: number;
}

export interface Refusal {
  /** Stable key, such as 'not_enough_movement'. */
  reason: string;
  /** Malformed requests: the parameter at fault. */
  parameter?: string;
  rule?: DefinitionId;
  entity?: EntityId;
  value?: number;
  /** Script errors only. */
  file?: string;
  line?: number;
}

export interface CommandResponse {
  status: Status;
  error?: Refusal;
  events: GameEvent[];
  decision?: Decision;
}

export interface QueryResponse {
  status: Status;
  error?: Refusal;
}

export interface EntitySummary {
  id: EntityId;
  name: string;
  monster?: DefinitionId;
  form?: DefinitionId;
  object?: true;
  character?: true;
  team: number;
  controller: number;
  hp: number;
  max_hp: number;
  temp_hp?: number;
  ac: number;
  size: string;
  dead?: true;
  stable?: true;
  death_saves?: { successes: number; failures: number };
  flying?: true;
  mount?: EntityId;
  rider?: EntityId;
  summoner?: EntityId;
  position: Point;
  /** Degrees, clockwise from the east; only where it matters (option `sight_cones`). */
  facing?: number;
  conditions?: DefinitionId[];
  concentration?: DefinitionId;
}

export interface ZoneSummary {
  id: ZoneId;
  zone: DefinitionId;
  source: EntityId;
  host?: EntityId;
  /** Nobody has noticed it yet: don't show it to the players. */
  secret?: true;
  position: Point;
  shape: string;
  size: number;
  width?: number;
  direction?: Direction;
  /** What is missing from it, such as breached sections of a wall: squares of cells, or single hexagons. */
  gaps?: Array<{ position: Point; size: number }>;
  /** Surfaces: what they cover, as runs of cells along a row. */
  cells?: Array<[x: number, y: number, count: number]>;
  seconds_left?: number;
}

export interface CombatSummary {
  active: boolean;
  round?: number;
  turn?: EntityId;
  order?: Array<{ entity: EntityId; initiative: number }>;
  /** Allies who take their turns together and haven't ended them yet (option `shared_turns`). */
  sharing?: EntityId[];
}

export interface StateResponse extends QueryResponse {
  time: number;
  combat: CombatSummary;
  entities: EntitySummary[];
  zones: ZoneSummary[];
  ground_items: Array<{ id: ItemId; item: DefinitionId; quantity: number; position: Point }>;
}

export interface MapInfoResponse extends QueryResponse {
  /**
   * Squares, hexagons in rows (odd ones shifted to the right) or in columns (odd ones shifted down), or none: creatures
   * stand wherever they like, measured in feet.
   */
  grid: 'square' | 'hex' | 'hex_flat' | 'free';
  width: number;
  height: number;
  /** Names of the numbers in `terrain`. */
  terrain_names: DefinitionId[];
  /** Row by row. */
  terrain: number[];
  elevation: number[];
  /** 1 dark, 2 dim, 3 bright; only on request. */
  light?: number[];
}

export interface BonusDie { from?: DefinitionId; dice: number; sides: number }

export interface ItemSummary {
  id: ItemId;
  item: DefinitionId;
  base?: DefinitionId;
  quantity: number;
  slot?: string;
  container?: ItemId;
  attuned?: boolean;
  unidentified?: true;
  charges?: number;
  charges_maximum?: number;
  lit?: true;
  spell?: DefinitionId;
  spell_level?: number;
}

export interface Sheet extends EntitySummary {
  species?: DefinitionId;
  background?: DefinitionId;
  alignment?: string;
  creature_type: DefinitionId;
  level: number;
  proficiency_bonus: number;
  xp: number;
  /** Characters only; beyond level 20 a bonus feat is due. */
  xp_for_next_level?: number;
  money_cp: number;
  inspired: boolean;
  exhaustion?: number;
  classes: Array<{
    class: DefinitionId; subclass?: DefinitionId; level: number; hit_die: number; hit_dice_left: number;
  }>;
  ac_terms: Array<{ from: string; value: number }>;
  abilities: Record<string, {
    score: number; modifier: number; save: number; save_advantage?: 1 | -1; save_dice?: BonusDie[];
  }>;
  skills: Record<string, {
    bonus: number; advantage?: 1 | -1; dice?: BonusDie[]; proficient?: true; expertise?: true;
  }>;
  initiative: { bonus: number; advantage?: 1 | -1; dice?: BonusDie[] };
  passive_perception: number;
  speeds: { walk: number; climb?: number; swim?: number; fly?: number; burrow?: number };
  senses: {
    darkvision?: number; blindsight?: number; tremorsense?: number; truesight?: number; telepathy?: number;
  };
  languages?: DefinitionId[];
  resistances?: DefinitionId[];
  immunities?: DefinitionId[];
  vulnerabilities?: DefinitionId[];
  condition_immunities?: DefinitionId[];
  resources: Array<{ resource: DefinitionId; left: number; maximum: number }>;
  spell_slots?: Array<{ level: number; left: number; maximum: number }>;
  pact_slots?: { level: number; left: number; maximum: number };
  spell_dc?: number;
  spell_attack?: number;
  spells: Array<{
    spell: DefinitionId; class?: DefinitionId; level: number; prepared?: true; always?: true; at_will?: true;
    in_spellbook?: true; free_castings?: number; ability?: DefinitionId;
  }>;
  effects: Array<{
    id: EffectId; effect: DefinitionId; name: string; origin?: DefinitionId; source?: EntityId; stacks?: number;
    seconds_left?: number;
    /** Another casting of the same spell is more potent or more recent; this one waits. */
    outdone?: true;
  }>;
  items: ItemSummary[];
  carried_lb: number;
  capacity_lb: number;
}

export interface SheetResponse extends QueryResponse {
  sheet: Sheet;
}

export interface TargetSpec {
  target: 'none' | 'self' | 'creature' | 'object' | 'creature_or_object' | 'point' | 'area' | 'corpse' | 'item'
    | 'cells';
  who?: 'ally' | 'enemy' | 'other' | 'willing' | 'chosen';
  any_number?: true;
  count?: number;
  /** Nobody at all will do, too. */
  optional?: true;
  /** A point in space will do as well as a creature: give `at` instead of `target`. */
  or_point?: true;
  seen?: true;
  unlimited_range?: true;
  range?: number;
  long_range?: number;
  area?: string;
  size?: number;
  width?: number;
  from_self?: true;
  /** It needs a creature or object, and none around qualifies at the moment. */
  no_target?: true;
}

export interface AvailableAction extends TargetSpec {
  action: DefinitionId;
  name: string;
  cost: string;
  /** Happens in answer to something; the engine asks when the time has come. */
  triggered?: true;
  item?: ItemId;
  object?: EntityId;
  available: boolean;
  /** Why it isn't available. */
  reason?: string;
  uses_left?: number;
  uses_maximum?: number;
  /** Seconds until it can be used again. */
  ready_in?: number;
}

export interface AvailableSpell extends TargetSpec {
  spell: DefinitionId;
  name: string;
  level: number;
  cost: string;
  triggered?: true;
  ritual?: true;
  concentration?: true;
  available: boolean;
}

export interface ActionsResponse extends QueryResponse {
  actions: AvailableAction[];
  item_spells: Array<{
    item: ItemId; spell: DefinitionId; level: number; level_maximum?: number; charges?: number; uses_left?: number;
  }>;
  spells: AvailableSpell[];
  economy: {
    my_turn: boolean; action: boolean; bonus_action: boolean; reaction: boolean; attacks_left: number;
    movement_left: number; legendary_actions?: number;
  };
}

export interface AttacksResponse extends QueryResponse {
  attacks: Array<{
    item?: ItemId; weapon: DefinitionId; wielded?: boolean; bonus: number; dice?: number; sides?: number;
    flat: number; damage_type?: DefinitionId; reach: number; range?: number; long_range?: number;
    /** The range is that of throwing it. */
    thrown?: true;
  }>;
}

export interface PathResponse extends QueryResponse {
  found: boolean;
  /** How the creature gets there; to be handed on when the path is given to `move`. */
  mode: 'walk' | 'climb' | 'swim' | 'fly' | 'burrow';
  cost: number;
  movement_left: number;
  path: Array<[x: number, y: number, z: number]>;
}

/** One entry of the compendium; beyond these its members depend on the kind. */
export interface Definition {
  id: DefinitionId;
  kind?: DefinitionKind;
  name: string;
  text?: string;
  [member: string]: unknown;
}

/** A roll that a command would lead to. */
export interface Chance {
  kind: 'attack' | 'save' | 'check';
  who: EntityId;
  against?: EntityId;
  /** That whoever rolls succeeds. */
  percent: number;
  /** 1 Advantage, -1 Disadvantage. */
  advantage: number;
  bonus: number;
  target_number: number;
  cause?: DefinitionId;
}

export interface PreviewResponse extends CommandResponse {
  chances?: Chance[];
}

export interface QueryResponses {
  answer: CommandResponse;
  cancel: CommandResponse;
  preview: PreviewResponse;
  state: StateResponse;
  map_info: MapInfoResponse;
  sheet: SheetResponse;
  actions: ActionsResponse;
  attacks: AttacksResponse;
  path: PathResponse;
  reachable: QueryResponse & { cells: Array<[x: number, y: number, cost: number]> };
  targets: QueryResponse & { targets: EntityId[] };
  distance: QueryResponse & { feet: number };
  can_see: QueryResponse & { visible: boolean };
  encounter: QueryResponse & {
    xp: number; low: number; moderate: number; high: number;
    difficulty: 'low' | 'moderate' | 'high' | 'beyond_high';
  };
  definition: QueryResponse & Definition;
  definitions: QueryResponse & { total: number; definitions: Definition[] };
  save_game: QueryResponse & { data: string };
  load_game: QueryResponse;
  hash: QueryResponse & { hash: string };
  version: QueryResponse & { version: string };
  schema: QueryResponse & Record<string, unknown>;
}

export type Request = CommandRequest | QueryRequest;
export type ResponseTo<R extends Request> =
  R['op'] extends keyof QueryResponses ? QueryResponses[R['op']] : CommandResponse;

/** One running game. */
export interface Session {
  /**
   * Sends one request and returns the response. Refusals are ordinary responses with a status other than 'ok' and
   * 'pending'; they change nothing.
   */
  call<const R extends Request>(request: R): ResponseTo<R>;
  /** call() for JSON text, for servers and workers that only pass requests on. */
  callText(request: string): string;
  /**
   * What would come of a command if all went well for its actor: its events and the chance of every roll. Nothing
   * happens. Refused commands have no `chances`.
   */
  preview(command: CommandRequest): PreviewResponse;
  /**
   * Like call(), but whatever the engine asks along the way goes to `decide`; undefined takes the command back.
   * All events come back together.
   */
  resolve(
    request: CommandRequest,
    decide: (decision: Decision, events: GameEvent[]) => Answer | undefined | Promise<Answer | undefined>,
  ): Promise<CommandResponse>;
  /** resolve() for decisions that can be made at once. */
  resolveSync(
    request: CommandRequest,
    decide: (decision: Decision, events: GameEvent[]) => Answer | undefined,
  ): CommandResponse;
  /** The whole game as bytes; they load in native builds too. */
  save(): Uint8Array;
  load(bytes: Uint8Array): void;
  /** Fingerprint of the state: equal games have equal hashes. */
  readonly hash: bigint;
  dispose(): void;
}
