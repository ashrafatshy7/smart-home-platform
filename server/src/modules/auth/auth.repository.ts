// Sessions (one per signed-in phone) and their refresh tokens, stored as hashes.
import type { Queryable } from '../../database/database.js';

export async function insertSession(q: Queryable, userId: string, clientName: string) {
  const { rows } = await q.query<{ id: string }>('INSERT INTO sessions (user_id, client_name) VALUES ($1, $2) RETURNING id', [
    userId,
    clientName,
  ]);
  return rows[0]!.id;
}

export async function sessionIsActive(q: Queryable, sessionId: unknown, userId: unknown) {
  const { rowCount } = await q.query('SELECT 1 FROM sessions WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL', [sessionId, userId]);
  return rowCount === 1;
}

export async function revokeSession(q: Queryable, sessionId: string) {
  await q.query('UPDATE sessions SET revoked_at = now() WHERE id = $1', [sessionId]);
}

export async function revokeOtherSessions(q: Queryable, userId: string, sessionId: string) {
  await q.query('UPDATE sessions SET revoked_at = now() WHERE user_id = $1 AND id <> $2 AND revoked_at IS NULL', [userId, sessionId]);
}

export async function insertRefreshToken(q: Queryable, hash: Buffer, sessionId: string, days: number) {
  await q.query('INSERT INTO refresh_tokens (token_hash, session_id, expires_at) VALUES ($1, $2, now() + make_interval(days => $3))', [
    hash,
    sessionId,
    days,
  ]);
}

// Locks it until the transaction ends. undefined: unknown, expired or signed out.
export async function lockRefreshToken(q: Queryable, hash: Buffer) {
  const { rows } = await q.query<{ sessionId: string; userId: string; usedAt: Date | null }>(
    `SELECT t.session_id AS "sessionId", s.user_id AS "userId", t.used_at AS "usedAt"
       FROM refresh_tokens t JOIN sessions s ON s.id = t.session_id
      WHERE t.token_hash = $1 AND t.expires_at > now() AND s.revoked_at IS NULL FOR UPDATE`,
    [hash],
  );
  return rows[0];
}

export async function markRefreshTokenUsed(q: Queryable, hash: Buffer) {
  await q.query('UPDATE refresh_tokens SET used_at = coalesce(used_at, now()) WHERE token_hash = $1', [hash]);
}

export async function deleteExpired(q: Queryable) {
  await q.query('DELETE FROM refresh_tokens WHERE expires_at < now()');
  await q.query(
    `DELETE FROM sessions s WHERE s.revoked_at < now() - interval '1 day'
        OR (s.created_at < now() - interval '1 day' AND NOT EXISTS (SELECT 1 FROM refresh_tokens t WHERE t.session_id = s.id))`,
  );
}
