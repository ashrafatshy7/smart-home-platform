// Sessions (one per signed-in phone) and their refresh tokens, stored as hashes.
import type { Queryable } from '../../database/database.js';

// A password change/reset may have finished while scrypt was running. Lock the
// matching user until commit, so a concurrent reset also revokes this session.
export async function insertSession(q: Queryable, userId: string, clientName: string, passwordHash: string) {
  const { rows } = await q.query<{ id: string }>(
    `INSERT INTO sessions (user_id, client_name)
      SELECT id, $2 FROM users WHERE id = $1 AND password_hash = $3 FOR SHARE
      RETURNING id`,
    [userId, clientName, passwordHash],
  );
  return rows[0]?.id;
}

export const ACTIVE_SESSION = 'SELECT user_id FROM sessions WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL';

export async function sessionIsActive(q: Queryable, sessionId: string, userId: string) {
  const { rowCount } = await q.query(ACTIVE_SESSION, [sessionId, userId]);
  return rowCount === 1;
}

export async function revokeSession(q: Queryable, sessionId: string) {
  await q.query('UPDATE sessions SET revoked_at = now() WHERE id = $1', [sessionId]);
}

export async function revokeSessions(q: Queryable, userId: string, keepSession?: string) {
  await q.query('UPDATE sessions SET revoked_at = now() WHERE user_id = $1 AND id IS DISTINCT FROM $2 AND revoked_at IS NULL', [userId, keepSession ?? null]);
}

export async function insertRefreshToken(q: Queryable, hash: Buffer, sessionId: string, days: number) {
  await q.query('INSERT INTO refresh_tokens (token_hash, session_id, expires_at) VALUES ($1, $2, now() + make_interval(days => $3))', [
    hash,
    sessionId,
    days,
  ]);
}

// Locks it until the transaction ends. undefined: unknown, expired or signed out.
export async function lockRefreshToken(q: Queryable, hash: Buffer, graceSeconds: number) {
  const { rows } = await q.query<{ sessionId: string; userId: string; usedAt: Date | null; replay: boolean }>(
    `SELECT t.session_id AS "sessionId", s.user_id AS "userId", t.used_at AS "usedAt",
            t.used_at IS NOT NULL AND t.used_at + make_interval(secs => $2) < clock_timestamp() AS replay
       FROM refresh_tokens t JOIN sessions s ON s.id = t.session_id
      WHERE t.token_hash = $1 AND t.expires_at > now() AND s.revoked_at IS NULL FOR UPDATE`,
    [hash, graceSeconds],
  );
  return rows[0];
}

export async function rotateRefreshToken(q: Queryable, hash: Buffer, next: Buffer, days: number) {
  const { rows } = await q.query<{ usedAt: Date }>(
    `WITH previous AS (
       UPDATE refresh_tokens SET used_at = clock_timestamp() WHERE token_hash = $1 AND used_at IS NULL
       RETURNING session_id, used_at
     )
     INSERT INTO refresh_tokens (token_hash, session_id, expires_at)
     SELECT $2, session_id, used_at + make_interval(days => $3) FROM previous
     RETURNING (SELECT used_at FROM previous) AS "usedAt"`,
    [hash, next, days],
  );
  return rows[0]!.usedAt;
}

export async function isCurrentRefreshToken(q: Queryable, sessionId: string, hash: Buffer) {
  const { rowCount } = await q.query(
    'SELECT 1 FROM refresh_tokens WHERE token_hash = $1 AND session_id = $2 AND used_at IS NULL AND expires_at > now()',
    [hash, sessionId],
  );
  return rowCount === 1;
}

export async function deleteExpired(q: Queryable) {
  await q.query('DELETE FROM refresh_tokens WHERE expires_at < now()');
  await q.query(
    `DELETE FROM sessions s WHERE s.revoked_at < now() - interval '1 day'
        OR (s.created_at < now() - interval '1 day' AND NOT EXISTS (SELECT 1 FROM refresh_tokens t WHERE t.session_id = s.id))`,
  );
}
