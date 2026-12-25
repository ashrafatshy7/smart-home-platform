import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { type Config, loadConfig } from '../src/config.js';
import { openDb } from '../src/db.js';
import { baseConfig, startTest, type Test } from './harness.js';

const good = {
  APP_ENV: 'production',
  PUBLIC_URL: 'https://api.shutters.test',
  DATABASE_URL: 'postgres://u:p@db.shutters.test/smarthome',
  MQTT_URL: 'mqtts://mqtt.shutters.test:8883',
  MQTT_USER: 'admin',
  MQTT_PASSWORD: 'x'.repeat(32),
  JWT_SECRET: 'z'.repeat(64),
};

describe('production settings', () => {
  it('accepts a complete setup', () =>
    expect(loadConfig(good)).toMatchObject({ allowUnregisteredDevices: false, trustProxy: 1 }));

  it.each([
    ['PUBLIC_URL', 'http://api.shutters.test'],
    ['PUBLIC_URL', ''],
    ['MQTT_URL', 'mqtt://mqtt.shutters.test:1883'],
    ['MQTT_URL', ''],
    ['MQTT_USER', ''],
    ['MQTT_PASSWORD', 'short'],
    ['JWT_SECRET', 'short'],
    ['JWT_SECRET', undefined],
    ['DATABASE_URL', ''],
    ['TRUST_PROXY', '0'],
  ])('does not start with %s=%s', (key, value) => {
    expect(() => loadConfig({ ...good, [key]: value })).toThrow(key);
  });

  it('never shows a secret in the error', () => {
    try {
      loadConfig({ ...good, JWT_SECRET: 'tooshort-secret', MQTT_URL: 'mqtt://user:hunter2@x' });
    } catch (e) {
      expect(String(e)).not.toMatch(/tooshort-secret|hunter2/);
    }
  });

  it.each(['', '?sslmode=disable', '?sslmode=no-verify', '?ssl=false', '?uselibpqcompat=true&sslmode=require'])(
    'does not talk to a database without a trusted certificate (%s)',
    async (query) => {
      const db = openDb({ ...baseConfig(), APP_ENV: 'production', DATABASE_URL: baseConfig().DATABASE_URL + query });
      await expect(db.query('SELECT 1')).rejects.toThrow(/SSL|certificate/i);
      await db.end();
    },
  );

  it('encrypts a development database too, unless it is on this computer', async () => {
    const db = openDb({ ...baseConfig(), DATABASE_URL: 'postgres://u:p@db.shutters.test/x?sslmode=disable' });
    expect(db.options.ssl).toMatchObject({ rejectUnauthorized: true });
    await db.end();
  });
});

describe('a server that is reached over HTTPS and knows its factory devices', () => {
  let t: Test;
  const strict: Partial<Config> = { PUBLIC_URL: 'https://api.shutters.test', allowUnregisteredDevices: false };
  beforeAll(async () => void (t = await startTest(strict)));
  afterAll(() => t.stop());

  it('refuses a request that came over plain HTTP', async () => {
    const url = `http://localhost:${t.port}/v1/auth/login`;
    for (const headers of [{}, { 'x-forwarded-proto': 'http' }] as Record<string, string>[]) {
      const r = await fetch(url, { method: 'POST', headers });
      expect([r.status, await r.json()]).toEqual([403, { error: 'https_required' }]);
    }
  });

  it('accepts only devices from the factory list, with their own secret', async () => {
    const p = await t.phone('factory@example.org');
    const d = t.device();
    const token = () => d.token(p);
    expect(await d.bind(await token())).toEqual({ status: 403, body: { error: 'unknown_device' } });
    await t.db.query('INSERT INTO devices (id, key_hash) VALUES ($1, $2)', [d.id, d.keyHash]);
    expect((await d.bind(await token(), { deviceKey: 'b'.repeat(64) })).body).toEqual({ error: 'unknown_device' });
    expect((await d.bind(await token())).status).toBe(201);
  });
});
