// Everything here is an attack: somebody tries to reach a device that is not theirs.
import { randomUUID } from 'node:crypto';
import { setTimeout as sleep } from 'node:timers/promises';
import mqtt, { type IClientOptions } from 'mqtt';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { type Device, type Phone, startTest, type Test, waitFor } from './support/harness.js';

let t: Test;
let victim: Phone;
let thief: Phone;
let device: Device; // the victim's
let own: Device; // the thief's own, with valid access to the broker
beforeAll(async () => {
  t = await startTest();
  victim = await t.phone('victim@example.org');
  thief = await t.phone('thief@example.org');
  device = await t.device().join(victim);
  own = await t.device().join(thief);
  await waitFor('online', async () => (await victim.call('GET', `/v1/devices/${device.id}`)).body.online);
});
afterAll(() => t.stop());

const rejected = (url: string, o: IClientOptions) =>
  mqtt.connectAsync(url, { reconnectPeriod: 0, connectTimeout: 2000, ...o }, false).then(
    (c) => c.endAsync(true).then(() => 'connected'),
    () => 'refused',
  );

describe('through the server', () => {
  it("answers for somebody else's device exactly as for one that does not exist", async () => {
    const before = await victim.call('GET', `/v1/devices/${device.id}`);
    const attempts: [string, string, unknown?][] = [
      ['GET', ''],
      ['PATCH', '', { name: 'mine' }],
      ['DELETE', ''],
      ['POST', '/commands', { channel: 1, action: 'open' }],
      ['POST', '/commands', { channel: 1, action: 'on' }],
    ];
    for (const [method, rest, body] of attempts) {
      const foreign = await thief.call(method, `/v1/devices/${device.id}${rest}`, body);
      const missing = await thief.call(method, `/v1/devices/C6-00000000${rest}`, body);
      expect(foreign).toEqual({ status: 404, body: { error: 'not_found' } });
      expect(foreign).toEqual(missing);
    }
    await sleep(200);
    expect(device.commands).toEqual([]);
    expect(await victim.call('GET', `/v1/devices/${device.id}`)).toEqual(before);
    expect((await thief.call('GET', '/v1/devices')).body.devices.map((d: any) => d.id)).toEqual([own.id]);
  });

  it("keeps rooms apart, and does not accept somebody else's room", async () => {
    const room = (await victim.call('POST', '/v1/rooms', { name: 'Safe' })).body;
    expect((await thief.call('GET', '/v1/rooms')).body.rooms).toEqual([]);
    expect((await thief.call('PATCH', `/v1/rooms/${room.id}`, { name: 'x' })).status).toBe(404);
    expect((await thief.call('DELETE', `/v1/rooms/${room.id}`)).status).toBe(404);
    expect((await thief.call('PATCH', `/v1/devices/${own.id}`, { roomId: room.id })).body).toEqual({ error: 'unknown_room' });
  });

  it("sends live updates only to the owner's phones", async () => {
    const [v, s] = [await victim.live(), await thief.live()];
    await device.report(33);
    await waitFor('victim', () => v.messages.some((m) => m.deviceId === device.id));
    await own.report(44);
    await waitFor('thief', () => s.messages.some((m) => m.deviceId === own.id));
    expect(s.messages.some((m) => m.deviceId === device.id)).toBe(false);
    expect(v.messages.some((m) => m.deviceId === own.id)).toBe(false);
    v.ws.close();
    s.ws.close();
  });

  it('cannot take over a device that has an owner', async () => {
    const token = () => device.token(thief);
    // Even with the device in the hand: it stays with its owner until they remove it.
    expect(await device.bind(await token())).toEqual({ status: 409, body: { error: 'already_owned' } });
    // Pretending to be the device, without its secret.
    expect(await device.bind(await token(), { deviceKey: 'a'.repeat(64) })).toEqual({ status: 403, body: { error: 'unknown_device' } });
    expect(device.client!.connected).toBe(true);
    expect((await victim.call('GET', '/v1/devices')).body.devices).toHaveLength(1);
  });

  it('accepts a bind token once, and only for minutes', async () => {
    const d = t.device();
    const bindToken = await d.token(thief);
    expect((await d.bind('x'.repeat(43))).body).toEqual({ error: 'bad_bind_token' });
    expect((await d.bind(bindToken)).status).toBe(201);
    expect((await d.bind(bindToken)).body).toEqual({ error: 'bad_bind_token' });
    const late = await d.token(thief);
    await t.db.query("UPDATE bind_tokens SET expires_at = now() - interval '1 second' WHERE used_at IS NULL");
    expect((await d.bind(late)).body).toEqual({ error: 'bad_bind_token' });
  });
});

describe('a bind token seen in the home network', () => {
  it('is worth nothing for another device', async () => {
    const mine = t.device(); // the thief wants it to appear in the victim's account
    const d = t.device();
    const token = await d.token(victim);
    expect((await mine.bind(token)).body).toEqual({ error: 'bad_bind_token' });
    expect((await d.bind(token)).status).toBe(201); // and the attempt does not use it up
    await victim.call('DELETE', `/v1/devices/${d.id}`);
  });
});

