import { EventEmitter } from 'node:events';
import { setImmediate as turn } from 'node:timers/promises';
import mqtt, { type MqttClient } from 'mqtt';
import { afterEach, describe, expect, it, vi } from 'vitest';

import type { Config } from '../src/config/config.js';
import { Bus, type Report } from '../src/mqtt/bus.js';
import { CommandTracker } from '../src/mqtt/commandTracker.js';

vi.mock('mqtt', () => ({ default: { connectAsync: vi.fn() } }));
afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
});
const device = 'C6-ABCDEF12';
const owner = 'owner';
const state = { rev: 1, channels: [{ ch: 1, cap: 'cover' }, { ch: 2, cap: 'cover' }] };

async function setup(save: (r: Report) => Promise<void | boolean> = async () => {}) {
  const stream = { writable: true, writableNeedDrain: false };
  let nextId = 0;
  const publish = vi.fn(async (_topic: string, _payload: string, _opts: object) => {});
  const client = Object.assign(new EventEmitter(), {
    connected: true, stream, publishAsync: publish, subscribeAsync: vi.fn(),
    getLastMessageId: () => ++nextId, removeOutgoingMessage: vi.fn(),
    endAsync: async () => client.emit('close'),
  });
  vi.mocked(mqtt.connectAsync).mockResolvedValueOnce(client as unknown as MqttClient);
  const bus = new Bus({ DATABASE_POOL: 2, MQTT_URL: 'mqtts://broker.example', mqttApi: {} } as Config);
  const disconnect = vi.fn();
  const updates: Report[] = [];
  await bus.start(async (report, isCurrent) => {
    const accepted = await save(report);
    if (isCurrent()) updates.push(report);
    return accepted;
  }, disconnect);
  const message = (what: string, body: unknown, retained = false, id = device) =>
    client.emit('message', `devices/${id}/${what}`, Buffer.from(typeof body === 'string' ? body : JSON.stringify(body)), { retain: retained });
  const connect = async (rev = 1) => {
    message('status', 'online', true);
    message('state', { ...state, rev }, true);
    await turn();
  };
  const command = (channels = [1], ms = 1000) => bus.command(device, 'shutter', channels, { action: 'stop' }, owner, Date.now() + ms);
  return { bus, client, stream, updates, message, connect, command, disconnect, publish };
}

describe('command readiness', () => {
  it('requires a state and an online status for each connection and handles either order', async () => {
    const t = await setup();
    expect(mqtt.connectAsync).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({ queueQoSZero: false }));
    t.message('status', 'online');
    await turn();
    expect(t.bus.ready(device)).toBe(false);
    await expect(t.command()).rejects.toMatchObject({ status: 409 });
    t.message('state', state);
    await turn();
    expect(t.bus.ready(device)).toBe(true);
    const epoch = t.bus.readyEpoch(device);
    t.client.emit('close');
    expect(t.disconnect).toHaveBeenCalledOnce();
    expect(t.bus.ready(device)).toBe(false);
    t.client.emit('connect');
    t.message('state', state, true);
    await turn();
    expect(t.bus.ready(device)).toBe(false);
    t.message('status', 'online', true);
    await turn();
    expect(t.bus.ready(device)).toBe(true);
    expect(t.bus.readyEpoch(device)).not.toBe(epoch);
    t.message('status', 'offline');
    expect(t.bus.ready(device)).toBe(false);
    await turn();
    expect(t.updates.at(-1)).toMatchObject({ online: false });
    await t.bus.stop();
    expect(t.disconnect).toHaveBeenCalledOnce();
  });

  it('does not trust duplicate, missing, or out-of-bounds channel numbers, or malformed reports', async () => {
    const t = await setup();
    let rev = 1;
    for (const channels of [[{ ch: 1 }, { ch: 1 }], [{}], [{ ch: 33 }], [{ ch: 0 }], [{ ch: 1, cap: null }]]) {
      await t.connect(rev);
      expect(t.bus.ready(device)).toBe(true);
      t.message('state', { rev: ++rev, channels });
      expect(t.bus.ready(device)).toBe(false);
      await turn();
      expect(t.updates.at(-1)).toMatchObject({ online: false });
    }
    expect(t.bus.metrics().invalidReports).toBe(5);
    t.message('state', state);
    await turn();
    expect(t.bus.ready(device)).toBe(false);
    t.message('state', { ...state, rev: ++rev });
    await turn();
    expect(t.bus.ready(device)).toBe(true);
    t.message('state', 'bad JSON');
    expect(t.bus.ready(device)).toBe(false);
  });

  it('prevents an old save restoring readiness after its connection closed', async () => {
    let resume!: () => void;
    const wait = new Promise<void>((done) => { resume = done; });
    const t = await setup(async (r) => { if (r.online) await wait; });
    await t.connect();
    expect(t.bus.ready(device)).toBe(false);
    t.client.emit('close');
    t.client.emit('connect');
    resume();
    await turn();
    expect(t.bus.ready(device)).toBe(false);
    expect(t.updates.some((r) => r.online === true)).toBe(false);
    t.message('status', 'online');
    await turn();
    expect(t.bus.ready(device)).toBe(false);
  });

  it('keeps a stale retained map offline when the database already knows a newer revision', async () => {
    const t = await setup(async (r) => !('rev' in r) || r.rev >= 10);
    await t.connect(9);
    expect(t.bus.ready(device)).toBe(false);
    t.message('status', 'online', true);
    await turn();
    expect(t.bus.ready(device)).toBe(false);
    t.message('state', { ...state, rev: 10 }, true);
    await turn();
    expect(t.bus.ready(device)).toBe(true);
  });

  it('fails closed after a database failure, recovers on valid new data', async () => {
    vi.spyOn(console, 'error').mockImplementation(() => {});
    let failed = false;
    const t = await setup(async (r) => {
      if ('rev' in r && !failed) {
        failed = true;
        throw new Error('database down');
      }
    });
    await t.connect();
    expect(t.bus.ready(device)).toBe(false);
    expect(t.bus.metrics().reportFailures).toBe(1);
    t.message('state', state);
    await turn();
    expect(t.bus.ready(device)).toBe(true);
  });
});

