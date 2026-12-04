import { execFileSync, execFile } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);

export class BeDDError extends Error {
  constructor(op, response) {
    const code = response?.code ?? 'error';
    const detail = response?.error ?? 'unknown error';
    super(`BeDD op '${op}' failed (${code}): ${detail}`);
    this.name = 'BeDDError';
    this.op = op;
    this.code = code;
    this.response = response;
  }
}

export function resolveBeDDExe() {
  const candidates = [
    process.env.BEDD_EXE,
    process.env.LOCALAPPDATA ? path.join(process.env.LOCALAPPDATA, 'Programs', 'BeDD', 'BeDD.exe') : null,
    'C:\\Users\\WLK-GAMES\\AppData\\Local\\Programs\\BeDD\\BeDD.exe',
  ].filter(Boolean);

  for (const candidate of candidates) {
    if (fs.existsSync(candidate)) {
      return candidate;
    }
  }
  return 'BeDD.exe';
}

export function execBeDD(args, { json = false, timeout = 120000 } = {}) {
  const exe = resolveBeDDExe();
  const stdout = execFileSync(exe, args, {
    encoding: 'utf8',
    timeout,
    windowsHide: true,
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  const trimmed = stdout.trim();
  if (!json) return trimmed;
  if (!trimmed) return null;
  return JSON.parse(trimmed);
}

export async function execBeDDAsync(args, { json = false, timeout = 180000 } = {}) {
  const exe = resolveBeDDExe();
  const { stdout } = await execFileAsync(exe, args, {
    encoding: 'utf8',
    timeout,
    windowsHide: true,
  });
  const trimmed = stdout.trim();
  if (!json) return trimmed;
  if (!trimmed) return null;
  return JSON.parse(trimmed);
}

export function listProcesses({ all = false } = {}) {
  const args = ['ps', '--json'];
  if (all) args.push('--all');
  const list = execBeDD(args, { json: true });
  return Array.isArray(list) ? list : [];
}

export function findProcess(filter = {}) {
  const list = listProcesses();
  return (
    list.find((entry) => {
      if (filter.kind && entry.kind !== filter.kind && entry.target !== filter.kind) return false;
      if (filter.pid != null && Number(entry.pid) !== Number(filter.pid)) return false;
      if (filter.name) {
        const matchName =
          entry.name === filter.name ||
          entry.server === filter.name ||
          entry.instance === filter.name ||
          entry.label === filter.name;
        if (!matchName) return false;
      }
      if (filter.label && entry.label !== filter.label) return false;
      return true;
    }) ?? null
  );
}

export function getServerPath(serverName = 'tacz-e2e') {
  return execBeDD(['server', 'path', serverName]);
}

export function listInstances() {
  const list = execBeDD(['instance', 'list', '--json'], { json: true });
  return Array.isArray(list) ? list : [];
}

export function readServerConsoleLog(serverDir, { tailLines = 200 } = {}) {
  const logPath = path.join(serverDir, 'logs', 'console.log');
  if (!fs.existsSync(logPath)) return '';
  const content = fs.readFileSync(logPath, 'utf8');
  if (!tailLines || tailLines <= 0) return content;
  const lines = content.split(/\r?\n/);
  return lines.slice(-tailLines).join('\n');
}

export class BeDDClient {
  #ws;
  #pending = new Map();
  #nextId = 1;
  #closed = false;
  #eventListeners = new Set();

  constructor(ws, meta = {}) {
    this.#ws = ws;
    this.meta = meta;

    ws.onmessage = (ev) => {
      if (typeof ev.data !== 'string') return;
      let msg;
      try {
        msg = JSON.parse(ev.data);
      } catch {
        return;
      }
      if (msg.id != null && this.#pending.has(msg.id)) {
        const waiter = this.#pending.get(msg.id);
        this.#pending.delete(msg.id);
        clearTimeout(waiter.timer);
        waiter.resolve(msg);
      } else {
        for (const fn of this.#eventListeners) {
          try {
            fn(msg);
          } catch {
            // ignore listener errors
          }
        }
      }
    };

    const failPending = (reason) => {
      this.#closed = true;
      for (const [id, waiter] of this.#pending) {
        clearTimeout(waiter.timer);
        waiter.reject(new Error(`BeDD WebSocket closed while waiting for id=${id}: ${reason}`));
      }
      this.#pending.clear();
    };

    ws.onclose = (ev) => failPending(`code=${ev.code} reason=${ev.reason || 'closed'}`);
    ws.onerror = () => failPending('socket error');
  }

  static async connect(url, token, { timeoutMs = 15000, meta = {} } = {}) {
    const sep = url.includes('?') ? '&' : '?';
    const fullUrl = token ? `${url}${sep}token=${encodeURIComponent(token)}` : url;
    const ws = new WebSocket(fullUrl);
    await new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        try {
          ws.close();
        } catch {
          // ignore
        }
        reject(new Error(`Timed out connecting to BeDD WebSocket at ${url} after ${timeoutMs}ms`));
      }, timeoutMs);
      ws.onopen = () => {
        clearTimeout(timer);
        resolve();
      };
      ws.onerror = (ev) => {
        clearTimeout(timer);
        reject(new Error(`WebSocket connection error to ${url}: ${ev?.message ?? 'failed'}`));
      };
    });
    return new BeDDClient(ws, { url, ...meta });
  }

  static async discover(filter = {}, { timeoutMs = 15000 } = {}) {
    const proc = findProcess(filter);
    if (!proc) {
      throw new Error(`No running BeDD process matched ${JSON.stringify(filter)}`);
    }
    return BeDDClient.connect(proc.url, proc.token, { timeoutMs, meta: proc });
  }

  get closed() {
    return this.#closed;
  }

  onEvent(listener) {
    this.#eventListeners.add(listener);
    return () => this.#eventListeners.delete(listener);
  }

  callRaw(op, fields = {}, { timeoutMs = 30000 } = {}) {
    if (this.#closed) {
      return Promise.reject(new Error(`Cannot send op '${op}': BeDD WebSocket is closed`));
    }
    const id = this.#nextId++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.#pending.delete(id);
        reject(new Error(`BeDD op '${op}' (id=${id}) timed out after ${timeoutMs}ms`));
      }, timeoutMs);
      this.#pending.set(id, { resolve, reject, timer });
      this.#ws.send(JSON.stringify({ id, op, ...fields }));
    });
  }

  async call(op, fields = {}, opts = {}) {
    const resp = await this.callRaw(op, fields, opts);
    if (!resp.ok) {
      throw new BeDDError(op, resp);
    }
    return resp;
  }

  ping(opts) {
    return this.call('ping', {}, opts);
  }

  server(opts) {
    return this.call('server', {}, opts);
  }

  /**
   * Wait until BDS finishes enabling all LeviLamina mods (e.g. tacz) and enters the level loop.
   * BeDD-server exposes WS as soon as BeDD-server enables, so early `server`/`command` calls
   * return `code: "not_in_level"` until remaining mods finish enabling.
   */
  async waitForServerReady({ timeoutMs = 45000, pollMs = 400 } = {}) {
    const deadline = Date.now() + timeoutMs;
    let lastResp = null;
    while (Date.now() < deadline) {
      lastResp = await this.callRaw('server', {}, { timeoutMs: 10000 });
      if (lastResp.ok) {
        return lastResp;
      }
      if (lastResp.code !== 'not_in_level') {
        throw new BeDDError('server', lastResp);
      }
      await new Promise((r) => setTimeout(r, pollMs));
    }
    throw new Error(
      `Timed out after ${timeoutMs}ms waiting for BeDD server level readiness (last response: ${JSON.stringify(lastResp)})`
    );
  }

  async command(command, { timeoutMs = 15000 } = {}) {
    const resp = await this.call('command', { command, timeoutMs }, { timeoutMs: timeoutMs + 5000 });
    return {
      ...resp,
      output: Array.isArray(resp.output) ? resp.output : [],
      text: Array.isArray(resp.output) ? resp.output.join('\n') : '',
    };
  }

  timescale(scale, { paused, timeoutMs } = {}) {
    const fields = {};
    if (scale !== undefined) fields.scale = scale;
    if (paused !== undefined) fields.paused = paused;
    if (timeoutMs !== undefined) fields.timeoutMs = timeoutMs;
    return this.call('timescale', fields);
  }

  // ---- Client-side operations (kind === 'client') ----

  state(opts) {
    return this.call('state', {}, opts);
  }

  world(opts) {
    return this.call('world', {}, opts);
  }

  join({ host = '127.0.0.1', port, wait = true, timeoutMs = 60000 } = {}) {
    return this.call('join', { host, port, wait, timeoutMs }, { timeoutMs: timeoutMs + 10000 });
  }

  ui(fields = {}, opts = {}) {
    return this.call('ui', fields, opts);
  }

  look(fields = {}, opts = {}) {
    return this.call('look', fields, opts);
  }

  input(fields = {}, opts = {}) {
    return this.call('input', fields, opts);
  }

  slot(index, opts = {}) {
    return this.call('slot', { slot: index }, opts);
  }

  action(fields = {}, opts = {}) {
    return this.call('action', fields, opts);
  }

  button(fields = {}, opts = {}) {
    return this.call('button', fields, opts);
  }

  tap(fields = {}, opts = {}) {
    return this.call('tap', fields, opts);
  }

  send(text, opts = {}) {
    return this.call('send', { text }, opts);
  }

  async screenshot({ format = 'png', quality, maxWidth, region, saveTo } = {}) {
    const fields = { format };
    if (quality !== undefined) fields.quality = quality;
    if (maxWidth !== undefined) fields.maxWidth = maxWidth;
    if (region !== undefined) fields.region = region;
    const resp = await this.call('screenshot', fields, { timeoutMs: 30000 });
    if (saveTo && resp.data) {
      fs.mkdirSync(path.dirname(saveTo), { recursive: true });
      fs.writeFileSync(saveTo, Buffer.from(resp.data, 'base64'));
    }
    return resp;
  }

  close() {
    this.#closed = true;
    try {
      this.#ws.close();
    } catch {
      // ignore
    }
  }
}

