// Runs the real server against a real PostgreSQL and Mosquitto (dynamic security
// plugin), named in .env.test. Never your development or production servers: the
// tests create and delete databases and broker accounts.
import { randomBytes } from 'node:crypto';
import { setTimeout as sleep } from 'node:timers/promises';
import { readFileSync } from 'node:fs';
import { parseEnv } from 'node:util';
import mqtt, { type IClientOptions, type MqttClient } from 'mqtt';
import pg from 'pg';
import { WebSocket } from 'ws';

import { type Config, loadConfig } from '../../src/config/config.js';
import { BrokerAdmin } from '../../src/mqtt/brokerAdmin.js';
import { Bus } from '../../src/mqtt/bus.js';
import { startServer } from '../../src/server.js';
import { sha256 } from '../../src/shared/crypto.js';

// Never inherit a production database URL, broker or mail webhook from the shell.
const testEnv = parseEnv(readFileSync(process.env.SERVER_TEST_ENV_FILE ?? '.env.test', 'utf8'));
export const baseConfig = () => loadConfig(testEnv);
export const password = 'correct horse battery';
let addresses = 0;

export async function waitFor<T>(what: string, fn: () => T | Promise<T>, ms = 5000): Promise<NonNullable<T>> {
  const end = Date.now() + ms;
  for (;;) {
    const v = await fn();
    if (v) return v;
    if (Date.now() > end) throw new Error(`timeout: ${what}`);
    await sleep(20);
  }
}

export async function startTest(overrides: Partial<Config> = {}) {
  const base = baseConfig();
  const name = `smarthome_test_${randomBytes(6).toString('hex')}`;
  const admin = new pg.Client(base.DATABASE_URL);
  await admin.connect();
  await admin.query(`CREATE DATABASE ${name}`);
  const url = new URL(base.DATABASE_URL);
  url.pathname = name;
  // TRUST_PROXY lets every test phone have an address of its own (rate limits).
  const c: Config = { ...base, TRUST_PROXY: 1, ...overrides, DATABASE_URL: url.href, PORT: 0 };
  const server = await startServer(c);
  const db = new pg.Pool({ connectionString: url.href });
  const devices: Device[] = [];

  const api = async (method: string, path: string, body?: unknown, token?: string, ip = `10.0.0.${++addresses % 250}`) => {
    const r = await fetch(`http://localhost:${server.port}${path}`, {
      method,
      headers: { 'content-type': 'application/json', 'x-forwarded-for': ip, 'x-forwarded-proto': 'https', ...(token ? { authorization: `Bearer ${token}` } : {}) },
      ...(body === undefined ? {} : { body: JSON.stringify(body) }),
    });
    const text = await r.text();
    return { status: r.status, body: text && r.headers.get('content-type')?.includes('json') ? JSON.parse(text) : text || null };
  };

  const t = {
    c,
    port: server.port,
    db,
    api,
    // A phone that is signed in.
    async phone(email: string, kind: 'register' | 'login' = 'register') {
      const r = await api('POST', `/v1/auth/${kind}`, { email, password });
      if (!r.body.accessToken) throw new Error(`${kind}: ${JSON.stringify(r)}`);
      const phone = {
        token: r.body.accessToken as string,
        refreshToken: r.body.refreshToken as string,
        call: (method: string, path: string, body?: unknown) => api(method, path, body, phone.token),
        live: () => openLive(server.port, phone.token),
      };
      return phone;
    },
    // A controller fresh from the box.
    device() {
      const d = new Device(c, api);
      devices.push(d);
      return d;
    },
    async stop() {
      for (const d of devices) await d.client?.endAsync(true);
      // Leave nothing of the test on the isolated test broker.
      const { rows } = await db.query('SELECT id FROM devices');
      const broker = new BrokerAdmin(c);
      const bus = new Bus(c);
      await broker.start();
      await bus.start(async () => undefined);
      for (const { id } of rows) {
        await broker.removeDevice(id);
        await bus.forget(id);
      }
      await bus.stop();
      await broker.stop();
      await server.stop();
      await db.end();
      // The last connections close a moment after end().
      await waitFor('database deleted', () => admin.query(`DROP DATABASE ${name}`).then(() => true, () => false));
      await admin.end();
    },
  };
  return t;
}
export type Test = Awaited<ReturnType<typeof startTest>>;
export type Phone = Awaited<ReturnType<Test['phone']>>;

