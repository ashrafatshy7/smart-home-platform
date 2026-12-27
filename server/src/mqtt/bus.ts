// The everyday MQTT connection: hands on what devices report, and sends commands.
import { randomUUID } from 'node:crypto';
import mqtt, { type MqttClient } from 'mqtt';
import { z } from 'zod';

import type { Config } from '../config/config.js';
import { ApiError } from '../shared/errors.js';
import { channelNumber, MAX_CHANNELS } from '../shared/schemas.js';
import { CommandTracker } from './commandTracker.js';
import { reconnectAtOnce, reconnectOptions } from './reconnect.js';
import { ReportQueue } from './reportQueue.js';
import { baseTopic, type Kind, parseTopic, setTopic } from './topics.js';

// Enough for a state with MAX_CHANNELS names of 48 characters, in any language.
const MAX_BYTES = 12_288;
const stateMessage = z.object({
  rev: z.number().int().nonnegative(),
  channels: z.array(z.looseObject({ ch: channelNumber, cap: z.string().min(1).optional() })).max(MAX_CHANNELS)
    .refine((channels) => new Set(channels.map((c) => c.ch)).size === channels.length),
  fw: z.string().min(1).max(20).optional().catch(undefined),
});
const ackMessage = z.strictObject({ id: z.uuid(), status: z.enum(['acknowledged', 'completed', 'failed']) });

export type Report =
  | { deviceId: string; online: boolean }
  | { deviceId: string; rev: number; state: { channels: Record<string, unknown>[] }; firmware?: string; channels?: number; online?: boolean };
export type Action = { action: 'open' | 'close' | 'stop' | 'on' | 'off' } | { action: 'position'; position: number };
type Presence = { online: boolean; validState: boolean; ready: boolean; minRev: number };
type SaveReport = (r: Report, isCurrent: () => boolean) => Promise<void | boolean>;

export class Bus {
  private client!: MqttClient;
  private queue?: ReportQueue;
  private active = false;
  private readonly presence = new Map<string, Presence>();
  private readonly observed = new WeakMap<object, Presence>();
  private readonly clearing = new Set<string>();
  private readonly commands = new CommandTracker();
  private publishFailures = 0;
  private invalidReports = 0;

  constructor(private readonly c: Config) {}

  async start(onReport: SaveReport, onDisconnect?: () => void) {
    this.queue = new ReportQueue(Math.floor(this.c.DATABASE_POOL / 2), (r) => this.save(r, onReport));
    this.client = await mqtt.connectAsync(this.c.MQTT_URL, {
      username: this.c.mqttApi.user,
      password: this.c.mqttApi.password,
      clientId: `api-${randomUUID()}`,
      ca: this.c.mqttCa,
      rejectUnauthorized: true,
      queueQoSZero: false,
      ...reconnectOptions,
    });
    this.client.on('error', (e) => console.error('mqtt:', e.message));
    reconnectAtOnce(this.client);
    this.client.on('close', () => {
      const wasActive = this.active;
      this.active = false;
      this.presence.clear();
      this.queue?.clear();
      if (wasActive) onDisconnect?.();
    });
    // MQTT.js can set connected before it has finished replaying its store.
    this.client.on('connect', () => { this.active = true; });
    this.client.on('message', (topic, payload, packet) => this.receive(topic, payload, packet.retain));
    await this.client.subscribeAsync(['devices/+/state', 'devices/+/status', 'devices/+/ack'], { qos: 1 });
    this.active = true;
  }

  async stop() {
    this.active = false;
    await this.client?.endAsync();
    await this.queue?.drained();
  }

  get connected() {
    return this.active && this.client.connected;
  }

  ready(deviceId: string) {
    return this.connected && this.presence.get(deviceId)?.ready === true;
  }

  // Compare across a database read to reject commands crossing a handover.
  readyEpoch(deviceId: string): object | undefined {
    if (this.ready(deviceId)) return this.presence.get(deviceId);
  }

  metrics() {
    return {
      ...this.queue?.metrics(), ...this.commands.metrics(),
      publishFailures: this.publishFailures, invalidReports: this.invalidReports,
    };
  }

  commandStatus(userId: string, deviceId: string, commandId: string) {
    return this.commands.result(userId, deviceId, commandId);
  }

  // No waiting for other commands (including STOP), no offline queue and no
  // retries. A successful write is only "sent". Only the controller can confirm it.
  async command(deviceId: string, kind: Kind, channels: number[], a: Action, userId: string, deadline: number) {
    const { commandId, channels: parts } = this.commands.begin(userId, deviceId, channels);
    try {
      const writes = parts.map(async ({ id, channel }) => {
        if (!Number.isFinite(deadline) || Date.now() >= deadline) throw new ApiError(504, 'command_expired');
        if (!this.ready(deviceId)) throw new ApiError(409, 'device_offline');
        const stream = this.client.stream;
        if (!stream.writable || stream.writableNeedDrain) throw new ApiError(503, 'broker_busy');
        await this.client.publishAsync(setTopic(deviceId, kind, channel), JSON.stringify({ ...a, id }), { qos: 0, retain: false });
      });
      await bounded(Promise.all(writes), deadline - Date.now(), new ApiError(504, 'command_timeout'));
      return commandId;
    } catch (e) {
      this.publishFailures++;
      this.commands.remove(commandId);
      throw e instanceof ApiError ? e : new ApiError(503, 'broker_unavailable');
    }
  }

