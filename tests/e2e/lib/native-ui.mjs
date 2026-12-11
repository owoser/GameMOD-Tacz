import assert from 'node:assert/strict';
import { mkdir, writeFile } from 'node:fs/promises';
import { inflateSync } from 'node:zlib';
import { fileURLToPath } from 'node:url';
import { delay, until } from './test-env.mjs';

// A deliberately windowed, non-16:9 view for the font/texture regression. Keep
// screenshots at capture resolution so BeDD itself cannot blur the evidence.
export async function useWindowedViewport(client) {
  await client.call('window', { clientWidth: 1180, clientHeight: 746 });
  return until(async () => {
    const { client: size } = await client.ping();
    return size?.w === 1180 && size?.h === 746 && size;
  }, 'windowed Be.D.D. viewport at 1180×746');
}

export async function screenshot(client, label) {
  const shot = await client.screenshot({ maxWidth: 0, ...(label && {
    saveTo: fileURLToPath(new URL(`../out/native-${label}.png`, import.meta.url)),
  }) });
  assert.ok(shot.data?.length > 0, `real PNG frame: ${label ?? 'probe'}`);
  assert.deepEqual([shot.width, shot.height], [1180, 746], 'capture retains the non-fullscreen client pixels');
  return shot;
}

// Minimal decoder for BeDD's non-interlaced 8-bit Windows RGB(A) PNG frames.
// Decode all PNG row filters; don't search inside the compressed byte stream.
function pixels(frame) {
  const png = Buffer.from(frame.data, 'base64');
  assert.equal(png.subarray(0, 8).toString('hex'), '89504e470d0a1a0a', 'BeDD must return PNG');
  const width = png.readUInt32BE(16), height = png.readUInt32BE(20);
  const channels = { 2: 3, 6: 4 }[png[25]];
  assert.ok(channels && png[24] === 8 && png[28] === 0, 'expected non-interlaced RGB(A)8 capture');
  assert.deepEqual([width, height], [frame.width, frame.height]);
  const chunks = [];
  for (let i = 8; i + 12 <= png.length;) {
    const length = png.readUInt32BE(i);
    if (png.toString('ascii', i + 4, i + 8) === 'IDAT') chunks.push(png.subarray(i + 8, i + 8 + length));
    i += length + 12;
  }
  const stride = width * channels;
  const packed = inflateSync(Buffer.concat(chunks), { maxOutputLength: (stride + 1) * height });
  assert.equal(packed.length, (stride + 1) * height);
  const rgb = Buffer.alloc(stride * height);
  for (let y = 0, i = 0, j = 0; y < height; ++y) {
    const filter = packed[i++];
    assert.ok(filter <= 4, `unknown PNG row filter ${filter}`);
    for (let x = 0; x < stride; ++x, ++i, ++j) {
      const a = x >= channels ? rgb[j - channels] : 0;
      const b = y ? rgb[j - stride] : 0;
      const c = y && x >= channels ? rgb[j - stride - channels] : 0;
      const p = a + b - c;
      const pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
      const predict = filter === 1 ? a : filter === 2 ? b : filter === 3 ? (a + b) >> 1
        : filter === 4 ? (pa <= pb && pa <= pc ? a : pb <= pc ? b : c) : 0;
      rgb[j] = packed[i] + predict;
    }
  }
  return { width, height, rgb, channels };
}

// BedrockOps's drawPanel starts with a 48 logical px amber accent on a straight
// slate border (UiRenderer.cpp). Derive the actual panel rectangle and scale
// from the rendered frame, not an assumed Minecraft GUI scale/client DPI.
export function findPanel(frame) {
  const { width, height, rgb, channels } = pixels(frame);
  const at = (x, y) => (y * width + x) * channels;
  const amber = (i) => rgb[i] >= 210 && rgb[i + 1] >= 130 && rgb[i + 1] <= 205 && rgb[i + 2] >= 42 && rgb[i + 2] <= 105;
  const line = (i) => rgb[i] >= 48 && rgb[i] <= 85 && rgb[i + 1] >= 65 && rgb[i + 1] <= 103
    && rgb[i + 2] >= 74 && rgb[i + 2] <= 112;
  for (let y = 1; y < height / 2; ++y) {
    for (let x = 1; x < width / 2; ++x) {
      if (!amber(at(x, y))) continue;
      const x0 = x;
      while (x < width && amber(at(x, y))) ++x;
      const accentWidth = x - x0, right = width - x0;
      if (accentWidth < 36 || accentWidth > 260 || right - x < 80) continue;
      let matches = 0;
      for (let j = 0; j < 10; ++j) matches += Number(line(at(Math.round(x + (right - x - 2) * j / 10), y)));
      if (matches < 9) continue;
      return { x: x0, y, w: right - x0, h: height - 2 * y, width, height, unit: accentWidth / 48 };
    }
  }
  return null;
}

