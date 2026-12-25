import { readdir, readFile } from 'node:fs/promises';
import pg from 'pg';

import { type Config, isLocalHost } from './config.js';

export type Db = pg.Pool;
export type Tx = pg.PoolClient;

export function openDb(c: Config): Db {
  // Only a development database on this same computer may be reached without
  // encryption. Everywhere else the server's certificate is checked, and the
  // address cannot switch that off (?sslmode=… would win over the option below).
  const plain = c.APP_ENV === 'development' && isLocalHost(c.DATABASE_URL);
  const url = new URL(c.DATABASE_URL);
  for (const k of [...url.searchParams.keys()]) if (/ssl|libpq/i.test(k)) url.searchParams.delete(k);
  return new pg.Pool({
    connectionString: url.href,
    ssl: plain ? false : { rejectUnauthorized: true, ca: c.databaseCa },
    max: 10,
  });
}

// Removes what has expired: used-up tokens and sessions nobody can use any more.
export async function cleanUp(db: Db) {
  await db.query('DELETE FROM bind_tokens WHERE expires_at < now()');
  await db.query('DELETE FROM refresh_tokens WHERE expires_at < now()');
  await db.query(
    `DELETE FROM sessions s WHERE s.revoked_at < now() - interval '1 day'
        OR (s.created_at < now() - interval '1 day' AND NOT EXISTS (SELECT 1 FROM refresh_tokens t WHERE t.session_id = s.id))`,
  );
}

export async function transaction<T>(db: Db, fn: (tx: Tx) => Promise<T>): Promise<T> {
  const tx = await db.connect();
  try {
    await tx.query('BEGIN');
    const v = await fn(tx);
    await tx.query('COMMIT');
    return v;
  } catch (e) {
    await tx.query('ROLLBACK').catch(() => undefined);
    throw e;
  } finally {
    tx.release();
  }
}

// Runs every new file of migrations/ once, in order.
export async function migrate(db: Db, dir = new URL('../migrations/', import.meta.url)) {
  await transaction(db, async (tx) => {
    await tx.query('SELECT pg_advisory_xact_lock(7260126)'); // one server at a time
    await tx.query('CREATE TABLE IF NOT EXISTS migrations (name text PRIMARY KEY, applied_at timestamptz NOT NULL DEFAULT now())');
    const { rows } = await tx.query<{ name: string }>('SELECT name FROM migrations');
    const done = new Set(rows.map((r) => r.name));
    for (const name of (await readdir(dir)).filter((f) => f.endsWith('.sql')).sort()) {
      if (done.has(name)) continue;
      await tx.query(await readFile(new URL(name, dir), 'utf8'));
      await tx.query('INSERT INTO migrations (name) VALUES ($1)', [name]);
    }
  });
}
