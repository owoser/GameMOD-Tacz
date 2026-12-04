import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';
import { BeDDClient, execBeDDAsync } from './bedd-client.mjs';
import { loadBedboo, stripMcFormatting } from './bot-swarm.mjs';

const GAME_VERSION = '1.26.60.05';
const BEDD_VERSION = '0.4.0';
const LOOPBACK = '127.0.0.1';
const JOIN_UNAVAILABLE = 'ClientInstance::update could not be hooked';

async function cli(args, { timeout = 30000 } = {}) {
  try {
    return await execBeDDAsync(args, { json: true, timeout });
  } catch (error) {
    // BeDD CLI results may carry endpoint tokens in stdout. Do not forward stdout,
    // stderr, the original exception, or the response object to Node's reporter.
    const status = Number.isInteger(error?.code) ? ` (exit ${error.code})` : '';
    throw new Error(`BeDD ${args[0]} command failed${status}; inspect the dedicated clone/server logs`);
  }
}

async function poll(probe, { label, timeoutMs, describe = () => '' }) {
  const deadline = performance.now() + timeoutMs;
  do {
    const value = await probe();
    if (value) return value;
    await delay(200);
  } while (performance.now() < deadline);
  const detail = describe();
  throw new Error(`Timed out waiting for ${label}${detail ? ` (${detail})` : ''}`);
}

function validPid(pid) {
  return Number.isSafeInteger(pid) && pid > 0;
}

function isAlive(pid) {
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    if (error?.code === 'ESRCH') return false;
    throw error;
  }
}

function validateEndpoint(entry, pid, kind) {
  if (entry?.pid !== pid || entry.kind !== kind || entry.protocol !== 2 || entry.modVersion !== BEDD_VERSION) {
    throw new Error(`BeDD ${kind} endpoint for PID ${pid} must use ${BEDD_VERSION} / protocol 2`);
  }
  const url = new URL(entry.url);
  if (url.protocol !== 'ws:' || url.hostname !== LOOPBACK || url.pathname !== '/v1' || url.search || url.hash
      || url.username || url.password || !/^[0-9a-f]{64}$/i.test(entry.token ?? '')) {
    throw new Error(`Invalid BeDD loopback endpoint for ${kind} PID ${pid}`);
  }
  return entry;
}

async function connectEndpoint(endpoint) {
  const client = await BeDDClient.connect(endpoint.url, endpoint.token);
  try {
    const pong = await client.ping({ timeoutMs: 3000 });
    assert.equal(pong.protocol, 2, 'BeDD WebSocket protocol');
    assert.equal(pong.pid, endpoint.pid, 'BeDD PID');
    assert.equal(pong.kind, endpoint.kind, 'BeDD process kind');
    return client;
  } catch (err) {
    client.close();
    throw err;
  }
}

async function logStat(logPath) {
  try {
    return await fs.stat(logPath);
  } catch (error) {
    if (error?.code === 'ENOENT') return null;
    throw error;
  }
}

function logTime(line) {
  // LeviLamina file output is in local time, not UTC.
  const stamp = line.match(/\[(\d{4}-\d{2}-\d{2}) (\d{2}:\d{2}:\d{2}\.\d{3}) [A-Z]+\]/);
  return stamp ? Date.parse(`${stamp[1]}T${stamp[2]}`) : NaN;
}

export async function waitForRealClientReady({ logPath, startedAt, beforeLaunch, pid, timeoutMs = 60000 }) {
  let phase = 'no fresh BeDD client log';
  await poll(async () => {
    const current = await logStat(logPath);
    if (!isAlive(pid)) throw new Error(`BeDD client PID ${pid} exited before readiness; inspect ${logPath} (${phase})`);
    if (!current || current.mtimeMs < startedAt
        || (beforeLaunch && current.ino === beforeLaunch.ino && current.mtimeMs === beforeLaunch.mtimeMs
          && current.size === beforeLaunch.size)) return false;
    const lines = (await fs.readFile(logPath, 'utf8')).split(/\r?\n/);
    // Use this exact discovery PID as the start marker, not a previous session's
    // `BeDD enabled` or an appended log event from a different clone/process.
    const discovery = lines.findIndex((line) => line.includes('[BeDD]')
      && line.includes('discovery:') && line.trimEnd().endsWith(`\\${pid}.json`) && logTime(line) >= startedAt);
    if (discovery < 0) return false;
    const run = lines.slice(discovery + 1).filter((line) => line.includes('[BeDD]'));
    if (run.some((line) => line.includes(`join: ${JOIN_UNAVAILABLE}`))) {
      throw new Error(`BeDD ${BEDD_VERSION} join hook unavailable after initialization for PID ${pid}; inspect ${logPath}`);
    }
    phase = 'transport announced; Join hook is not ready';
    if (!run.some((line) => /join: mode (ClientServer|Remote)\s*$/.test(line))) return false;
    phase = 'Join hook initialized; waiting for BeDD enabled';
    return run.some((line) => /\] BeDD enabled\s*$/.test(line));
  }, { label: `BeDD client PID ${pid} readiness in ${logPath}`, timeoutMs, describe: () => phase });
}