describe('command lifecycle', () => {
  it('never queues, retries, or publishes expired commands and times out stalled sends', async () => {
    const t = await setup();
    await t.connect();
    await expect(t.command([1], -1)).rejects.toMatchObject({ status: 504, code: 'command_expired' });
    t.stream.writableNeedDrain = true;
    await expect(t.command()).rejects.toMatchObject({ status: 503 });
    expect(t.publish).not.toHaveBeenCalled();
    t.stream.writableNeedDrain = false;
    t.publish.mockImplementationOnce(() => new Promise<void>(() => {}));
    await expect(t.command([1], 25)).rejects.toMatchObject({ status: 504, code: 'command_timeout' });
    expect(t.publish).toHaveBeenCalledOnce();
    expect(t.bus.metrics()).toMatchObject({ publishFailures: 3, trackedCommands: 0 });
  });

  it('correlates per-channel outcomes with the reporting device, only after explicit non-retained ACKs', async () => {
    const t = await setup();
    await t.connect();
    const commandId = await t.command([1, 2]);
    const get = () => t.bus.commandStatus(owner, device, commandId)!;
    expect(t.bus.commandStatus('other', device, commandId)).toBeUndefined();
    expect(t.bus.commandStatus(owner, 'C6-FFFFFFFF', commandId)).toBeUndefined();
    expect(t.publish).toHaveBeenCalledTimes(2);
    const [first, second] = t.publish.mock.calls.map(([topic, message, opts], i) => {
      expect(topic).toBe(`devices/${device}/shutter${i + 1}/set`);
      expect(opts).toEqual({ qos: 0, retain: false });
      return JSON.parse(message).id;
    });
    expect(first).not.toBe(second);
    t.message('ack', { id: first, status: 'completed' }, false, 'C6-FFFFFFFF');
    t.message('ack', { id: first, status: 'completed' }, true);
    t.message('ack', { id: second, status: 'bogus' });
    t.message('state', { ...state, rev: 2 });
    expect(get().status).toBe('sent');
    t.message('ack', { id: first, status: 'completed' });
    t.message('ack', { id: first, status: 'failed' });
    t.message('ack', { id: second, status: 'acknowledged' });
    expect(get().status).toBe('acknowledged');
    t.message('ack', { id: second, status: 'completed' });
    expect(get().status).toBe('completed');
    await t.bus.forget(device);
    expect(t.bus.ready(device)).toBe(false);
    expect(get()).toBeUndefined();
    expect(t.publish.mock.calls.slice(2)).toEqual(['state', 'status', 'ack'].map((s) => [`devices/${device}/${s}`, '', { qos: 1, retain: true }]));
  });

  it('removes stalled QoS 1 clears from the reconnect store during handover', async () => {
    const t = await setup();
    await t.connect();
    vi.useFakeTimers();
    t.publish.mockImplementationOnce(() => new Promise<void>(() => {}));
    const forgotten = expect(t.bus.forget(device)).rejects.toThrow(/timed out/);
    await vi.advanceTimersByTimeAsync(5000);
    await forgotten;
    expect(t.client.removeOutgoingMessage).toHaveBeenCalledExactlyOnceWith(1);
    expect(t.bus.ready(device)).toBe(false);
  });

  it('expires without synthesizing a success and bounds stored history', () => {
    vi.useFakeTimers();
    const tracker = new CommandTracker();
    const { commandId } = tracker.begin(owner, device, [1]);
    const get = () => tracker.result(owner, device, commandId);
    vi.advanceTimersByTime(10_000);
    tracker.acknowledge(device, commandId, 'completed');
    expect(get()?.status).toBe('timeout');
    vi.advanceTimersByTime(290_000);
    expect(get()).toBeUndefined();
    const batch = tracker.begin(owner, device, [1, 2]);
    tracker.acknowledge(device, batch.channels[0]!.id, 'failed');
    expect(tracker.result(owner, device, batch.commandId)?.status).toBe('failed');
    for (let i = 0; i < 256; i++) tracker.begin(owner, device, Array.from({ length: 32 }, (_, j) => j + 1));
    expect(tracker.result(owner, device, batch.commandId)).toBeUndefined();
    expect(tracker.metrics().evictedCommands).toBe(1);
  });
});
