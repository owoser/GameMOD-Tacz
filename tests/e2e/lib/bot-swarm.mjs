import fs from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import { attachLeviLaminaPacketSupport } from './ll-custom-packets.mjs';

const require = createRequire(import.meta.url);

let cachedBedboo = null;

export function stripMcFormatting(text) {
  if (typeof text !== 'string') return '';
  return text.replace(/§[0-9a-fk-or]/gi, '');
}

export function resolveBedbooPath() {
  const candidates = [];

  if (process.env.BEDBOO_ENTRY) {
    candidates.push(process.env.BEDBOO_ENTRY);
  }
  if (process.env.BEDBOO_DIR) {
    candidates.push(path.join(process.env.BEDBOO_DIR, 'packages', 'bedboo', 'index.js'));
    candidates.push(path.join(process.env.BEDBOO_DIR, 'index.js'));
  }

  try {
    candidates.push(require.resolve('bedboo'));
  } catch {
    // not installed directly in local node_modules
  }

  if (process.env.LOCALAPPDATA) {
    candidates.push(path.join(process.env.LOCALAPPDATA, 'BeDD', 'tools', 'bedboo', 'packages', 'bedboo', 'index.js'));
  }
  candidates.push('C:\\Users\\WLK-GAMES\\AppData\\Local\\BeDD\\tools\\bedboo\\packages\\bedboo\\index.js');

  for (const candidate of candidates) {
    if (candidate && fs.existsSync(candidate)) {
      return candidate;
    }
  }
  return null;
}

export function isBedbooAvailable() {
  return resolveBedbooPath() !== null;
}

export function loadBedboo() {
  if (cachedBedboo) return cachedBedboo;
  const entry = resolveBedbooPath();
  if (!entry) {
    throw new Error(
      'bedboo is not installed. Run "npm run setup:bedboo" inside tests/e2e (or set BEDBOO_DIR to a LiteLDev/bedboo clone).'
    );
  }
  cachedBedboo = require(entry);
  return cachedBedboo;
}

export class BotHandle {
  constructor(username, bot, packetSupport) {
    this.username = username;
    this.bot = bot;
    this.messages = [];
    this.titles = [];
    this.actionBars = [];
    this.forms = [];
    this.containers = [];
    this.llPackets = [];
    this.llPacketOffset = 0; // Next absolute packet index, including entries evicted from the bounded history.
    this.kickedReason = null;
    this.errors = [];
    this.ended = false;

    this.#waiters = [];

    // Attach LeviLamina custom packet (ID 201) support before login handshake completes
    if (bot._client) {
      attachLeviLaminaPacketSupport(bot._client, {
        ...packetSupport,
        onPacket: (pkt) => {
          pkt.offset = this.llPacketOffset++;
          this.llPackets.push(pkt);
          if (this.llPackets.length > 2000) this.llPackets.shift();
          this.#notify('llPacket', pkt);
        },
      });
    }

    bot.on('messagestr', (str, position) => {
      const entry = {
        raw: str,
        plain: stripMcFormatting(str),
        position,
        at: Date.now(),
      };
      this.messages.push(entry);
      this.#notify('message', entry);
    });

    bot.on('actionBar', (jsonMsg) => {
      const raw = jsonMsg?.toString?.() ?? String(jsonMsg ?? '');
      const entry = { raw, plain: stripMcFormatting(raw), at: Date.now() };
      this.actionBars.push(entry);
      this.#notify('actionBar', entry);
    });

    bot.on('title', (text, type) => {
      const raw = typeof text === 'string' ? text : text?.toString?.() ?? '';
      const entry = { raw, plain: stripMcFormatting(raw), type, at: Date.now() };
      this.titles.push(entry);
      this.#notify('title', entry);
    });

    bot.on('kicked', (reason) => {
      this.kickedReason = reason;
    });

    bot.on('error', (err) => {
      this.errors.push(err);
    });

    bot.on('end', () => {
      this.ended = true;
    });

    // Raw bedrock-protocol listeners for forms and virtual containers (HologramLib)
    const client = bot._client;
    if (client && typeof client.on === 'function') {
      client.on('modal_form_request', (packet) => {
        let parsed = null;
        try {
          parsed = typeof packet.data === 'string' ? JSON.parse(packet.data) : packet.data;
        } catch {
          parsed = packet.data;
        }
        const entry = {
          formId: packet.form_id,
          raw: packet.data,
          data: parsed,
          at: Date.now(),
        };
        this.forms.push(entry);
        this.#notify('form', entry);
      });

      client.on('container_open', (packet) => {
        const entry = { ...packet, at: Date.now() };
        this.containers.push(entry);
        this.#notify('container_open', entry);
      });
    }
  }

