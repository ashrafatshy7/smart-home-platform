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

// Serialize the final assignment of an owner with deletion of that account.
export async function lockOwner(q: Queryable, userId: string) {
  const { rowCount } = await q.query('SELECT id FROM users WHERE id = $1 FOR UPDATE', [userId]);
  return rowCount === 1;
}

export async function queueCleanup(q: Queryable, ids: string[], operation: string) {
  const { rowCount } = await q.query(
    'UPDATE devices SET mqtt_pending = $2 WHERE id = ANY($1) AND mqtt_pending IS NULL',
    [ids, operation],
  );
  return rowCount === ids.length;
}

export async function finishCleanup(q: Queryable, id: string, operation: string) {
  const { rowCount } = await q.query(
    'UPDATE devices SET mqtt_pending = NULL WHERE id = $1 AND mqtt_pending = $2',
    [id, operation],
  );
  return rowCount === 1;
}

export async function pendingCleanups(q: Queryable) {
  const { rows } = await q.query<{ id: string; operation: string }>(
    'SELECT id, mqtt_pending AS operation FROM devices WHERE mqtt_pending IS NOT NULL',
  );
  return rows;
}

export async function stillPending(q: Queryable, id: string, operation: string) {
  const { rowCount } = await q.query('SELECT 1 FROM devices WHERE id = $1 AND mqtt_pending = $2', [id, operation]);
  return rowCount === 1;
}

export async function legacyRoles(q: Queryable) {
  const { rows } = await q.query<{ id: string }>('SELECT id FROM devices WHERE mqtt_acl_version = 0');
  return rows.map((r) => r.id);
}

export async function markRestricted(q: Queryable, ids: string[]) {
  await q.query('UPDATE devices SET mqtt_acl_version = 1 WHERE id = ANY($1)', [ids]);
}