export async function startServer(
  serverName = 'tacz-e2e',
  { allowFirewallPrompt = true, readyTimeoutMs = 45000 } = {}
) {
  const args = ['server', 'start', serverName];
  if (allowFirewallPrompt) args.push('--allow-firewall-prompt');
  args.push('--json');

  const info = await execBeDDAsync(args, { json: true, timeout: 120000 });
  const client = await BeDDClient.connect(info.url, info.token, { meta: info });
  try {
    const ready = await client.waitForServerReady({ timeoutMs: readyTimeoutMs });
    return {
      info,
      ready,
      client,
      async stop() {
        client.close();
        stopServer(serverName);
      },
    };
  } catch (err) {
    client.close();
    try {
      stopServer(serverName);
    } catch {
      // ignore cleanup error
    }
    throw err;
  }
}

export function stopServer(serverName = 'tacz-e2e') {
  try {
    execBeDD(['server', 'stop', serverName], { timeout: 60000 });
  } catch {
    // ignore if already stopped
  }
}

export async function launchClient({
  instance = null,
  slot = 1,
  label = 'tacz-e2e',
  exclusiveSignaling = true,
  noManager = true,
  extraArgs = [],
} = {}) {
  const args = ['launch'];
  if (instance) {
    args.push(instance);
  } else {
    args.push('--slot', String(slot));
  }
  if (label) args.push('--label', label);
  if (exclusiveSignaling) args.push('--exclusive-signaling');
  if (noManager) args.push('--no-manager');
  args.push(...extraArgs, '--json');

  const info = await execBeDDAsync(args, { json: true, timeout: 180000 });
  const client = await BeDDClient.connect(info.url, info.token, { meta: info });
  return {
    info,
    client,
    async stop() {
      client.close();
      stopClient(info.pid);
    },
  };
}

export function stopClient(pid) {
  if (pid == null) return;
  try {
    execBeDD(['stop', '--pid', String(pid)], { timeout: 30000 });
  } catch {
    // ignore if already stopped
  }
}

export async function collectDiagnostics({ serverDir, clientClient, outDir, tag = 'failure' } = {}) {
  if (!outDir) return null;
  fs.mkdirSync(outDir, { recursive: true });
  const stamp = new Date().toISOString().replace(/[:.]/g, '-');
  const prefix = path.join(outDir, `${tag}-${stamp}`);
  const saved = {};

  if (serverDir) {
    const consoleLog = readServerConsoleLog(serverDir, { tailLines: 300 });
    if (consoleLog) {
      const p = `${prefix}-server.log`;
      fs.writeFileSync(p, consoleLog, 'utf8');
      saved.serverLog = p;
    }
  }
  if (clientClient && !clientClient.closed) {
    try {
      const ui = await clientClient.ui({ format: 'text' });
      const p = `${prefix}-ui.txt`;
      fs.writeFileSync(p, typeof ui.view === 'string' ? ui.view : JSON.stringify(ui, null, 2), 'utf8');
      saved.uiTree = p;
    } catch {
      // ignore
    }
  }
  return saved;
}
