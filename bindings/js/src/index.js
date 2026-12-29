// dnd5e-engine: a thin layer between JavaScript and the WebAssembly module. It moves text and bytes across the
// border and does nothing else; every rule lives in the engine. Works in browsers, workers, Node, Deno and Bun.

const encoder = new TextEncoder();
const decoder = new TextDecoder();

const OK = 0;
const SCRIPT_ERROR = -8;

/** Something is wrong with a content pack; `diagnostics` tells where. */
export class ContentError extends Error {
  constructor(diagnostics) {
    const errors = diagnostics.filter((d) => !d.warning);
    const lines = errors.slice(0, 20).map((d) => `${d.file}:${d.line}:${d.column}: ${d.message}`);
    super(`the content has ${errors.length} error(s)\n${lines.join('\n')}`);
    this.name = 'ContentError';
    this.diagnostics = diagnostics;
  }
}

async function compile(source) {
  source = await source;
  if (source instanceof WebAssembly.Module) return source;
  if (typeof Response !== 'undefined' && source instanceof Response) {
    if (!source.ok) throw new Error(`cannot load ${source.url}: HTTP ${source.status}`);
    return WebAssembly.compile(await source.arrayBuffer());
  }
  if (source instanceof ArrayBuffer || ArrayBuffer.isView(source)) return WebAssembly.compile(source);
  const url = new URL(source, import.meta.url);
  if (url.protocol === 'file:') {
    const { readFile } = await import('node:fs/promises');
    return WebAssembly.compile(await readFile(url));
  }
  return compile(fetch(url));
}

const nameAndText = (packs) =>
  Array.isArray(packs) ? packs.map((p) => [p.name, p.text]) : Object.entries(packs ?? {});

/** A compiled rule set. Any number of sessions may play by it. */
export class Engine {
  #x; // exports of the module
  #content = 0;
  #functions = [];
  #failure = null; // thrown by a host function during the current call

