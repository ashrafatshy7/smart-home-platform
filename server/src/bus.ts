// The everyday MQTT connection: stores what devices report, passes it on to the
// owner's phones, and sends commands.
import { EventEmitter } from 'node:events';
import { randomUUID } from 'node:crypto';
import mqtt, { type MqttClient } from 'mqtt';
import { z } from 'zod';

import type { Config } from './config.js';
import type { Db } from './db.js';
import { baseTopic, parseTopic, setTopic } from './topics.js';

const stateMessage = z.object({ rev: z.number().int().nonnegative(), channels: z.array(z.record(z.string(), z.unknown())).max(8) });

export type Update = { userId: string; deviceId: string; online: boolean; state: unknown };
export type Action = { action: 'open' | 'close' | 'stop' } | { action: 'position'; position: number };

export class Bus extends EventEmitter<{ update: [Update] }> {
  private client!: MqttClient;
  private queue: Promise<unknown> = Promise.resolve();

  constructor(
    private readonly db: Db,
    private readonly c: Config,
  ) {
    super();
  }

  async start() {
    this.client = await mqtt.connectAsync(this.c.MQTT_URL, {
      username: this.c.MQTT_API_USER,
      password: this.c.MQTT_API_PASSWORD,
      clientId: `api-${randomUUID()}`,
      ca: this.c.mqttCa,
      rejectUnauthorized: true,
      queueQoSZero: false, // see command()
    });
    this.client.on('error', (e) => console.error('mqtt:', e.message));
    this.client.on('message', (topic, payload) => {
      // One after the other: two reports of a device are never stored in the wrong order.
      this.queue = this.queue.then(() => this.receive(topic, payload)).catch((e: Error) => console.error('mqtt message:', e.message));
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
    for (const what of ['state', 'status'] as const) await this.client.publishAsync(`${baseTopic(deviceId)}/${what}`, '', { retain: true, qos: 1 });
  }

  private async receive(topic: string, payload: Buffer) {
    const t = parseTopic(topic);
    if (!t || payload.length === 0 || payload.length > 8192) return;
    let online: boolean | null = null;
    let rev: number | null = null;
    let state: string | null = null;
    if (t.what === 'status') online = payload.toString() === 'online';
    else {
      let json: unknown;
      try {
        json = JSON.parse(payload.toString());
      } catch {
        return;
      }
      const m = stateMessage.safeParse(json);
      if (!m.success) return;
      rev = m.data.rev;
      state = JSON.stringify({ channels: m.data.channels });
    }
    // Only for a device that belongs to somebody, and never an older state over a newer one.
    const { rows } = await this.db.query<{ owner_id: string; online: boolean; state: unknown }>(
      `INSERT INTO device_state AS s (device_id, online, rev, state)
       SELECT id, coalesce($2, false), coalesce($3, -1), $4::jsonb FROM devices WHERE id = $1 AND owner_id IS NOT NULL
       ON CONFLICT (device_id) DO UPDATE SET
         online = coalesce($2, s.online),
         rev = coalesce($3, s.rev),
         state = coalesce($4::jsonb, s.state),
         updated_at = now()
       WHERE $3::bigint IS NULL OR $3 > s.rev
       RETURNING s.online, s.state, (SELECT owner_id FROM devices WHERE id = $1) AS owner_id`,
      [t.deviceId, online, rev, state],
    );
    const r = rows[0];
    if (r) this.emit('update', { userId: r.owner_id, deviceId: t.deviceId, online: r.online, state: r.state });
  }
}
