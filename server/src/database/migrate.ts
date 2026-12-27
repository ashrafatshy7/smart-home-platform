import { readdir, readFile } from 'node:fs/promises';

import { type Database, transaction } from './database.js';

// Runs every new file of migrations/ once, in order.
export async function migrate(db: Database, dir = new URL('../../migrations/', import.meta.url)) {
  await transaction(db, async (tx) => {
    // Schema changes may outlast an interactive request.
    await tx.query("SET LOCAL statement_timeout = '60s'");
    await tx.query('SELECT pg_advisory_xact_lock(7260126)'); // one server at a time
    await tx.query('CREATE TABLE IF NOT EXISTS migrations (name text PRIMARY KEY, applied_at timestamptz NOT NULL DEFAULT now())');
    const { rows } = await tx.query<{ name: string }>('SELECT name FROM migrations');
    const done = new Set(rows.map((r) => r.name));
    for (const name of (await readdir(dir)).filter((f) => f.endsWith('.sql')).sort()) {
      if (done.has(name)) continue;
      const migration = { text: await readFile(new URL(name, dir), 'utf8'), query_timeout: 65_000 };
      await tx.query(migration);
      await tx.query('INSERT INTO migrations (name) VALUES ($1)', [name]);
    }
  });
}
