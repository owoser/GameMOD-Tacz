import assert from 'node:assert/strict';
import { test } from 'node:test';
import { command, admit, enabled, openServer, spawnRegistered, until } from '../lib/test-env.mjs';
import { hello, packetOffset, receive, screen } from '../lib/game-protocol.mjs';

const opts = { skip: !enabled, timeout: 300000 };
test('00: TaCZ-only peer is rejected, wrong BedrockOps protocol is rejected, matching peer opens native hub', opts, async (t) => {
  const env = await openServer(t);
  // Do not accept transport failure or a timeout as evidence of hard admission.
  await assert.rejects(env.swarm.spawn('E2E_NoCompanion', { respawn: false }), (err) =>
    /Kicked before spawn/.test(err.message) && /bedrockops:|BedrockOps|基岩行动/i.test(err.message));
  assert.equal((await env.client.server()).players.some(({ name }) => name === 'E2E_NoCompanion'), false);

  const wrong = await spawnRegistered(env, 'E2E_WrongProto');
  hello(wrong, 2);
  const refusal = await receive(wrong, 'server_welcome');
  assert.equal(refusal.accepted, false);
  assert.equal(refusal.version, 1);
  assert.match(refusal.reason, /协议版本不兼容|protocol/i);
  await until(() => wrong.ended, 'incompatible peer disconnected');

  const valid = await admit(env, 'E2E_ValidProto');
  const offset = packetOffset(valid);
  await command(valid, 'bo');
  await receive(valid, 'ui_open_screen', { offset, accepts: ({ kind }) => kind === screen.hub });
});