  #waiters;

  #notify(kind, payload) {
    for (let i = this.#waiters.length - 1; i >= 0; i--) {
      const w = this.#waiters[i];
      if (w.kind !== kind) continue;
      try {
        if (!w.predicate(payload)) continue;
        w.resolve(payload);
      } catch (error) {
        w.reject(error);
      }
      clearTimeout(w.timer);
      this.#waiters.splice(i, 1);
    }
  }

  #waitFor(kind, predicate, { timeoutMs = 15000, label = kind, existing = [] } = {}) {
    for (const item of existing) {
      if (predicate(item)) return Promise.resolve(item);
    }
    return new Promise((resolve, reject) => {
      const waiter = {
        kind,
        predicate,
        resolve,
        reject,
        timer: setTimeout(() => {
          const idx = this.#waiters.indexOf(waiter);
          if (idx >= 0) this.#waiters.splice(idx, 1);
          reject(new Error(`[${this.username}] Timed out after ${timeoutMs}ms waiting for ${label}`));
        }, timeoutMs),
      };
      this.#waiters.push(waiter);
    });
  }

  get position() {
    return this.bot.entity?.position ?? null;
  }

  get dimension() {
    return this.bot.game?.dimension ?? null;
  }

  get health() {
    return this.bot.health;
  }

  get inventoryItems() {
    return this.bot.inventory?.items?.() ?? [];
  }

  clearMessages() {
    this.messages.length = 0;
  }

  clearForms() {
    this.forms.length = 0;
  }

  clearContainers() {
    this.containers.length = 0;
  }

  chat(text) {
    this.bot.chat(text);
  }

  /**
   * Execute a slash command as this bot and await BDS command_output when available.
   */
  async command(cmd, { timeoutMs = 10000 } = {}) {
    const normalized = cmd.startsWith('/') ? cmd : `/${cmd}`;
    if (this.bot._bedrock?.commands?.request) {
      const res = await this.bot._bedrock.commands.request(normalized, { timeout: timeoutMs });
      const lines = (res?.output ?? []).map((o) => {
        if (typeof o === 'string') return o;
        const params = Array.isArray(o?.parameters) ? o.parameters : [];
        return params.length ? `${o.message_id ?? ''} ${params.join(' ')}`.trim() : String(o?.message_id ?? '');
      });
      return {
        raw: res,
        successCount: res?.success_count ?? 0,
        success: (res?.success_count ?? 0) > 0,
        lines,
        text: lines.join('\n'),
      };
    }
    this.bot.chat(normalized);
    return { raw: null, successCount: 1, success: true, lines: [], text: '' };
  }

  waitForMessage(pattern, { timeoutMs = 15000, since = 0 } = {}) {
    const matcher =
      typeof pattern === 'function'
        ? pattern
        : pattern instanceof RegExp
          ? (m) => pattern.test(m.plain) || pattern.test(m.raw)
          : (m) => m.plain.includes(pattern) || m.raw.includes(pattern);
    const existing = this.messages.filter((m) => m.at >= since);
    return this.#waitFor('message', (m) => m.at >= since && matcher(m), {
      timeoutMs,
      label: `message(${String(pattern)})`,
      existing,
    });
  }

  waitForLlPacket(predicate, { timeoutMs = 12000, label = 'LeviLamina custom packet' } = {}) {
    return this.#waitFor('llPacket', predicate, { timeoutMs, label, existing: this.llPackets });
  }

  waitForForm({ timeoutMs = 10000, since = 0, predicate = () => true } = {}) {
    const existing = this.forms.filter((f) => f.at >= since);
    return this.#waitFor('form', (f) => f.at >= since && predicate(f), {
      timeoutMs,
      label: 'modal_form_request',
      existing,
    });
  }

  respondForm(formId, data) {
    const client = this.bot._client;
    if (!client) throw new Error(`[${this.username}] Raw client unavailable for form response`);
    const hasData = data !== null && data !== undefined;
    client.write('modal_form_response', {
      form_id: formId,
      has_response_data: hasData,
      data: hasData ? (typeof data === 'string' ? data : JSON.stringify(data)) : undefined,
      has_cancel_reason: !hasData,
      cancel_reason: !hasData ? 'closed' : undefined, // Bedrock 1.26.60 wire enum (0).
    });
  }

  waitForContainerOpen({ timeoutMs = 10000, since = 0 } = {}) {
    const existing = this.containers.filter((c) => c.at >= since);
    return this.#waitFor('container_open', (c) => c.at >= since, {
      timeoutMs,
      label: 'container_open',
      existing,
    });
  }

  async waitForPosition(predicate, { timeoutMs = 15000, pollMs = 200, label = 'position' } = {}) {
    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
      const pos = this.position;
      if (pos && predicate(pos)) return pos;
      await new Promise((r) => setTimeout(r, pollMs));
    }
    throw new Error(
      `[${this.username}] Timed out after ${timeoutMs}ms waiting for ${label} (last pos=${JSON.stringify(this.position)})`
    );
  }

  async quit() {
    if (this.ended) return;
    await new Promise((resolve) => {
      const timer = setTimeout(resolve, 2500);
      this.bot.once('end', () => {
        clearTimeout(timer);
        resolve();
      });
      try {
        this.bot.quit();
      } catch {
        clearTimeout(timer);
        resolve();
      }
    });
    this.ended = true;
  }
}