  async invalidate(deviceId: string) {
    this.presence.delete(deviceId);
    this.commands.forget(deviceId);
    await this.queue?.forget(deviceId);
  }

  // Called after revoking the old account.
  async forget(deviceId: string) {
    this.clearing.add(deviceId);
    const pending = new Set<number>();
    try {
      await this.invalidate(deviceId);
      if (!this.connected) throw new Error('MQTT disconnected during handover');
      const topics = ['state', 'status', 'ack'].map((what) => `${baseTopic(deviceId)}/${what}`);
      const writes = topics.map(async (topic) => {
        const sent = this.client.publishAsync(topic, '', { retain: true, qos: 1 });
        const id = this.client.getLastMessageId();
        pending.add(id);
        await sent;
        pending.delete(id);
      });
      await bounded(Promise.all(writes), 5000, new Error('MQTT handover timed out'));
    } finally {
      // A failed cleanup must not replay later over the next owner's reports.
      for (const id of pending) this.client.removeOutgoingMessage(id);
      this.clearing.delete(deviceId);
    }
  }

  private receive(topic: string, payload: Buffer, retained: boolean) {
    const parsed = parseTopic(topic);
    if (!parsed || this.clearing.has(parsed.deviceId)) return;
    const { deviceId, what } = parsed;
    if (what === 'ack') {
      if (retained || payload.length > 256) return;
      const result = ackMessage.safeParse(json(payload));
      if (result.success) this.commands.acknowledge(deviceId, result.data.id, result.data.status);
      return;
    }

    let p = this.presence.get(deviceId);
    if (!p) {
      if (!payload.length) return; // cleared retained message of a removed account
      p = { online: false, validState: false, ready: false, minRev: 0 };
      this.presence.set(deviceId, p);
    }
    if (what === 'status' && payload.length === 6 && payload.toString() === 'online') {
      p.online = true;
      this.queue!.add({ deviceId, online: true });
      return;
    }
    if (what === 'state') {
      const body = payload.length <= MAX_BYTES ? json(payload) : null;
      const result = stateMessage.safeParse(body);
      if (result.success) {
        const { rev, channels, fw } = result.data;
        if (rev < p.minRev) return;
        const highest = Math.max(0, ...channels.map((c) => c.ch)) || undefined;
        const state = { channels };
        this.observed.set(state, p);
        this.queue!.add({ deviceId, rev, state, firmware: fw, channels: highest });
        return;
      }
      // A replay of an older good map cannot clear a newer malformed one.
      if (body && typeof body === 'object' && 'rev' in body && typeof body.rev === 'number' && Number.isSafeInteger(body.rev)) {
        p.minRev = Math.max(p.minRev, body.rev);
      }
      this.invalidReports++;
    }

    // Offline or malformed channel data invalidates the map immediately, even
    // if the database is busy. An older write cannot re-enable this device.
    this.presence.set(deviceId, { online: what === 'state' && p.online, validState: false, ready: false, minRev: p.minRev });
    this.queue!.add({ deviceId, online: false });
  }

  private async save(report: Report, handle: SaveReport) {
    const p = this.presence.get(report.deviceId);
    if (!p) return;
    const fresh = 'rev' in report && this.observed.get(report.state) === p;
    // Wait for both messages on this MQTT connection, in either order. A
    // retained state with the same revision as the DB is normal on reconnect.
    const online = p.online && (fresh || (p.validState && report.online === true));
    try {
      const stateOnly = fresh && p.validState && report.online === undefined;
      const accepted = await handle(stateOnly ? report : { ...report, online }, () => this.presence.get(report.deviceId) === p);
      if (accepted === false && !stateOnly) {
        p.ready = p.validState = false;
        return;
      }
      if (fresh) p.validState = true;
      if (!stateOnly) p.ready = online;
    } catch (e) {
      p.ready = p.validState = false;
      throw e;
    }
  }
}

function json(payload: Buffer): unknown {
  try {
    return JSON.parse(payload.toString());
  } catch {
    return null;
  }
}

async function bounded(work: Promise<unknown>, ms: number, error: Error) {
  let timer: NodeJS.Timeout | undefined;
  const timeout = new Promise<never>((_, reject) => {
    timer = setTimeout(() => reject(error), Math.max(1, ms));
  });
  try {
    await Promise.race([work, timeout]);
  } finally {
    clearTimeout(timer);
  }
}
