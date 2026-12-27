import type { Queryable } from '../../database/database.js';

export type User = { id: string; email: string; createdAt: Date; emailVerified: boolean };

// undefined: the e-mail is taken.
export async function insert(q: Queryable, email: string, passwordHash: string) {
  const { rows } = await q.query<{ id: string }>(
    'INSERT INTO users (email, password_hash) VALUES ($1, $2) ON CONFLICT DO NOTHING RETURNING id',
    [email, passwordHash],
  );
  return rows[0]?.id;
}

export async function find(q: Queryable, id: string) {
  const { rows } = await q.query<User>(
    'SELECT id, email, created_at AS "createdAt", email_verified_at IS NOT NULL AS "emailVerified" FROM users WHERE id = $1',
    [id],
  );
  return rows[0];
}

export async function findLogin(q: Queryable, email: string) {
  const { rows } = await q.query<{ id: string; passwordHash: string }>(
    'SELECT id, password_hash AS "passwordHash" FROM users WHERE lower(email) = $1',
    [email],
  );
  return rows[0];
}

export async function passwordHash(q: Queryable, id: string, lock = false) {
  const { rows } = await q.query<{ hash: string }>(`SELECT password_hash AS hash FROM users WHERE id = $1${lock ? ' FOR UPDATE' : ''}`, [id]);
  return rows[0]?.hash;
}

export async function setPasswordHash(q: Queryable, id: string, hash: string, oldHash: string) {
  const { rowCount } = await q.query(
    `UPDATE users SET password_hash = $2, reset_hash = NULL, reset_expires_at = NULL,
       verification_hash = NULL, verification_expires_at = NULL WHERE id = $1 AND password_hash = $3`,
    [id, hash, oldHash],
  );
  return rowCount === 1;
}

export async function requestVerification(q: Queryable, id: string, hash: Buffer, seconds: number) {
  const { rows } = await q.query<{ email: string }>(
    `UPDATE users SET verification_hash = $2, verification_expires_at = now() + make_interval(secs => $3)
     WHERE id = $1 AND email_verified_at IS NULL RETURNING email`,
    [id, hash, seconds],
  );
  return rows[0]?.email;
}

export async function verifyEmail(q: Queryable, id: string, hash: Buffer) {
  const { rowCount } = await q.query(
    `UPDATE users SET email_verified_at = now(), verification_hash = NULL, verification_expires_at = NULL
     WHERE id = $1 AND verification_hash = $2 AND verification_expires_at > now()`,
    [id, hash],
  );
  return rowCount === 1;
}

export async function requestPasswordReset(q: Queryable, email: string, hash: Buffer, seconds: number) {
  const { rows } = await q.query<{ email: string }>(
    `UPDATE users SET reset_hash = $2, reset_expires_at = now() + make_interval(secs => $3)
     WHERE lower(email) = $1 AND email_verified_at IS NOT NULL RETURNING email`,
    [email, hash, seconds],
  );
  return rows[0]?.email;
}

export async function resetTokenValid(q: Queryable, hash: Buffer) {
  const { rowCount } = await q.query('SELECT 1 FROM users WHERE reset_hash = $1 AND reset_expires_at > now()', [hash]);
  return rowCount === 1;
}

export async function resetPassword(q: Queryable, hash: Buffer, passwordHash: string) {
  const { rows } = await q.query<{ id: string }>(
    `UPDATE users SET password_hash = $2, reset_hash = NULL, reset_expires_at = NULL
     WHERE reset_hash = $1 AND reset_expires_at > now() AND email_verified_at IS NOT NULL RETURNING id`,
    [hash, passwordHash],
  );
  return rows[0]?.id;
}

// Sessions, tokens and rooms go with the user.
export async function remove(q: Queryable, id: string) {
  await q.query('DELETE FROM users WHERE id = $1', [id]);
}
