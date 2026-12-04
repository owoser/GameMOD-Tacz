import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  getServerPath,
  listInstances,
  startServer,
  stopServer,
  collectDiagnostics,
} from './bedd-client.mjs';
import { BotSwarm, isBedbooAvailable, stripMcFormatting } from './bot-swarm.mjs';

const __dirname = path.dirname(fileURLToPath(import.meta.url));

export const E2E_ROOT = path.resolve(__dirname, '..');
export const OUT_DIR = path.join(E2E_ROOT, 'out');
export const SERVER_NAME = process.env.E2E_SERVER_NAME ?? 'tacz-e2e';
export const MOD_NAME = 'GameMOD-Tacz';
export const REQUIRE_GAME_MOD = process.env.E2E_REQUIRE_MOD === '1';
export const ENABLE_REAL_CLIENT = process.env.E2E_REAL_CLIENT === '1';

export { stripMcFormatting, isBedbooAvailable, collectDiagnostics };

export function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

export async function waitUntil(fn, { timeoutMs = 15000, intervalMs = 250, label = 'condition' } = {}) {
  const deadline = Date.now() + timeoutMs;
  let lastError = null;
  while (Date.now() < deadline) {
    try {
      const value = await fn();
      if (value) return value;
    } catch (err) {
      lastError = err;
    }
    await sleep(intervalMs);
  }
  const suffix = lastError ? ` (last error: ${lastError.message})` : '';
  throw new Error(`Timed out after ${timeoutMs}ms waiting for ${label}${suffix}`);
}

export function getModPaths(serverDir) {
  const modDir = path.join(serverDir, 'mods', MOD_NAME);
  const pluginDataDir = modDir; // LeviLamina NativeMod::getDataDir/getConfigDir are relative to the mod root.
  return {
    modDir,
    dllPath: path.join(modDir, `${MOD_NAME}.dll`),
    manifestPath: path.join(modDir, 'manifest.json'),
    pluginDataDir,
    roomsDir: path.join(pluginDataDir, 'data', 'rooms'),
    armoryPath: path.join(pluginDataDir, 'data', 'armory.json'),
    kitsPath: path.join(pluginDataDir, 'data', 'kits.json'),
    configPath: path.join(pluginDataDir, 'config', 'config.json'),
  };
}

export function isGameModDeployed(serverDir) {
  const { dllPath, manifestPath } = getModPaths(serverDir);
  return fs.existsSync(dllPath) && fs.existsSync(manifestPath);
}

export function parseLoadedMods(llListOutput) {
  const text = stripMcFormatting(llListOutput);
  const match = text.match(/There are \d+ mods?:\s*(.+)$/im);
  if (!match) return [];
  return match[1]
    .split(',')
    .map((s) => s.trim())
    .filter(Boolean);
}

export async function startE2EServer({ serverName = SERVER_NAME } = {}) {
  // Ensure clean start in case a previous run exited abnormally
  stopServer(serverName);

  const serverDir = getServerPath(serverName);
  const session = await startServer(serverName, { allowFirewallPrompt: true });
  const llRes = await session.client.command('ll list');
  const mods = parseLoadedMods(llRes.text);
  const hasGameMod = mods.some((m) => m.toLowerCase() === MOD_NAME.toLowerCase());
  const hasTacz = mods.some((m) => m.toLowerCase() === 'tacz');
  const hasHologramLib = mods.some((m) => m.toLowerCase() === 'hologramlib');

  return {
    ...session,
    serverName,
    serverDir,
    mods,
    hasGameMod,
    hasTacz,
    hasHologramLib,
    createSwarm(overrides = {}) {
      return new BotSwarm({
        host: '127.0.0.1',
        port: session.info.port,
        ...overrides,
      });
    },
  };
}

export function hasRealClientInstance() {
  if (!ENABLE_REAL_CLIENT) return false;
  try {
    return listInstances().length > 0;
  } catch {
    return false;
  }
}

export function writeRoomFixture(serverDir, roomObj) {
  const { roomsDir } = getModPaths(serverDir);
  fs.mkdirSync(roomsDir, { recursive: true });
  const filePath = path.join(roomsDir, `${roomObj.id}.json`);
  fs.writeFileSync(filePath, JSON.stringify(roomObj, null, 2), 'utf8');
  return filePath;
}

export function removeRoomFixture(serverDir, roomId) {
  const { roomsDir } = getModPaths(serverDir);
  const filePath = path.join(roomsDir, `${roomId}.json`);
  if (fs.existsSync(filePath)) {
    fs.unlinkSync(filePath);
  }
}

export function distance3D(a, b) {
  const dx = (a.x ?? 0) - (b.x ?? 0);
  const dy = (a.y ?? 0) - (b.y ?? 0);
  const dz = (a.z ?? 0) - (b.z ?? 0);
  return Math.sqrt(dx * dx + dy * dy + dz * dz);
}
