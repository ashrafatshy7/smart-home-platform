// The everyday MQTT connection: hands on what devices report, and sends commands.
import { randomUUID } from 'node:crypto';
import mqtt, { type MqttClient } from 'mqtt';
import { z } from 'zod';

import type { Config } from '../config/config.js';
import { baseTopic, parseTopic, setTopic } from './topics.js';

const stateMessage = z.object({
  rev: z.number().int().nonnegative(),
  channels: z.array(z.record(z.string(), z.unknown())).max(8),
  fw: z.string().min(1).max(20).optional().catch(undefined), // a strange version does not hold up the shutters
});

// A device says that it is (not) connected, or what its shutters do.
export type Report =
  | { deviceId: string; online: boolean }
  | { deviceId: string; rev: number; state: { channels: Record<string, unknown>[] }; firmware?: string };
export type Action = { action: 'open' | 'close' | 'stop' } | { action: 'position'; position: number };

export class Bus {
  private client!: MqttClient;
  private queue: Promise<unknown> = Promise.resolve();

  constructor(private readonly c: Config) {}

  async start(onReport: (r: Report) => Promise<void>) {
    this.client = await mqtt.connectAsync(this.c.MQTT_URL, {
      username: this.c.mqttApi.user,
      password: this.c.mqttApi.password,
      clientId: `api-${randomUUID()}`,
      ca: this.c.mqttCa,
      rejectUnauthorized: true,
      queueQoSZero: false, // see command()
    });
    this.client.on('error', (e) => console.error('mqtt:', e.message));
    this.client.on('message', (topic, payload) => {
      const report = parseReport(topic, payload);
      if (!report) return;
      // One after the other: two reports of a device are never handled in the wrong order.
      this.queue = this.queue.then(() => onReport(report)).catch((e: Error) => console.error('mqtt message:', e.message));
    });
    await this.client.subscribeAsync(['devices/+/state', 'devices/+/status'], { qos: 1 });
  }

  async stop() {
    await this.client?.endAsync();
    await this.queue;
  }

  get connected() {
    return this.client?.connected ?? false;
  }

  // Now or never: not retained, and QoS 0 because QoS 1 is sent again after a
  // lost connection. A shutter must not move later, when nobody expects it.
  async command(deviceId: string, channels: number[], a: Action) {
    await Promise.all(
      channels.map((ch) => this.client.publishAsync(setTopic(deviceId, ch), JSON.stringify({ ...a, id: randomUUID() }), { qos: 0 })),
    );
  }

  // Clears what a removed device left on the broker, so its next owner does not see it.
  async forget(deviceId: string) {
    for (const what of ['state', 'status'] as const)
      await this.client.publishAsync(`${baseTopic(deviceId)}/${what}`, '', { retain: true, qos: 1 });
  }
}

// null: not from a device, cleared, or not understandable.
function parseReport(topic: string, payload: Buffer): Report | null {
  const t = parseTopic(topic);
  if (!t || payload.length === 0 || payload.length > 8192) return null;
  if (t.what === 'status') return { deviceId: t.deviceId, online: payload.toString() === 'online' };
  try {
    const { rev, channels, fw } = stateMessage.parse(JSON.parse(payload.toString()));
    return { deviceId: t.deviceId, rev, state: { channels }, firmware: fw };
  } catch {
    return null;
  }
}
