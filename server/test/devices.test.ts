import { randomUUID } from 'node:crypto';
import { setTimeout as sleep } from 'node:timers/promises';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { type Device, password, type Phone, startTest, type Test, waitFor } from './support/harness.js';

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

  // The revision is (starts of the device << 24) + changes: from the 128th start on it
  // is larger than PostgreSQL's integer.
  it('stores the state of a device that was started very often', async () => {
    const p = await t.phone('starts@example.org');
    const d = await t.device().join(p);
    const position = async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.state?.channels[0].position;
    const starts = (n: number) => n * 2 ** 24;
    await d.report(20, starts(127) + 99);
    await waitFor('start 127', async () => (await position()) === 20);
    await d.report(30, starts(128) + 1);
    await waitFor('start 128', async () => (await position()) === 30);
    await d.report(40, starts(100_000) + 1);
    await waitFor('start 100000', async () => (await position()) === 40);
    await d.report(10, starts(128) + 2); // an old message
    await sleep(200);
    expect(await position()).toBe(40);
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

  it('follows the number of shutters after a firmware update, and tells the phones once', async () => {
    const p = await t.phone('channels@example.org');
    const d = await t.device().join(p);
    const live = await p.live();
    const path = `/v1/devices/${d.id}`;
    const channels = async () => (await p.call('GET', path)).body.channels;
    const told = () => live.messages.filter((m) => m.type === 'changed').length;
    expect((await p.call('POST', `${path}/commands`, { channel: 3, action: 'open' })).status).toBe(400);

    d.channels = [1, 2, 3];
    await d.report(20, 1000);
    await waitFor('told', () => told() === 1);
    expect(await channels()).toBe(3);
    expect((await p.call('POST', `${path}/commands`, { channel: 3, action: 'open' })).status).toBe(202);
    await waitFor('command', () => d.commands.some((c) => c.topic === 'shutter3/set'));

    d.channels = [1, 4]; // numbers may be missing in between
    await d.report(30, 1001);
    await waitFor('told again', () => told() === 2);
    expect(await channels()).toBe(4);
    d.channels = []; // says nothing about the number
    await d.report(40, 1002);
    d.channels = [1];
    await d.report(50, 1003);
    await waitFor('told a third time', () => told() === 3);
    expect(await channels()).toBe(1);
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

describe('a controller with lights', () => {
  type Reported = { ch: number; cap: string };
  const order = (state: any) => state?.channels.map((c: Reported) => `${c.ch} ${c.cap}`).join(', ');
  const online = (p: Phone, d: Device) => waitFor('state', async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.state && d.client!.connected);
  // Sends commands one after the other; what reached the controller, in the order of arrival.
  const sent = async (p: Phone, d: Device, ...commands: object[]) => {
    const before = d.commands.length;
    for (const c of commands) expect([c, await p.call('POST', `/v1/devices/${d.id}/commands`, c)]).toEqual([c, { status: 202, body: null }]);
    await sleep(200);
    return d.commands.slice(before).map(({ id: _, topic, ...rest }) => [topic, rest]);
  };
  const refused = async (p: Phone, d: Device, error: string, ...commands: object[]) => {
    for (const c of commands) {
      const r = await p.call('POST', `/v1/devices/${d.id}/commands`, c);
      expect([c, r.status, r.body.error]).toEqual([c, 400, error]);
    }
  };

  it('shows shutters and lights in the order in which they are reported', async () => {
    const p = await t.phone('order@example.org');
    const d = t.device();
    d.firmware = '3.5.0';
    d.channels = [1, 3, 2];
    d.lights = [3];
    await d.join(p, { type: 'smart_home', channels: 3 });
    await online(p, d);
    const live = await p.live();
    const one = (await p.call('GET', `/v1/devices/${d.id}`)).body;
    expect(one).toMatchObject({ type: 'smart_home', channels: 3 });
    expect(one.state.channels[1]).toEqual({ ch: 3, name: 'Light 3', cap: 'onoff', on: false, source: 'app' });
    expect(order(one.state)).toBe('1 cover, 3 onoff, 2 cover');
    expect((await p.call('GET', '/v1/devices')).body.devices).toEqual([one]);

    // The lines of the sketch were moved.
    d.channels = [3, 2, 1];
    await d.report(50);
    await waitFor('live state', () => live.messages.some((m) => m.deviceId === d.id && m.state?.channels[0].on === true));
    expect(order(live.messages.at(-1)!.state)).toBe('3 onoff, 2 cover, 1 cover');
    expect(order((await p.call('GET', '/v1/devices')).body.devices[0].state)).toBe('3 onoff, 2 cover, 1 cover');
    expect(live.messages.map((m) => m.type)).toEqual(['ready', 'state']); // the highest number is the same
  });

  it('switches a light, and sends "all" to the shutters only, in their order', async () => {
    const p = await t.phone('lights@example.org');
    const d = t.device();
    d.channels = [4, 2, 6, 1];
    d.lights = [2];
    await d.join(p);
    await online(p, d);
    expect(await sent(p, d, { channel: 2, action: 'on' }, { channel: 2, action: 'off' })).toEqual([
      ['light2/set', { action: 'on' }],
      ['light2/set', { action: 'off' }],
    ]);
    expect(await sent(p, d, { channel: 'all', action: 'close' })).toEqual([4, 6, 1].map((n) => [`shutter${n}/set`, { action: 'close' }]));
    expect(await sent(p, d, { channel: 'all', action: 'position', position: 30 }, { channel: 6, action: 'stop' })).toEqual([
      ...[4, 6, 1].map((n) => [`shutter${n}/set`, { action: 'position', position: 30 }]),
      ['shutter6/set', { action: 'stop' }],
    ]);

    await refused(p, d, 'bad_channel', { channel: 2, action: 'open' }, { channel: 2, action: 'stop' }, { channel: 2, action: 'position', position: 5 });
    await refused(p, d, 'bad_channel', { channel: 1, action: 'on' }, { channel: 1, action: 'off' });
    await refused(p, d, 'bad_channel', { channel: 3, action: 'on' }, { channel: 3, action: 'open' }, { channel: 7, action: 'on' }); // not there
    await refused(p, d, 'bad_request', { channel: 'all', action: 'on' }, { channel: 'all', action: 'off' }, { channel: 2, action: 'toggle' });
    await refused(p, d, 'bad_request', { channel: 2, action: 'on', position: 5 }, { channel: 33, action: 'on' }, { channel: 33, action: 'open' });
    expect(await sent(p, d)).toEqual([]);
    expect(d.commands).toHaveLength(9);
  });

  it('has no shutters when there are only lights', async () => {
    const p = await t.phone('only-lights@example.org');
    const d = t.device();
    d.channels = [2, 1];
    d.lights = [1, 2];
    await d.join(p);
    await online(p, d);
    await refused(p, d, 'bad_channel', { channel: 'all', action: 'open' }, { channel: 'all', action: 'position', position: 0 }, { channel: 1, action: 'close' });
    expect(await sent(p, d, { channel: 1, action: 'on' })).toEqual([['light1/set', { action: 'on' }]]);
    d.channels = []; // no lines at all
    await d.report(0);
    await waitFor('empty', async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.state.channels.length === 0);
    await refused(p, d, 'bad_channel', { channel: 'all', action: 'stop' }, { channel: 1, action: 'on' });
    expect((await p.call('GET', `/v1/devices/${d.id}`)).body.channels).toBe(2);
  });

  it('blocks missing state and recognizes older reported channels without "cap"', async () => {
    const p = await t.phone('no-cap@example.org');
    const d = await t.device().join(p);
    await online(p, d);
    const shutters = [1, 2].map((n) => [`shutter${n}/set`, { action: 'open' }]);
    await t.db.query('UPDATE device_state SET state = NULL WHERE device_id = $1', [d.id]);
    for (const action of ['open', 'on']) {
      expect(await p.call('POST', `/v1/devices/${d.id}/commands`, { channel: 1, action })).toEqual({
        status: 409, body: { error: 'device_not_ready' },
      });
    }
    expect(d.commands).toEqual([]);

    // Firmware before 3.4 does not say what a channel is. A later one may have kinds unknown today.
    const channels = [{ ch: 1, position: 5 }, { ch: 3, cap: 'fan' }, { ch: 2, position: 5 }];
    await d.send({ rev: 1000, channels });
    await waitFor('state', async () => order((await p.call('GET', `/v1/devices/${d.id}`)).body.state) === '1 undefined, 3 fan, 2 undefined');
    expect(await sent(p, d, { channel: 'all', action: 'open' })).toEqual(shutters);
    await refused(p, d, 'bad_channel', { channel: 1, action: 'on' }, { channel: 3, action: 'on' }, { channel: 3, action: 'open' });
  });

  it('has up to 32 channels, with long names in any language', async () => {
    const p = await t.phone('many@example.org');
    const d = t.device();
    for (const channels of [0, 33]) expect(await d.bind(await d.token(p), { channels })).toEqual({ status: 400, body: { error: 'bad_request', fields: ['channels'] } });
    await d.join(p, { channels: 32 });
    expect((await p.call('GET', `/v1/devices/${d.id}`)).body).toMatchObject({ type: 'smart_home', channels: 32 });

    // The longest message there is, with the highest number first.
    const reported = (n: number, name: string) =>
      Array.from({ length: n }, (_, i) => ({ ch: n - i, name, cap: 'cover', state: 'stopped', position: 100, estimated: false, positionKnown: false, motion: 'opening', target: 100, source: 'physical' }));
    const stored = async () => (await p.call('GET', `/v1/devices/${d.id}`)).body.state?.channels;
    for (const [i, name] of ['ש'.repeat(48), 'م'.repeat(48), '😀'.repeat(48)].entries()) {
      await d.send({ rev: 2 ** 32 + i, device: d.id, type: 'smart_home', fw: '3.5.0', channels: reported(32, name) });
      await waitFor(name, async () => (await stored())?.[0]?.name === name);
      expect(await stored()).toEqual(reported(32, name));
    }
    expect(await sent(p, d, { channel: 32, action: 'open' })).toEqual([['shutter32/set', { action: 'open' }]]);
    await d.send({ rev: 2 ** 32 + 10, channels: reported(33, 'x') }); // no controller has that many
    await sleep(200);
    expect(await stored()).toHaveLength(32);
  });
});