// drawTab paints a two-unit cyan underline only on the active tab. Sample
// it away from text and the hover border so moving the cursor cannot pass.
export function hasActiveUnderline(frame, x, y, width, unit) {
  const raster = pixels(frame);
  let hits = 0;
  for (let row = Math.floor(y - 0.9 * unit); row <= Math.ceil(y + 0.3 * unit); ++row) {
    let cyan = 0;
    for (let col = 1; col <= 9; ++col) {
      const offset = (row * raster.width + Math.round(x + col * width / 10)) * raster.channels;
      const [r, g, b] = raster.rgb.subarray(offset, offset + 3);
      if (r > 42 && r < 110 && g > 195 && b > 195) ++cyan;
    }
    hits = Math.max(hits, cyan);
  }
  return hits >= 8;
}

export async function inputDiagnostics(client) {
  try {
    const { stats = {}, grabbed, cursor, realForeground, managed, held } = await client.call('state', {}, { timeoutMs: 3000 });
    return { grabbed, cursor, realForeground, managed, held, gameInput: stats.gameInput ?? stats.gameinput ?? null,
      api: stats.api ?? null, synthetic: stats.synthetic ?? null, swallowedFocus: stats.swallowedFocus ?? null,
      swallowedInput: stats.swallowedInput ?? null, passed: stats.passed ?? null };
  } catch (error) {
    return { error: error.message };
  }
}

// Match the manager's virtual pointer/relative-motion path without acquiring
// desktop focus or sending a click. BeDD's absolute move only posts WM_MOUSEMOVE
// and updates its virtual cursor; raw drives the grabbed in-world camera.
export async function primeGameplayInput(client) {
  try {
    const before = await client.world();
    assert.equal(before.inLevel && before.mouseGrabbed, true, 'virtual input warm-up starts in captured gameplay');
    await client.call('focus');
    await client.call('mouse', { action: 'move', rx: 0.5, ry: 0.5 });
    await client.call('raw', { action: 'move', dx: 1, dy: 0 });
    await client.call('raw', { action: 'move', dx: -1, dy: 0 });
    await client.call('flush');
    const after = await client.world();
    assert.equal(after.inLevel && after.mouseGrabbed, true, 'virtual input warm-up preserves captured gameplay');
  } catch (error) {
    error.message += `; BeDD input state=${JSON.stringify(await inputDiagnostics(client))}`;
    throw error;
  }
}