export async function openLive(port: number, token: string) {
  const ws = new WebSocket(`ws://localhost:${port}/v1/live`);
  const messages: { type: string; deviceId?: string; online?: boolean; state?: any }[] = [];
  let closed = 0;
  ws.on('message', (d) => messages.push(JSON.parse(d.toString())));
  ws.on('close', (code) => (closed = code));
  await new Promise((r, x) => ws.once('open', r).once('error', x));
  ws.send(JSON.stringify({ type: 'auth', token }));
  await waitFor('live answer', () => messages.length || closed);
  return { ws, messages, closed: () => closed };
}

// Speaks like the firmware: the same topics, messages and last will.
export class Device {
  readonly id = `C6-${randomBytes(4).toString('hex').toUpperCase()}`;
  readonly key = randomBytes(32).toString('hex');
  readonly commands: { topic: string; action: string; position?: number; id: string }[] = [];
  mqtt!: { url: string; clientId: string; username: string; password: string; baseTopic: string };
  client?: MqttClient;
  firmware = '3.2.0';
  channels = [1, 2]; // in the order of the sketch
  lights: number[] = []; // which of them are lights
  private rev = 100;

  constructor(
    private readonly c: Config,
    private readonly api: (m: string, p: string, b?: unknown) => Promise<{ status: number; body: any }>,
  ) {}

  get keyHash() {
    return sha256(this.key);
  }

  // What the app asks for while it is connected to this device.
  async token(phone: Phone): Promise<string> {
    return (await phone.call('POST', '/v1/devices/bind-token', { deviceId: this.id })).body.bindToken;
  }

  bind(bindToken: string, extra: object = {}) {
    return this.api('POST', '/v1/bind', { deviceId: this.id, deviceKey: this.key, bindToken, name: 'Salon', firmware: this.firmware, ...extra });
  }

  options(more: IClientOptions = {}): IClientOptions {
    const { clientId, username, password } = this.mqtt;
    return { clientId, username, password, ca: this.c.mqttCa, reconnectPeriod: 0, connectTimeout: 3000, ...more };
  }

  // Added by the phone's owner at home, then connected to the cloud.
  async join(phone: Phone, extra: object = {}) {
    const r = await this.bind(await this.token(phone), extra);
    if (r.status !== 201) throw new Error(`bind: ${JSON.stringify(r)}`);
    this.mqtt = r.body.mqtt;
    await this.connect();
    return this;
  }

  async connect() {
    const base = this.mqtt.baseTopic;
    this.client = await mqtt.connectAsync(this.c.MQTT_URL, this.options({ will: { topic: `${base}/status`, payload: Buffer.from('offline'), qos: 1, retain: true } }));
    this.client.on('message', (topic, p) => this.commands.push({ topic: topic.slice(base.length + 1), ...JSON.parse(p.toString()) }));
    await this.client.subscribeAsync(`${base}/+/set`, { qos: 1 });
    await this.client.publishAsync(`${base}/status`, 'online', { qos: 1, retain: true });
    await this.report(0);
  }

  // The lights are on at every position but 0.
  async report(position: number, rev = ++this.rev) {
    const channels = this.channels.map((ch) =>
      this.lights.includes(ch)
        ? { ch, name: `Light ${ch}`, cap: 'onoff', on: position > 0, source: 'app' }
        : { ch, name: `Shutter ${ch}`, cap: 'cover', state: 'stopped', position, estimated: true, motion: 'idle', source: 'app' },
    );
    await this.send({ rev, device: this.id, type: 'dual_shutter', fw: this.firmware, channels });
  }

  async send(m: object) {
    await this.client!.publishAsync(`${this.mqtt.baseTopic}/state`, JSON.stringify(m), { qos: 1, retain: true });
  }
}
