import { randomUUID } from 'node:crypto';
import { setTimeout as sleep } from 'node:timers/promises';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { password, startTest, type Test, waitFor } from './support/harness.js';

let t: Test;
beforeAll(async () => void (t = await startTest()));
afterAll(() => t.stop());

describe('one account, two phones, one controller', () => {
  it('shows a device added on one phone on the other, with its state', async () => {
    const x = await t.phone('sync@example.org');
    const d = await t.device().join(x);
    const y = await t.phone('sync@example.org', 'login'); // a new phone, nothing paired
    const seen = await waitFor('state', async () => {
      const { devices } = (await y.call('GET', '/v1/devices')).body;
      return devices[0]?.state && devices[0].online && devices;
    });
    expect(seen).toHaveLength(1);
    expect(seen[0]).toMatchObject({ id: d.id, name: 'Salon', channels: 2, firmware: '3.2.0', online: true });
    expect(seen[0].state.channels[1]).toMatchObject({ ch: 2, position: 0 });

    // What one phone changes, the other sees.
    const room = (await x.call('POST', '/v1/rooms', { name: 'Living room' })).body;
    const patched = await x.call('PATCH', `/v1/devices/${d.id}`, { name: 'סלון', roomId: room.id, favorite: false });
    expect(patched.body).toMatchObject({ name: 'סלון', roomId: room.id, favorite: false, icon: 'blinds' });
    expect((await y.call('GET', '/v1/rooms')).body.rooms).toEqual([room]);
    expect((await y.call('GET', `/v1/devices/${d.id}`)).body.name).toBe('סלון');
    await y.call('PATCH', `/v1/devices/${d.id}`, { roomId: null });
    expect((await x.call('GET', `/v1/devices/${d.id}`)).body).toMatchObject({ name: 'סלון', roomId: null });
  });

  it('sends commands to the controller and its answer to both phones', async () => {
    const x = await t.phone('command@example.org');
    const d = await t.device().join(x);
    const y = await t.phone('command@example.org', 'login');
    const live = [await x.live(), await y.live()];
    const path = `/v1/devices/${d.id}/commands`;
    await waitFor('online', async () => (await y.call('GET', `/v1/devices/${d.id}`)).body.online);

    expect((await y.call('POST', path, { channel: 2, action: 'position', position: 40 })).status).toBe(202);
    await waitFor('command', () => d.commands.length === 1);
    expect(d.commands[0]).toMatchObject({ topic: 'shutter2/set', action: 'position', position: 40 });
    expect((await x.call('POST', path, { channel: 'all', action: 'open' })).status).toBe(202);
    await waitFor('commands', () => d.commands.length === 3);
    expect(d.commands.slice(1).map((c) => `${c.topic} ${c.action}`).sort()).toEqual(['shutter1/set open', 'shutter2/set open']);
    expect(new Set(d.commands.map((c) => c.id)).size).toBe(3);

    await d.report(77);
    for (const l of live) await waitFor('live state', () => l.messages.some((m) => m.deviceId === d.id && m.state?.channels[0].position === 77));
  });

  it("tells the owner's phones when a list changed, and nobody else", async () => {
    const [x, other] = [await t.phone('lists@example.org'), await t.phone('lists-other@example.org')];
    const live = await (await t.phone('lists@example.org', 'login')).live();
    const strangers = await other.live();
    const told = async (what: string, doIt: () => Promise<unknown>) => {
      const before = live.messages.filter((m) => m.type === 'changed').length;
      await doIt();
      await waitFor(what, () => live.messages.filter((m) => m.type === 'changed').length === before + 1);
    };
    const d = t.device();
    await told('device added', () => d.join(x));
    await told('device renamed', () => x.call('PATCH', `/v1/devices/${d.id}`, { name: 'Kitchen' }));
    let room = '';
    await told('room added', async () => (room = (await x.call('POST', '/v1/rooms', { name: 'Kitchen' })).body.id));
    await told('room renamed', () => x.call('PATCH', `/v1/rooms/${room}`, { name: 'Office' }));
    await told('room removed', () => x.call('DELETE', `/v1/rooms/${room}`));
    await told('device removed', () => x.call('DELETE', `/v1/devices/${d.id}`));
    expect(strangers.messages.map((m) => m.type)).toEqual(['ready']);
  });

  it('refuses commands that make no sense, and commands to a device that is offline', async () => {
    const p = await t.phone('offline@example.org');
    const d = await t.device().join(p);
    const path = `/v1/devices/${d.id}/commands`;
    const live = await p.live();
    await waitFor('online', async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.online);
    for (const b of [{}, { channel: 0, action: 'open' }, { channel: 3, action: 'open' }, { channel: 1, action: 'restart' }, { channel: 1, action: 'position' }, { channel: 1, action: 'position', position: 101 }, { channel: 1, action: 'open', extra: 1 }])
      expect((await p.call('POST', path, b)).status).toBe(400);
    expect(d.commands).toEqual([]);

    d.client!.stream.destroy(); // the power goes out
    await waitFor('offline', () => live.messages.some((m) => m.deviceId === d.id && m.online === false));
    expect(await p.call('POST', path, { channel: 1, action: 'open' })).toEqual({ status: 409, body: { error: 'device_offline' } });
    await d.connect(); // and nothing old is executed when it is back
    await sleep(300);
    expect(d.commands).toEqual([]);
  });

  it('never replaces a newer state with an older one', async () => {
    const p = await t.phone('rev@example.org');
    const d = await t.device().join(p);
    await d.report(60, 500);
    await d.report(10, 499);
    await d.client!.publishAsync(`${d.mqtt.baseTopic}/state`, 'not json', { qos: 1 });
    await d.report(61, 501);
    const position = async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.state?.channels[0].position;
    await waitFor('newest', async () => (await position()) === 61);
    await d.report(10, 400);
    await sleep(200);
    expect(await position()).toBe(61);
  });

  it('knows the new version after a firmware update, and tells the phones once', async () => {
    const p = await t.phone('firmware@example.org');
    const d = await t.device().join(p);
    const live = await p.live();
    const firmware = async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.firmware;
    const told = () => live.messages.filter((m) => m.type === 'changed').length;
    const reported = (position: number) =>
      waitFor(`position ${position}`, () => live.messages.some((m) => m.deviceId === d.id && m.state?.channels[0].position === position));
    await d.report(10);
    await reported(10);
    expect([await firmware(), told()]).toEqual(['3.2.0', 0]);

    d.firmware = '3.3.0';
    await d.report(20, 1000);
    await waitFor('told', () => told() === 1);
    expect(await firmware()).toBe('3.3.0');
    await d.report(30, 1001); // the same version again is no news
    await reported(30);

    d.firmware = '3.2.0';
    await d.report(40, 999); // an old message
    d.firmware = 'x'.repeat(21); // not a version, but the shutters still count
    await d.report(50, 1002);
    await reported(50);
    await sleep(200);
    expect([await firmware(), told()]).toEqual(['3.3.0', 1]);
  });

  it('adds the same device again after a factory reset, and keeps its name', async () => {
    const p = await t.phone('again@example.org');
    const d = await t.device().join(p);
    await p.call('PATCH', `/v1/devices/${d.id}`, { name: 'Bedroom' });
    const old = d.mqtt.password;
    await d.join(p);
    expect(d.mqtt.password).not.toBe(old);
    expect((await p.call('GET', '/v1/devices')).body.devices.map((v: any) => v.name)).toEqual(['Bedroom']);
  });

  it('deletes the account with everything in it, and frees the device', async () => {
    const p = await t.phone('delete@example.org');
    const d = await t.device().join(p);
    await p.call('POST', '/v1/rooms', { name: 'Hall' });
    const live = await p.live();
    expect((await p.call('DELETE', '/v1/me', { password: 'wrong wrong' })).status).toBe(403);
    expect((await p.call('DELETE', '/v1/me', { password })).status).toBe(204);
    expect((await p.call('GET', '/v1/devices')).status).toBe(401);
    expect((await t.api('POST', '/v1/auth/login', { email: 'delete@example.org', password })).status).toBe(401);
    await waitFor('live closed', () => live.closed() === 4401);
    await waitFor('device disconnected', () => !d.client!.connected);
    const { rows } = await t.db.query('SELECT owner_id, name FROM devices WHERE id = $1', [d.id]);
    expect(rows).toEqual([{ owner_id: null, name: '' }]);
    await d.join(await t.phone('next@example.org'));
  });

  it('answers 404 for an unknown room or device', async () => {
    const p = await t.phone('unknown@example.org');
    for (const id of [randomUUID(), 'x']) expect((await p.call('PATCH', `/v1/rooms/${id}`, { name: 'x' })).status).toBe(404);
    expect((await p.call('GET', '/v1/devices/C6-00000000')).status).toBe(404);
  });
});
