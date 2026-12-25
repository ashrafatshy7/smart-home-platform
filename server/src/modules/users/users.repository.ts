import type { Queryable } from '../../database/database.js';

export type User = { id: string; email: string; createdAt: Date };

// undefined: the e-mail is taken.
export async function insert(q: Queryable, email: string, passwordHash: string) {
  const { rows } = await q.query<{ id: string }>(
    'INSERT INTO users (email, password_hash) VALUES ($1, $2) ON CONFLICT DO NOTHING RETURNING id',
    [email, passwordHash],
  );
  return rows[0]?.id;
}

export async function find(q: Queryable, id: string) {
  const { rows } = await q.query<User>('SELECT id, email, created_at AS "createdAt" FROM users WHERE id = $1', [id]);
  return rows[0];
}

export async function findLogin(q: Queryable, email: string) {
  const { rows } = await q.query<{ id: string; passwordHash: string }>(
    'SELECT id, password_hash AS "passwordHash" FROM users WHERE lower(email) = $1',
    [email],
  );
  return rows[0];
}

export async function passwordHash(q: Queryable, id: string) {
  const { rows } = await q.query<{ hash: string }>('SELECT password_hash AS hash FROM users WHERE id = $1', [id]);
  return rows[0]?.hash;
}

export async function setPasswordHash(q: Queryable, id: string, hash: string) {
  await q.query('UPDATE users SET password_hash = $2 WHERE id = $1', [id, hash]);
}

// Sessions, tokens and rooms go with the user.
export async function remove(q: Queryable, id: string) {
  await q.query('DELETE FROM users WHERE id = $1', [id]);
}