export async function launchRealClient({ slot = 1 } = {}) {
  assert.ok(Number.isSafeInteger(slot) && slot >= 1, 'E2E_REAL_CLIENT_SLOT must be a positive integer');
  assert.ok(process.env.BEDD_INSTANCES_DIR, 'Set BEDD_INSTANCES_DIR to the dedicated BeDD E2E clone root');
  const entry = (await cli(['instance', 'list', '--json'])).find(
    (candidate) => candidate.slot === slot && candidate.gameVersion === GAME_VERSION,
  );
  if (!entry?.dir || entry.modVersion !== BEDD_VERSION || !Array.isArray(entry.problems)
      || entry.problems.some((problem) => problem !== 'stale')) {
    throw new Error(`Stage a BeDD ${BEDD_VERSION} client clone for Bedrock ${GAME_VERSION}, slot ${slot}`);
  }
  // BeDD calls a clone stale when its base's metadata changes. Keep the existing
  // pin and validate its installed files rather than refreshing from the base.
  const [root, instanceDir] = await Promise.all([fs.realpath(process.env.BEDD_INSTANCES_DIR), fs.realpath(entry.dir)]);
  const relative = path.relative(root, instanceDir);
  if (!relative || relative.startsWith('..') || path.isAbsolute(relative)) {
    throw new Error('Client instance must be under the dedicated BEDD_INSTANCES_DIR');
  }
  const installed = async (dir, version) => {
    const manifest = JSON.parse(await fs.readFile(path.join(instanceDir, 'mods', dir, 'manifest.json'), 'utf8'));
    assert.equal(manifest.version, version, `${dir} version in the dedicated client clone`);
    if (dir === 'tacz') assert.equal(manifest.platform, 'client', 'TaCZ client module, not BDS module');
  };
  await installed('LeviLamina', '26.60.13');
  await installed('tacz', '1.2.0-beta.1');
  await installed('UtilityRenderDistanceExpansion', '1.1.0');
  const config = JSON.parse(await fs.readFile(path.join(instanceDir, 'mods', 'BeDD', 'config', 'config.json'), 'utf8'));
  assert.ok(['ClientServer', 'Remote'].includes(config.mode), 'Configure the client clone in ClientServer or Remote mode');
  const logPath = path.join(instanceDir, 'logs', 'latest.log');
  const beforeLaunch = await logStat(logPath);
  const startedAt = Date.now();
  const label = `gamemod-real-e2e-${process.pid}`;
  const launched = await cli(['launch', '--dir', instanceDir, '--detach', '--exclusive-signaling', '--lock-timeout', '20s',
    '--label', label, ...(config.manager === false ? ['--no-manager'] : []), '--json']);
  if (!validPid(launched?.pid)) throw new Error('BeDD did not return the newly launched client PID');
  const pid = launched.pid;
  let client;
  async function stop() {
    client?.close();
    if (isAlive(pid)) await cli(['stop', '--pid', String(pid), '--json']);
  }
  try {
    assert.equal(launched.label, label, 'owned BeDD clone launch');
    await waitForRealClientReady({ logPath, startedAt, beforeLaunch, pid });
    const endpoint = validateEndpoint((await cli(['ps', '--json'])).find((p) => p.pid === pid), pid, 'client');
    assert.equal(endpoint.label, label, 'owned BeDD client endpoint');
    client = await connectEndpoint(endpoint);
    return { client, pid, stop };
  } catch (error) {
    try { await stop(); } catch (cleanup) { throw new AggregateError([error, cleanup], 'BeDD client startup and cleanup failed'); }
    throw error;
  }
}