export class BotSwarm {
  #bots = new Map();

  constructor({
    host = '127.0.0.1',
    port = 19140,
    version = process.env.E2E_MC_VERSION ?? '1.26.60',
    transport = process.env.E2E_TRANSPORT ?? 'nethernet',
    auth = 'offline',
    nethernet = { signalling: 'http' },
  } = {}) {
    this.defaults = { host, port, version, transport, auth, nethernet };
  }

  async spawn(username, overrides = {}) {
    const bedboo = loadBedboo();
    const { spawnTimeoutMs = 30000, packets, ...rest } = overrides;

    const botOpts = {
      ...this.defaults,
      ...rest,
      username,
    };
    if (botOpts.transport !== 'nethernet') {
      delete botOpts.nethernet;
    }

    const bot = bedboo.createBot(botOpts);
    const handle = new BotHandle(username, bot, { packets });

    try { await new Promise((resolve, reject) => {
      let settled = false;
      const done = (fn, val) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        bot.off('spawn', onSpawn);
        bot.off('kicked', onKicked);
        bot.off('error', onError);
        bot.off('end', onEnd);
        fn(val);
      };
      const onSpawn = () => done(resolve);
      const onKicked = (reason) => done(reject, new Error(`[${username}] Kicked before spawn: ${JSON.stringify(reason)}`));
      const onError = (err) => done(reject, new Error(`[${username}] Error before spawn: ${err?.message ?? err}`));
      const onEnd = (reason) => done(reject, new Error(`[${username}] Disconnected before spawn: ${reason ?? 'end'}`));

      const timer = setTimeout(() => {
        try {
          bot.quit();
        } catch {
          // ignore
        }
        done(reject, new Error(`[${username}] Timed out after ${spawnTimeoutMs}ms waiting for spawn`));
      }, spawnTimeoutMs);

      bot.once('spawn', onSpawn);
      bot.once('kicked', onKicked);
      bot.once('error', onError);
      bot.once('end', onEnd);
    }); } catch (error) {
      await handle.quit();
      throw error;
    }

    this.#bots.set(username, handle);
    return handle;
  }

  async spawnMany(usernames, { staggerMs = 300, ...overrides } = {}) {
    const handles = [];
    for (let i = 0; i < usernames.length; i++) {
      if (i > 0 && staggerMs > 0) {
        await new Promise((r) => setTimeout(r, staggerMs));
      }
      handles.push(await this.spawn(usernames[i], overrides));
    }
    return handles;
  }

  get(username) {
    return this.#bots.get(username) ?? null;
  }

  all() {
    return [...this.#bots.values()];
  }

  names() {
    return [...this.#bots.keys()];
  }

  async disconnect(username) {
    const handle = this.#bots.get(username);
    if (!handle) return;
    this.#bots.delete(username);
    await handle.quit();
  }

  async quitAll() {
    const list = [...this.#bots.values()];
    this.#bots.clear();
    await Promise.allSettled(list.map((h) => h.quit()));
  }
}