describe('directly at the MQTT broker', () => {
  it('refuses everybody without an account, a wrong password and an unencrypted connection', async () => {
    const { MQTT_URL: url, mqttCa: ca } = t.c;
    expect(await rejected(url, own.options({ clientId: own.id, username: own.id }))).toBe('connected'); // the check itself works
    expect(await rejected(url, { ca })).toBe('refused');
    expect(await rejected(url, own.options({ username: device.id, clientId: device.id }))).toBe('refused');
    expect(await rejected(url.replace('mqtts:', 'mqtt:'), own.options())).toBe('refused');
    await own.connect(); // the first line replaced its connection
  });

  it('is not trusted by a client that does not know its certificate', async () => {
    expect(await rejected(t.c.MQTT_URL, own.options({ ca: undefined }))).toBe('refused');
  });

  it("cannot read, control or fake another device with a device's own access", async () => {
    const spy = own.client!;
    const got: string[] = [];
    spy.on('message', (topic) => got.push(topic));
    const base = device.mqtt.baseTopic;
    for (const topic of ['#', '+/#', 'devices/#', 'devices/+/state', `${base}/#`, `${base}/state`, `${base}/+/set`, '$SYS/#', '$CONTROL/#'])
      await spy.subscribeAsync(topic, { qos: 1 }).catch(() => undefined);
    await spy.publishAsync(`${base}/shutter1/set`, '{"action":"open","id":"evil"}', { qos: 1 }).catch(() => undefined);
    await spy.publishAsync(`${base}/light1/set`, '{"action":"on","id":"evil"}', { qos: 1 }).catch(() => undefined);
    await spy.publishAsync(`${base}/cmd`, 'restart', { qos: 1 }).catch(() => undefined);
    await spy.publishAsync(`${base}/state`, JSON.stringify({ rev: 9e9, channels: [] }), { qos: 1, retain: true }).catch(() => undefined);
    await spy.publishAsync(`${base}/status`, 'offline', { qos: 1, retain: true }).catch(() => undefined);
    await device.report(21);
    await victim.call('POST', `/v1/devices/${device.id}/commands`, { channel: 1, action: 'stop' });
    await waitFor("the owner's command", () => device.commands.length > 0);
    await waitFor("the thief's own topic still works", async () => {
      await thief.call('POST', `/v1/devices/${own.id}/commands`, { channel: 1, action: 'stop' });
      return got.length;
    });
    await sleep(300);
    expect(got.filter((topic) => !topic.startsWith(own.mqtt.baseTopic))).toEqual([]);
    expect(device.commands.map((c) => c.action)).toEqual(['stop']);
    expect((await victim.call('GET', `/v1/devices/${device.id}`)).body).toMatchObject({ online: true, state: { channels: [{ position: 21 }, { position: 21 }] } });
  });

  it('cannot throw another device out by using its client ID', async () => {
    let dropped = false;
    device.client!.once('close', () => (dropped = true));
    expect(await rejected(t.c.MQTT_URL, own.options({ clientId: device.id }))).toBe('refused');
    await sleep(200);
    expect(dropped).toBe(false);
  });

  it("cannot manage accounts, neither with a device's access nor with the server's everyday one", async () => {
    const make = (username: string) => JSON.stringify({ commands: [{ command: 'createClient', username, password: 'x'.repeat(20) }] });
    const api = await mqtt.connectAsync(t.c.MQTT_URL, { username: t.c.mqttApi.user, password: t.c.mqttApi.password, ca: t.c.mqttCa, reconnectPeriod: 0 });
    for (const [i, client] of [own.client!, api].entries()) {
      const username = `evil-${i}-${randomUUID()}`;
      await client.publishAsync('$CONTROL/dynamic-security/v1', make(username), { qos: 1 }).catch(() => undefined);
      await sleep(200);
      expect(await rejected(t.c.MQTT_URL, { ca: t.c.mqttCa, username, password: 'x'.repeat(20) })).toBe('refused');
    }
    await api.endAsync(true);
    if (!own.client!.connected) await own.connect();
  });
});

describe('after a device changed hands', () => {
  it('locks out the old access at once, and shows the new owner nothing old', async () => {
    const seller = await t.phone('seller@example.org');
    const buyer = await t.phone('buyer@example.org');
    const d = await t.device().join(seller);
    await d.report(88);
    await waitFor('state', async () => (await seller.call('GET', `/v1/devices/${d.id}`)).body.state?.channels[0].position === 88);
    const old = d.options();
    expect((await seller.call('DELETE', `/v1/devices/${d.id}`)).status).toBe(204);
    await waitFor('disconnected', () => !d.client!.connected);
    expect(await rejected(t.c.MQTT_URL, old)).toBe('refused');

    const r = await d.bind(await d.token(buyer));
    d.mqtt = r.body.mqtt;
    expect(await rejected(t.c.MQTT_URL, old)).toBe('refused');
    const left: string[] = [];
    const c = await mqtt.connectAsync(t.c.MQTT_URL, d.options());
    c.on('message', (topic, _p, packet) => packet.retain && left.push(topic));
    await c.subscribeAsync(`${d.mqtt.baseTopic}/+/set`);
    await sleep(200);
    await c.endAsync(true);
    expect(left).toEqual([]);
    expect((await buyer.call('GET', `/v1/devices/${d.id}`)).body).toMatchObject({ online: false, state: null });
    expect((await seller.call('GET', `/v1/devices/${d.id}`)).status).toBe(404);
  });
});