  /**
   * @param {object} [options]
   * @param options.wasm where the module comes from; by default dnd5e.wasm next to this package
   * @param options.srd  false leaves out the bundled SRD 5.2.1 content
   * @param options.rules 'bg3_house' adds the bundled house rules for games that play like a computer role-playing game
   * @param options.packs more content, as { name: text } or [{ name, text }]; later packs may patch earlier ones
   * @param options.functions functions callable from scripts: { name: { signature: 'a:int -> int', call } }
   */
  static async create({ wasm = '../dnd5e.wasm', srd = true, rules = 'srd', packs, functions } = {}) {
    if (rules !== 'srd' && rules !== 'bg3_house') throw new TypeError(`there are no rules called '${rules}'`);
    const engine = new Engine();
    const instance = await WebAssembly.instantiate(await compile(wasm), {
      dnd5e: { host_call: (...args) => engine.#hostCall(...args) },
    });
    engine.#x = instance.exports;
    engine.#link(srd, rules, nameAndText(packs), Object.entries(functions ?? {}));
    return engine;
  }

  #link(srd, rules, packs, functions) {
    const x = this.#x;
    this.#content = x.content_create();
    const texts = []; // must stay in place until everything is linked
    const check = (status) => {
      if (status !== OK && this.diagnostics.every((d) => d.warning))
        throw new Error(`the engine refused the content: ${this.#text(x.dnd_status_name(status))}`);
    };
    try {
      if (srd) check(x.dnd_content_add_srd(this.#content));
      if (rules === 'bg3_house') check(x.dnd_content_add_bg3_house(this.#content));
      functions.forEach(([name, { signature, call }], id) => {
        this.#functions[id] = call;
        const args = [this.#put(encoder.encode(`${name}\0`)), this.#put(encoder.encode(`${signature}\0`))];
        texts.push(...args);
        check(x.content_add_function(this.#content, args[0].at, args[1].at, id));
      });
      for (const [name, text] of packs) {
        const bytes = [this.#put(encoder.encode(`${name}\0`)), this.#put(encoder.encode(text))];
        texts.push(...bytes);
        check(x.dnd_content_add(this.#content, bytes[0].at, bytes[1].at, bytes[1].size));
      }
      check(x.dnd_content_link(this.#content));
    } finally {
      for (const t of texts) x.free(t.at, t.size);
    }
    if (this.diagnostics.some((d) => !d.warning)) throw new ContentError(this.diagnostics);
  }

  /** What the compiler said about the content; after a successful start only warnings. */
  get diagnostics() {
    return JSON.parse(this.#text(this.#x.content_diagnostics(this.#content)));
  }

  /** Starts a game. Equal seeds and equal commands give equal games, here and in native builds. */
  createSession({ seed = Math.floor(Math.random() * Number.MAX_SAFE_INTEGER) } = {}) {
    const at = this.#x.session_create(this.#content, BigInt.asIntN(64, BigInt(seed)));
    if (at === 0) throw new Error('out of memory');
    return new Session({
      call: (text) => {
        const request = this.#put(encoder.encode(text));
        this.#failure = null;
        const response = this.#text(this.#x.dnd_call(at, request.at, request.size));
        this.#x.free(request.at, request.size);
        if (this.#failure !== null) throw this.#failure;
        return response;
      },
      hash: () => BigInt.asUintN(64, this.#x.dnd_state_hash(at)),
      save: () => {
        const size = this.#put(new Uint8Array(4));
        const read = () => new DataView(this.#x.memory.buffer).getUint32(size.at, true);
        this.#x.dnd_save(at, 0, 0, size.at);
        const buffer = this.#put(new Uint8Array(read()));
        const status = this.#x.dnd_save(at, buffer.at, buffer.size, size.at);
        const bytes = new Uint8Array(this.#x.memory.buffer).slice(buffer.at, buffer.at + read());
        this.#x.free(buffer.at, buffer.size);
        this.#x.free(size.at, size.size);
        this.#expect(status, 'cannot save the game');
        return bytes;
      },
      load: (bytes) => {
        const data = this.#put(bytes);
        const status = this.#x.dnd_load(at, data.at, data.size);
        this.#x.free(data.at, data.size);
        this.#expect(status, 'cannot load the game');
      },
      dispose: () => this.#x.dnd_session_destroy(at),
    });
  }

  /** Frees the content. Dispose of the sessions first. */
  dispose() {
    if (this.#content !== 0) this.#x.dnd_content_destroy(this.#content);
    this.#content = 0;
  }

  [Symbol.dispose ?? Symbol.for('Symbol.dispose')]() {
    this.dispose();
  }

  #expect(status, message) {
    if (status !== OK) throw new Error(`${message}: ${this.#text(this.#x.dnd_status_name(status))}`);
  }

  #put(bytes) {
    const size = Math.max(bytes.length, 1);
    const at = this.#x.alloc(size);
    if (at === 0) throw new Error('out of memory');
    new Uint8Array(this.#x.memory.buffer).set(bytes, at); // the buffer may have moved: always look it up anew
    return { at, size };
  }

  #text(at) {
    const memory = new Uint8Array(this.#x.memory.buffer);
    return decoder.decode(memory.subarray(at, memory.indexOf(0, at)));
  }

  #hostCall(id, args, count, result) {
    const memory = () => new DataView(this.#x.memory.buffer);
    try {
      const values = Array.from({ length: count }, (_, i) => Number(memory().getBigInt64(args + 8 * i, true)));
      const value = this.#functions[id](...values);
      memory().setBigInt64(result, BigInt(value ?? 0), true);
      return OK;
    } catch (error) {
      this.#failure = error;
      return SCRIPT_ERROR;
    }
  }
}

/** One running game. */
class Session {
  #native;

  constructor(native) {
    this.#native = native;
  }

  /**
   * Sends one request, such as { op: 'attack', actor: 1, target: 2 }, and returns the response.
   * Refusals are ordinary responses with a status other than 'ok' and 'pending'; they change nothing.
   */
  call(request) {
    return JSON.parse(this.#native.call(JSON.stringify(request)));
  }

  /** call() for JSON text, for servers and workers that only pass requests on. */
  callText(request) {
    return this.#native.call(request);
  }

  /**
   * What would come of a command if all went well for its actor: its events and the chance of every roll. Nothing
   * happens. For the pointer that hovers over an enemy.
   */
  preview(command) {
    return this.call({ op: 'preview', command });
  }

  /** Like call(), but whatever the engine asks along the way goes to `decide`, and all events come back together. */
  async resolve(request, decide) {
    let response = this.call(request);
    const events = [...(response.events ?? [])];
    while (response.status === 'pending') {
      const value = await decide(response.decision, events);
      response = value === undefined ? this.call({ op: 'cancel' }) : this.#answer(value);
      events.push(...response.events);
    }
    return { ...response, events };
  }

  /** resolve() for decisions that can be made at once. */
  resolveSync(request, decide) {
    let response = this.call(request);
    const events = [...(response.events ?? [])];
    while (response.status === 'pending') {
      const value = decide(response.decision, events);
      response = value === undefined ? this.call({ op: 'cancel' }) : this.#answer(value);
      events.push(...response.events);
    }
    return { ...response, events };
  }

  #answer(value) {
    const response = this.call({ op: 'answer', value });
    if (response.status !== 'pending' && response.error?.reason === 'invalid_answer')
      throw new RangeError(`not a possible answer: ${JSON.stringify(value)}`);
    return response;
  }

  /** The whole game as bytes; they load in native builds too. */
  save() {
    return this.#native.save();
  }

  load(bytes) {
    this.#native.load(bytes);
  }

  /** Fingerprint of the state: equal games have equal hashes. */
  get hash() {
    return this.#native.hash();
  }

  dispose() {
    this.#native?.dispose();
    this.#native = null;
  }

  [Symbol.dispose ?? Symbol.for('Symbol.dispose')]() {
    this.dispose();
  }
}
