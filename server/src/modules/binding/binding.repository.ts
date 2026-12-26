// One-time permission to add one device to one account, stored as a hash.
import type { Queryable } from '../../database/database.js';

export async function insertToken(q: Queryable, hash: Buffer, userId: string, deviceId: string, minutes: number) {
  await q.query(
    'INSERT INTO bind_tokens (token_hash, user_id, device_id, expires_at) VALUES ($1, $2, $3, now() + make_interval(mins => $4))',
    [hash, userId, deviceId, minutes],
  );
}

// The user it belongs to; undefined: unknown, for another device, expired or used.
export async function useToken(q: Queryable, hash: Buffer, deviceId: string) {
  const { rows } = await q.query<{ userId: string }>(
    `UPDATE bind_tokens SET used_at = now()
      WHERE token_hash = $1 AND device_id = $2 AND used_at IS NULL AND expires_at > now() RETURNING user_id AS "userId"`,
    [hash, deviceId],
  );
  return rows[0]?.userId;
}

export async function deleteExpired(q: Queryable) {
  await q.query('DELETE FROM bind_tokens WHERE expires_at < now()');
}