export async function readNativePanel(client, label) {
  let last = { inLevel: null, mouseGrabbed: null, panel: null, inkRows: null, width: null, height: null };
  let lastFrame;
  try {
    return await until(async () => {
      const { inLevel = null, mouseGrabbed = null } = await client.world();
      last = { inLevel, mouseGrabbed, panel: null, inkRows: null, width: null, height: null };
      lastFrame = undefined;
      if (!inLevel || mouseGrabbed !== false) return false;
      const frame = await client.screenshot({ maxWidth: 0 });
      lastFrame = frame;
      Object.assign(last, { width: frame.width, height: frame.height });
      assert.ok(frame.data?.length > 0, 'real PNG frame: probe');
      assert.deepEqual([frame.width, frame.height], [1180, 746], 'capture retains the non-fullscreen client pixels');
      const panel = last.panel = findPanel(frame);
      if (!panel) return false;
      // Fail on a blank or near-invisible title, not just a missing shell. Full
      // font sharpness/icon quality still needs inspection of the saved PNGs.
      const { width, rgb, channels } = pixels(frame);
      const { x, y, w, unit } = panel;
      let inkRows = 0;
      for (let row = Math.ceil(y + 3 * unit); row < y + 24 * unit; ++row) {
        let ink = 0;
        for (let col = Math.ceil(x + 9 * unit); col < x + w - 100 * unit; ++col) {
          const n = (row * width + col) * channels;
          if (rgb[n] >= 165 && rgb[n + 1] >= 165 && rgb[n + 2] >= 165) ++ink;
        }
        if (ink >= 3) ++inkRows;
      }
      last.inkRows = inkRows;
      return inkRows >= 5 && panel;
    }, `rendered BedrockOps ${label} panel with visible title and released cursor`);
  } catch (error) {
    const slug = label.replace(/[^a-z0-9]+/gi, '-').toLowerCase();
    const outputDir = new URL('../out/', import.meta.url);
    const outputFile = new URL(`debug-timeout-${slug}.png`, outputDir);
    const filePath = fileURLToPath(outputFile);
    let capture;
    try {
      // A cursor-gated probe has no frame, so capture the failure at full resolution.
      const frame = lastFrame?.data ? lastFrame : await client.screenshot({ maxWidth: 0 });
      const png = Buffer.from(frame.data ?? '', 'base64');
      assert.equal(png.subarray(0, 8).toString('hex'), '89504e470d0a1a0a', 'failure capture must be PNG');
      await mkdir(outputDir, { recursive: true });
      await writeFile(outputFile, png);
      capture = `failure PNG saved to ${filePath} (${frame.width}×${frame.height})`;
    } catch (captureError) {
      capture = `could not save failure PNG to ${filePath}: ${captureError.message}`;
    }
    const state = await inputDiagnostics(client);
    throw new Error(`${error.message}; last probe=${JSON.stringify(last)}; BeDD input state=${JSON.stringify(state)}; ${capture}`, { cause: error });
  }
}

export function panelBody(panel) {
  const { x, y, w, h, unit } = panel;
  return { x: x + 8 * unit, y: y + 30 * unit, w: w - 16 * unit, h: h - 43 * unit, unit };
}

// Sample a flat inset away from button text. Disabled drawButton interiors use
// Panel, unlike enabled Card or hovered backgrounds; headings use Back.
export function hasPanelFill(frame, x, y, fill = 'panel') {
  const { width, height, rgb, channels } = pixels(frame);
  const expected = { panel: [17, 22, 24], header: [8, 12, 14] }[fill];
  assert.ok(expected, `known panel fill: ${fill}`);
  const px = Math.round(x), py = Math.round(y);
  assert.ok(px >= 1 && py >= 1 && px < width - 1 && py < height - 1, 'sample is inside the client');
  let matches = 0;
  for (let dy = -1; dy <= 1; ++dy) for (let dx = -1; dx <= 1; ++dx) {
    const offset = ((py + dy) * width + px + dx) * channels;
    if (expected.every((value, i) => Math.abs(rgb[offset + i] - value) <= 3)) ++matches;
  }
  return matches >= 7;
}

export function clickPixel(client, panel, x, y) {
  return client.call('mouse', { action: 'click', button: 'left', rx: x / panel.width, ry: y / panel.height });
}

export function clickClose(client, panel) {
  return clickPixel(client, panel, panel.x + panel.w - 20 * panel.unit, panel.y + 15 * panel.unit);
}

export async function pressHotbar(client, slot) {
  const selected = await client.slot(slot, { timeoutMs: 10000 });
  await client.call('release'); // End any input override from the virtual hotbar key.
  assert.equal(selected.slot, slot, 'selected the real hotbar slot');
  await delay(120);
  await primeGameplayInput(client);
  try {
    const down = await client.button({ button: 'use', action: 'down' });
    assert.ok(down.held.includes('use'), 'real mouse use pressed');
    await delay(120);
  } finally {
    try {
      const up = await client.button({ button: 'use', action: 'up' });
      assert.ok(!up.held.includes('use'), 'real mouse use released');
    } finally {
      await client.call('release');
    }
  }
  return selected;
}

// Check throughout the 1.5s observation window, not just its last frame; a
// transient reopen is also a regression. Start the observation once the close
// request has taken effect (normal frame delivery need not be synchronous).
export async function assertStaysClosed(client, label) {
  await until(async () => (await client.world()).mouseGrabbed === true, `${label} returned mouse to gameplay`, 4000);
  const deadline = performance.now() + 1500;
  do {
    await delay(75);
    const world = await client.world();
    assert.equal(world.inLevel && world.mouseGrabbed, true, `${label}: overlay reopened during 1500 ms observation`);
  } while (performance.now() < deadline);
}
