import { setTimeout as sleep } from 'node:timers/promises';
import { afterAll, afterEach, beforeAll, describe, expect, it, vi } from 'vitest';

import { Provisioning } from '../src/modules/binding/binding.provisioning.js';
import * as journal from '../src/modules/binding/binding.repository.js';
import { bindBody } from '../src/modules/binding/binding.schema.js';
import { startTest, type Test, waitFor } from './support/harness.js';

let t: Test;
beforeAll(async () => void (t = await startTest()));
afterEach(() => vi.restoreAllMocks());
afterAll(() => t.stop());

async function setup(email: string) {
  const phone = await t.phone(email);
  const userId = (await phone.call('GET', '/v1/me')).body.id as string;
  const d = t.device();
  const body = bindBody.parse({ deviceId: d.id, deviceKey: d.key, bindToken: 'a'.repeat(32) });
  const broker = {
    removeDevice: vi.fn(async (_id: string) => {}),
    putDevice: vi.fn(async (_id: string, _password: string) => {}),
    restrictDevice: vi.fn(async (_id: string) => {}),
  };
  const bus = { forget: vi.fn(async (_id: string) => {}), invalidate: vi.fn(async (_id: string) => {}) };
  const service = new Provisioning(t.db, broker, bus);
  const row = async () => (await t.db.query('SELECT owner_id, mqtt_pending, mqtt_acl_version FROM devices WHERE id = $1', [d.id])).rows[0];
  const restart = async () => {
    const worker = new Provisioning(t.db, broker, bus);
    await worker.start();
    await worker.stop();
  };
  return { userId, body, broker, bus, service, row, restart };
}

describe('durable MQTT changes', () => {
  it('cleans unfinished credentials on restart if the owner disappeared during setup', async () => {
    const { userId, body, broker, service, row, restart } = await setup('interrupted@example.org');
    broker.putDevice.mockImplementationOnce(async () => {
      expect(await row()).toMatchObject({ owner_id: null, mqtt_pending: expect.any(String) });
      await t.db.query('DELETE FROM users WHERE id = $1', [userId]);
    });
    await expect(service.bind(userId, body, true)).rejects.toMatchObject({ code: 'bad_bind_token' });
    expect((await row()).mqtt_pending).toBeTruthy();
    broker.removeDevice.mockClear();
    await restart();
    expect(broker.removeDevice).toHaveBeenCalledWith(body.deviceId);
    expect(await row()).toMatchObject({ owner_id: null, mqtt_pending: null });
  });

  it('keeps a failed removal quarantined until cleanup, and never replays it after a new binding', async () => {
    const { userId, body, broker, bus, service, row, restart } = await setup('quarantined@example.org');
    await service.bind(userId, body, true);
    const error = vi.spyOn(console, 'error').mockImplementation(() => {});
    bus.forget.mockRejectedValueOnce(new Error('broker unavailable'));
    await service.remove(userId, body.deviceId);
    expect(error).toHaveBeenCalledOnce();
    expect(await row()).toMatchObject({ owner_id: null, mqtt_pending: expect.any(String) });
    const stale = await journal.pendingCleanups(t.db);
    await expect(service.bind(userId, body, true)).rejects.toMatchObject({ code: 'device_busy' });
    await restart();
    await service.bind(userId, body, true);
    broker.removeDevice.mockClear();
    vi.spyOn(journal, 'pendingCleanups').mockResolvedValueOnce(stale);
    await restart();
    expect(broker.removeDevice).not.toHaveBeenCalled();
    expect(await row()).toMatchObject({ owner_id: userId, mqtt_pending: null });
  });

  it('rolls back competing removals and binds while credentials are being replaced', async () => {
    const { userId, body, broker, service, row } = await setup('concurrent@example.org');
    await service.bind(userId, body, true);
    broker.putDevice.mockImplementationOnce(async () => {
      await expect(service.bind(userId, body, true)).rejects.toMatchObject({ code: 'device_busy' });
      await expect(service.remove(userId, body.deviceId)).rejects.toMatchObject({ code: 'device_busy' });
      expect(await row()).toMatchObject({ owner_id: userId, mqtt_pending: expect.any(String) });
    });
    await service.bind(userId, body, true);
    expect(await row()).toMatchObject({ owner_id: userId, mqtt_pending: null });
    expect(broker.putDevice).toHaveBeenCalledTimes(2);
  });

  it('only deletes accounts after verifying the current hash and closes sessions before broker cleanup', async () => {
    const { userId, body, broker, service, row, restart } = await setup('removing@example.org');
    await service.bind(userId, body, true);
    const onDeleted = vi.fn();
    await expect(service.removeAccount(userId, 'wrong', onDeleted)).rejects.toMatchObject({ code: 'wrong_credentials' });
    expect(onDeleted).not.toHaveBeenCalled();
    expect((await row()).owner_id).toBe(userId);
    const { rows } = await t.db.query('SELECT password_hash FROM users WHERE id = $1', [userId]);
    broker.removeDevice.mockClear().mockRejectedValueOnce(new Error('interrupted'));
    vi.spyOn(console, 'error').mockImplementation(() => {});
    await service.removeAccount(userId, rows[0].password_hash, onDeleted);
    expect(onDeleted).toHaveBeenCalledBefore(broker.removeDevice);
    expect(await row()).toMatchObject({ owner_id: null, mqtt_pending: expect.any(String) });
    await restart();
    expect((await row()).mqtt_pending).toBeNull();
  });

  it('applies the ACL migration once without replacing device passwords', async () => {
    const { userId, body, broker, service, row, restart } = await setup('migrating@example.org');
    await service.bind(userId, body, true);
    broker.putDevice.mockClear();
    await t.db.query('UPDATE devices SET mqtt_acl_version = 0 WHERE id = $1', [body.deviceId]);
    await restart();
    await restart();
    expect(broker.restrictDevice).toHaveBeenCalledExactlyOnceWith(body.deviceId);
    expect(broker.putDevice).not.toHaveBeenCalled();
    expect((await row()).mqtt_acl_version).toBe(1);
  });
});

it('devices receive their own commands but cannot publish them, even to themselves', async () => {
  const p = await t.phone('topic-permissions@example.org');
  const d = await t.device().join(p);
  const base = d.mqtt.baseTopic;
  await waitFor('device state', async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.state);
  await d.client!.publishAsync(`${base}/shutter1/set`, JSON.stringify({ action: 'open', id: 'from-controller' }), { qos: 1 });
  expect((await p.call('POST', `/v1/devices/${d.id}/commands`, { channel: 1, action: 'stop' })).status).toBe(202);
  await waitFor('server command', () => d.commands.some((command) => command.action === 'stop'));
  await sleep(100);
  expect(d.commands.map((c) => c.action)).toEqual(['stop']);
});
