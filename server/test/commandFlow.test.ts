import { randomBytes } from 'node:crypto';
import { setTimeout as sleep } from 'node:timers/promises';
import pg from 'pg';
import { afterAll, beforeAll, describe, expect, it, vi } from 'vitest';

import * as devices from '../src/modules/devices/devices.repository.js';
import { startTest, type Test, waitFor } from './support/harness.js';

const metricsToken = randomBytes(32).toString('hex');
let t: Test;
beforeAll(async () => void (t = await startTest({ COMMAND_TIMEOUT_MS: 500, METRICS_TOKEN: metricsToken })));
afterAll(() => t.stop());

async function controller(email: string) {
  const phone = await t.phone(email);
  const device = await t.device().join(phone);
  const path = `/v1/devices/${device.id}`;
  const get = async () => (await phone.call('GET', path)).body;
  await waitFor('online and ready', async () => (await get()).online);
  return { phone, device, path, get };
}

describe('command and read paths', () => {
  it('uses one database call per read or command, two per edit, and still rejects revoked sessions', async () => {
    const { phone, path, device } = await controller('roundtrips@example.org');
    const room = (await phone.call('POST', '/v1/rooms', { name: 'Kitchen' })).body;
    const live = await phone.live();
    const spy = vi.spyOn(pg.Pool.prototype, 'query');
    try {
      const cases: [string, string, unknown, number][] = [
        ['GET', '/v1/home', undefined, 1],
        ['GET', '/v1/devices', undefined, 1],
        ['GET', '/v1/rooms', undefined, 1],
        ['GET', path, undefined, 1],
        ['POST', path + '/commands', { channel: 1, action: 'open' }, 1],
        ['PATCH', path, { name: 'Window' }, 2],
        ['PATCH', path, { roomId: room.id }, 2],
      ];
      for (const [method, url, body, count] of cases) {
        spy.mockClear();
        const response = await phone.call(method, url, body);
        expect(response.status).toBe(method === 'POST' ? 202 : 200);
        expect(spy.mock.calls.filter(([sql]) => !String(sql).includes('mqtt_pending AS operation')), url).toHaveLength(count);
      }
      await waitFor('typed room assignment', () => live.messages.some((m) => 'changes' in m && (m.changes as { roomId?: string }).roomId === room.id));
      expect(live.messages).toContainEqual({ type: 'changed', event: 'device.updated', deviceId: device.id, changes: { name: 'Window' } });
      expect((await phone.call('POST', '/v1/auth/logout')).status).toBe(204);
      for (const [method, url, body] of cases) expect((await phone.call(method, url, body)).status).toBe(401);
    } finally {
      spy.mockRestore();
    }
  });

  it('returns two independent, owner-only lists in one snapshot', async () => {
    const { phone } = await controller('home@example.org');
    const empty = await t.phone('empty-home@example.org');
    await phone.call('POST', '/v1/rooms', { name: 'Bedroom', position: 2 });
    await phone.call('POST', '/v1/rooms', { name: 'Kitchen', position: 1 });
    const home = (await phone.call('GET', '/v1/home')).body;
    expect(home.devices).toHaveLength(1);
    expect(home.rooms).toHaveLength(2);
    expect(home.rooms[0].name).toBe('Kitchen');
    expect(home.devices).toEqual((await phone.call('GET', '/v1/devices')).body.devices);
    expect(home.rooms).toEqual((await phone.call('GET', '/v1/rooms')).body.rooms);
    expect((await empty.call('GET', '/v1/home')).body).toEqual({ devices: [], rooms: [] });
  });

  it('reports only actual MQTT confirmations to the current owner', async () => {
    const { phone, device, path } = await controller('acks@example.org');
    const stranger = await t.phone('different@example.org');
    const r = await fetch(`http://localhost:${t.port}${path}/commands`, {
      method: 'POST',
      headers: { authorization: `Bearer ${phone.token}`, 'content-type': 'application/json' },
      body: JSON.stringify({ channel: 'all', action: 'open' }),
    });
    expect(r.status).toBe(202);
    expect(await r.text()).toBe('');
    const id = r.headers.get('x-command-id')!;
    const url = r.headers.get('location')!;
    expect(url).toBe(`${path}/commands/${id}`);
    const get = async () => (await phone.call('GET', url)).body;
    await waitFor('two commands', () => device.commands.length === 2);
    expect(await get()).toMatchObject({ commandId: id, status: 'sent' });
    expect((await stranger.call('GET', url)).status).toBe(404);
    await device.report(100);
    expect((await get()).status).toBe('sent');
    const ack = (i: number, status: string) => device.client!.publishAsync(`${device.mqtt.baseTopic}/ack`,
      JSON.stringify({ id: device.commands[i]!.id, status }), { qos: 1 });
    await ack(0, 'completed');
    await ack(1, 'acknowledged');
    await waitFor('partial', async () => (await get()).status === 'acknowledged');
    await ack(1, 'completed');
    await waitFor('completed', async () => (await get()).status === 'completed');
    expect((await phone.call('DELETE', path)).status).toBe(204);
    expect((await phone.call('GET', url)).status).toBe(404);
  });

  it('does not publish a command delayed by a database lock past its deadline', async () => {
    const { phone, device, path } = await controller('expires@example.org');
    const lock = await t.db.connect();
    try {
      await lock.query('BEGIN');
      await lock.query('LOCK TABLE device_state IN ACCESS EXCLUSIVE MODE');
      const pending = phone.call('POST', path + '/commands', { action: 'close', channel: 1 });
      await waitFor('command waiting on SQL', async () => (await t.db.query(
        "SELECT 1 FROM pg_stat_activity WHERE datname = current_database() AND wait_event_type = 'Lock' AND query LIKE '%jsonb_array_elements%'",
      )).rowCount);
      await sleep(550);
      await lock.query('COMMIT');
      expect(await pending).toEqual({ status: 504, body: { error: 'command_expired' } });
      expect(device.commands).toEqual([]);
    } finally {
      await lock.query('ROLLBACK');
      lock.release();
    }
  });

  it('cancels an old movement that finishes its lookup after STOP', async () => {
    const { phone, device, path } = await controller('reordered@example.org');
    const lookup = devices.commandTarget;
    let resume!: () => void;
    const blocked = new Promise<void>((resolve) => { resume = resolve; });
    const delayed = vi.spyOn(devices, 'commandTarget').mockImplementationOnce(async (...args) => {
      const result = await lookup(...args);
      await blocked;
      return result;
    });
    const send = (action: string) => phone.call('POST', path + '/commands', { channel: 1, action });
    try {
      const early = send('open');
      await waitFor('first lookup', () => delayed.mock.calls.length === 1);
      expect((await send('stop')).status).toBe(202);
      resume();
      expect(await early).toEqual({ status: 409, body: { error: 'command_superseded' } });
      expect((await send('close')).status).toBe(202);
      await waitFor('only STOP then close', () => device.commands.length === 2);
      expect(device.commands.map((c) => c.action)).toEqual(['stop', 'close']);
    } finally {
      resume();
      delayed.mockRestore();
    }
  });

  it('does not use an earlier session snapshot to send after logout', async () => {
    const { phone, device, path } = await controller('during-logout@example.org');
    const lookup = devices.commandTarget;
    const delayed = vi.spyOn(devices, 'commandTarget').mockImplementationOnce(async (...args) => {
      const result = await lookup(...args);
      expect(result?.online).toBe(true);
      expect((await phone.call('POST', '/v1/auth/logout')).status).toBe(204);
      return result;
    });
    try {
      const r = await phone.call('POST', path + '/commands', { action: 'close', channel: 1 });
      expect(r.status).toBe(401);
      expect(device.commands).toEqual([]);
    } finally {
      delayed.mockRestore();
    }
  });

  it('keeps STOP available when other commands are throttled and keeps metrics private', async () => {
    const { phone, device, path } = await controller('stop@example.org');
    const send = (action: string, channel: number) => phone.call('POST', path + '/commands', { action, channel });
    for (let i = 0; i < 120; i++) expect((await send('open', 33)).status).toBe(400);
    expect((await send('close', 1)).status).toBe(429);
    expect((await send('stop', 1)).status).toBe(202);
    await waitFor('only STOP', () => device.commands.length === 1);
    expect(device.commands[0]!.action).toBe('stop');
    expect((await phone.call('GET', '/metrics')).status).toBe(404);
    const { body } = await t.api('GET', '/metrics', undefined, metricsToken);
    expect(body).toMatchObject({ rateLimited: 1, commandP95Ms: expect.any(Number), mqtt: { connected: true } });
    expect(JSON.stringify(body)).not.toContain(device.id);
  });

  it('blocks ambiguous channels and stale reports on reconnect until a current map is received', async () => {
    const { device, phone, get, path } = await controller('channels@example.org');
    const send = () => phone.call('POST', path + '/commands', { channel: 'all', action: 'open' });
    await device.send({ rev: 150, fw: '3.5.0', channels: [{ ch: 1 }] });
    await waitFor('new firmware', async () => (await get()).firmware === '3.5.0');
    expect((await send()).status).toBe(400);
    await device.send({ rev: 151, channels: [{ ch: 1, cap: 'cover' }, { ch: 1, cap: 'onoff' }] });
    await waitFor('invalid report', async () => !(await get()).online);
    expect((await send()).status).toBe(409);
    await device.report(77, 200);
    await waitFor('online', async () => (await get()).online);
    await device.client!.publishAsync(`${device.mqtt.baseTopic}/status`, 'offline', { qos: 1 });
    await waitFor('offline', async () => !(await get()).online);
    await device.client!.publishAsync(`${device.mqtt.baseTopic}/status`, 'online', { qos: 1 });
    await device.report(22, 180);
    await sleep(100);
    expect((await get()).state.channels[0].position).toBe(77);
    expect((await send()).status).toBe(409);
    await device.report(11, 200); // Same revision but different data is not a valid replay.
    await sleep(100);
    expect((await send()).status).toBe(409);
    expect(device.commands).toEqual([]);
    await device.report(33, 201);
    await waitFor('current map', async () => (await get()).online);
    expect((await send()).status).toBe(202);
  });
});
