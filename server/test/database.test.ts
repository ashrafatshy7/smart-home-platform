import { X509Certificate } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { loadConfig } from '../src/config/config.js';
import { openDatabase } from '../src/database/database.js';
import { MAX_CHANNELS } from '../src/shared/schemas.js';
import { startTest, type Test } from './support/harness.js';

const supabase = (url: string) =>
  loadConfig({ APP_ENV: 'development', DATABASE_URL: url, MQTT_URL: 'mqtts://m.test', MQTT_USER: 'u', MQTT_PASSWORD: 'long enough', JWT_SECRET: 'z'.repeat(32) });
const POOLER = 'postgresql://postgres.abcdefgh:secret123@aws-0-eu-central-1.pooler.supabase.com:5432/postgres';

describe('a Supabase address', () => {
  it("is used encrypted, with Supabase's certificate authorities", async () => {
    for (const url of [POOLER, `${POOLER}?sslmode=disable`, 'postgresql://postgres:x@db.abcdefgh.supabase.co:5432/postgres']) {
      const db = openDatabase(supabase(url));
      expect(db.options.ssl).toMatchObject({ rejectUnauthorized: true, ca: expect.stringContaining('BEGIN CERTIFICATE') });
      await db.end();
    }
    const other = supabase('postgresql://u:p@supabase.com.evil.test/postgres');
    expect(other.databaseCa).toBeUndefined();
  });

  it('has certificate authorities that are valid for years', () => {
    const all = readFileSync('certs/supabase-ca.crt', 'utf8').match(/-----BEGIN[^]+?END CERTIFICATE-----/g)!.map((pem) => new X509Certificate(pem));
    expect(all).toHaveLength(2);
    for (const c of all) {
      expect(c.subject).toContain('Supabase Root');
      expect(c.verify(c.publicKey)).toBe(true);
      expect(c.validToDate.getTime()).toBeGreaterThan(Date.now() + 365 * 864e5);
    }
  });

  it('is refused while the password is still missing', () => {
    expect(() => supabase(POOLER.replace('secret123', '[YOUR-PASSWORD]'))).toThrow(/YOUR-PASSWORD/);
  });
});

describe('the tables', () => {
  let t: Test;
  beforeAll(async () => void (t = await startTest()));
  afterAll(() => t.stop());

  it('are all closed to everybody but this server', async () => {
    const { rows } = await t.db.query(
      "SELECT relname FROM pg_class WHERE relnamespace = 'public'::regnamespace AND relkind IN ('r', 'p') AND NOT relrowsecurity",
    );
    expect(rows).toEqual([]);
  });

  it('have the same limit for channel numbers as the server', async () => {
    const add = (id: string, channels: number) => t.db.query("INSERT INTO devices (id, key_hash, channels) VALUES ($1, '', $2) RETURNING type", [id, channels]);
    for (const n of [0, MAX_CHANNELS + 1]) await expect(add('C6-000000FF', n)).rejects.toThrow(/devices_channels_check/);
    expect((await add('C6-000000FF', MAX_CHANNELS)).rows).toEqual([{ type: 'smart_home' }]);
  });

  it("show nothing over Supabase's Data API, even with every permission", async () => {
    await t.phone('private@example.org');
    const c = await t.db.connect();
    try {
      // The roles that the Data API works with, as Supabase sets them up.
      for (const r of ['anon', 'authenticated']) {
        await c.query(`DO $$ BEGIN CREATE ROLE ${r} NOLOGIN; EXCEPTION WHEN duplicate_object THEN NULL; END $$`);
        await c.query(`GRANT ALL ON ALL TABLES IN SCHEMA public TO ${r}`);
      }
      await c.query('SET ROLE anon');
      expect((await c.query('SELECT * FROM users')).rows).toEqual([]);
      expect((await c.query('UPDATE users SET password_hash = $1', ['x'])).rowCount).toBe(0);
      await expect(c.query("INSERT INTO rooms (user_id, name) VALUES (gen_random_uuid(), 'x')")).rejects.toThrow(/row-level security/);
      await c.query('RESET ROLE');
      expect((await c.query('SELECT * FROM users')).rows).toHaveLength(1);

      // And the migration takes the permissions away as well.
      await c.query(readFileSync('migrations/003_private_tables.sql', 'utf8'));
      await c.query('SET ROLE authenticated');
      await expect(c.query('SELECT * FROM users')).rejects.toThrow(/permission denied/);
      await c.query('RESET ROLE');
    } finally {
      c.release();
    }
  });
});
