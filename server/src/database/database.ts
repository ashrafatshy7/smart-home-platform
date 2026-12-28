import pg from 'pg';

import { type Config, isLocalHost } from '../config/config.js';

const REOPEN_MS = 1000;

export type Database = pg.Pool;
// What a repository needs: the database itself, or a transaction in it.
export interface Queryable {
  query<R extends pg.QueryResultRow = pg.QueryResultRow>(text: string, values?: unknown[]): Promise<pg.QueryResult<R>>;
}

export function openDatabase(c: Config): Database {
  // Only a development database on this same computer may be reached without
  // encryption. Everywhere else the server's certificate is checked, and the
  // address cannot switch that off (?sslmode=… would win over the option below).
  const plain = c.APP_ENV === 'development' && isLocalHost(c.DATABASE_URL);
  const url = new URL(c.DATABASE_URL);
  for (const k of [...url.searchParams.keys()]) if (/ssl|libpq/i.test(k)) url.searchParams.delete(k);
  const db = new pg.Pool({
    connectionString: url.href,
    ssl: plain ? false : { rejectUnauthorized: true, ca: c.databaseCa },
    max: c.DATABASE_POOL,
    connectionTimeoutMillis: 3000,
    statement_timeout: 5000,
    lock_timeout: 2000,
    query_timeout: 7000,
    idle_in_transaction_session_timeout: 15000,
    // One connection always stays open. Opening one takes about half a second, and
    // after a quiet time every command had to wait for that.
    min: 1,
    // Finds out by itself when that connection was lost without a word (the
    // router, a computer that slept). The pool drops it, and reopenAtOnce() opens a new one.
    keepAlive: true,
    keepAliveInitialDelayMillis: 10_000,
  });
  db.on('error', (e) => console.error('database:', e.message));
  reopenAtOnce(db);
  return db;
}

// The pool itself opens a connection only when a query needs one. After a lost one
// this tries at once, then every second, so the next command does not have to wait.
export function reopenAtOnce(db: Pick<Database, 'on' | 'query' | 'ending'>) {
  let trying = false;
  const attempt = async () => {
    if (db.ending) return;
    try {
      await db.query('SELECT 1');
      trying = false;
    } catch {
      setTimeout(() => void attempt(), REOPEN_MS).unref();
    }
  };
  db.on('error', () => {
    if (trying) return;
    trying = true;
    void attempt();
  });
}

// Everything in `fn` happens, or nothing.
export async function transaction<T>(db: Database, fn: (tx: pg.PoolClient) => Promise<T>): Promise<T> {
  const tx = await db.connect();
  let discard = false;
  // The pool listens for errors only while it holds the connection. Without this, one
  // lost between two queries would end the whole program.
  const lost = (e: Error) => {
    discard = true;
    console.error('database:', e.message);
  };
  tx.on('error', lost);
  try {
    await tx.query('BEGIN');
    const v = await fn(tx);
    await tx.query('COMMIT');
    return v;
  } catch (e) {
    await tx.query('ROLLBACK').catch(() => { discard = true; });
    throw e;
  } finally {
    tx.off('error', lost);
    tx.release(discard);
  }
}