function serverProperties(text) {
  return Object.fromEntries(text.split(/\r?\n/).filter((line) => !/^\s*#/.test(line))
    .map((line) => /^\s*([^=]+?)\s*=\s*(.*?)\s*$/.exec(line)).filter(Boolean).map(([, key, value]) => [key, value]));
}

export async function startRealClientServer(name) {
  assert.match(name, /^[a-zA-Z0-9][a-zA-Z0-9_-]*-e2e$/, 'Use a disposable BeDD server with an -e2e suffix');
  const list = () => cli(['server', 'list', '--json']);
  const server = (await list()).find((entry) => entry.name === name);
  if (!server || server.running || server.loopbackOnly !== true || !server.dir) {
    throw new Error(`Use a stopped, dedicated loopback BeDD server slot (${name}); existing processes will not be touched`);
  }
  const properties = serverProperties(await fs.readFile(path.join(server.dir, 'server.properties'), 'utf8'));
  assert.equal(properties['server-ip'], LOOPBACK, 'Bind the disposable BDS slot to loopback');
  assert.equal(properties['enable-lan-visibility'], 'false', 'Disable LAN advertisement in the disposable BDS slot');
  assert.equal(properties['online-mode'], 'false', 'Offline bots are permitted only in the disposable loopback BDS slot');
  assert.equal(properties['allow-cheats'], 'true', 'Cheats are needed to provision the disposable BDS test range');
  assert.match(properties['server-udp-ports'] ?? '', /^127\.0\.0\.1:\d+-\d+:\d+-\d+$/, 'Use a loopback NetherNet UDP port range');
  // The installed BeDD CLI requires this override for third-party BDS mods.
  // Only pass it after the dedicated slot's loopback properties and module check above.
  const entry = await cli(['server', 'start', name, '--allow-firewall-prompt', '--detach', '--timeout', '120', '--json'],
    { timeout: 130000 });
  if (!validPid(entry?.pid)) throw new Error('BeDD did not return the dedicated server PID');
  let client;
  const pid = entry.pid;
  async function stop() {
    client?.close();
    const current = (await list()).find((candidate) => candidate.name === name);
    if (current?.pid === pid) await cli(['server', 'stop', name, '--json'], { timeout: 45000 });
  }
  try {
    const endpoint = await poll(async () => {
      if (!isAlive(pid)) throw new Error(`BeDD server PID ${pid} exited before discovery`);
      return (await cli(['ps', '--json'])).find((p) => p.pid === pid && p.kind === 'server');
    }, { label: `BeDD server PID ${pid} endpoint`, timeoutMs: 30000 });
    client = await connectEndpoint(validateEndpoint(endpoint, pid, 'server'));
    await client.waitForServerReady();
    assert.ok(Number.isSafeInteger(entry.port) && entry.port > 0, 'BeDD BDS IPv4 port');
    return { client, port: entry.port, serverDir: server.dir, stop };
  } catch (error) {
    try { await stop(); } catch (cleanup) { throw new AggregateError([error, cleanup], 'BeDD server startup and cleanup failed'); }
    throw error;
  }
}

export async function ensureFixtureSurvival(server, target) {
  assert.match(target, /^@a\[name="[\p{L}\p{N} _.-]{1,32}"\]$/u, 'Use one exact test player selector');
  const select = (mode) => `${target.slice(0, -1)},m=${mode}]`;
  for (const mode of ['survival', 'adventure', 'creative', 'spectator']) {
    if (!(await server.command(`testfor ${select(mode)}`)).success) continue;
    if (mode === 'survival') return async () => {};
    const applied = await server.command(`gamemode survival ${select(mode)}`);
    assert.ok(applied.success, 'Set the disposable real-player fixture to survival');
    return async () => {
      const restored = await server.command(`gamemode ${mode} ${select('survival')}`);
      assert.ok(restored.success, 'Restore the disposable real player’s original mode');
    };
  }
  throw new Error('Unable to detect the disposable real-player fixture’s game mode');
}

export async function attachRealClientObserver(pid) {
  // This transport replays and observes the already-joined real client's tap;
  // it does not create another game connection or take over its identity.
  const bot = loadBedboo().createBot({ transport: 'bedd', version: '1.26.60', logErrors: false,
    respawn: false, bedd: { pid } });
  let failure;
  const raw = bot._client;
  bot.on('error', (error) => { failure = error?.code ?? 'bot_error'; });
  const close = () => raw.close(); // bot.quit() would also ask the real client to disconnect.
  try {
    await poll(() => {
      if (failure) throw new Error(`BeDD real client tap failed (${failure})`);
      const replay = raw.bedd?.replayed;
      if (replay?.complete === false) throw new Error('BeDD real client tap replay is incomplete');
      return replay && raw.bedd?.caps.send === 'present';
    }, { label: 'bedboo tap replay and command_request capability', timeoutMs: 15000 });
    return { bot, close };
  } catch (error) {
    close();
    throw error;
  }
}

export async function realClientCommand(observer, command) {
  assert.match(command, /^\/[a-z]/i, 'pass a slash command');
  const output = await observer.bot._bedrock.commands.request(command, { timeout: 8000 });
  const text = (output.output ?? []).map((entry) => typeof entry === 'string' ? entry
    : [entry.message_id, ...(entry.parameters ?? [])].filter(Boolean).join(' ')).join('\n');
  assert.ok(output.success_count > 0, `${command} as the real player: ${stripMcFormatting(text) || 'no output'}`);
}

export async function waitForGameplay(client) {
  return poll(async () => {
    const world = await client.world();
    return world.inLevel && world.player && world.mouseGrabbed && world;
  }, { label: 'real client local player with mouse captured', timeoutMs: 15000 });
}

export async function waitForRealUi(client, predicate, label) {
  let last = 'no screen yet';
  return poll(async () => {
    const ui = await client.ui({ format: 'text' });
    last = typeof ui.screen === 'string' ? ui.screen : 'unknown screen';
    return typeof ui.view === 'string' && predicate(ui.view) && ui;
  }, { label, timeoutMs: 10000, describe: () => `last screen: ${last}` });
}
