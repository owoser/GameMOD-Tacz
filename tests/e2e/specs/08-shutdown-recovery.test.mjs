import assert from 'node:assert/strict';
import { test } from 'node:test';
import { admit, assertSceneHotbar, authorTemplate, command, createRoom, distance, enabled, ledger, lobby, openServer, selector, stopGracefully, until } from '../lib/test-env.mjs';

test('08: forced exit preserves recovery ledger; restart reconciles player; graceful exit empties slots', {
  skip: !enabled, timeout: 600000,
}, async (t) => {
  const first = await openServer(t);
  const id = `e2e_recovery_${process.pid}`;
  const op = await admit(first, 'E2E_Recovery');
  await authorTemplate(first, op, id);
  const dirty = await createRoom(first, op, id);
  await command(first.client, `give ${selector(op.username)} minecraft:gold_ingot 3`);
  await stopGracefully(first, true);
  const persisted = (await ledger(first)).find((s) => s.slotId === dirty.slotId);
  assert.notEqual(persisted?.state, undefined, 'slot remains in durable ledger');
  assert.notEqual(persisted.state, 'Empty', 'force stops before full dynamic map cleanup');

  const restarted = await openServer(t);
  const again = await admit(restarted, 'E2E_Recovery');
  await again.waitForPosition((p) => distance(p, lobby) < 1, { label: 'same player reconciled to global lobby' });
  await command(restarted.client, `testfor ${selector(again.username, ',hasitem={item=minecraft:gold_ingot,quantity=0}')}`);
  await assertSceneHotbar(restarted.client, again.username, 'lobby', { inventoryBot: again.bot });
  await until(async () => (await ledger(restarted)).find((s) => s.slotId === dirty.slotId)?.state === 'Empty',
    'startup recovers persisted slot', 90000);
  await command(again, `bo join ${dirty.code}`, false);
  await createRoom(restarted, again, id);
  await stopGracefully(restarted);
  assert.ok((await ledger(restarted)).every((s) => s.state === 'Empty'), 'normal shutdown completed cleanup before exit');
});
