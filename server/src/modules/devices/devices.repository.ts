// Devices and their last known state. devices.owner_id is the one place that says
// who may reach a device, and every query made for a user names the owner.
import type { Queryable } from '../../database/database.js';
import type { DeviceChanges } from './devices.schema.js';

export type Device = {
  id: string;
  name: string;
  icon: string;
  favorite: boolean;
  roomId: string | null;
  type: string;
  channels: number; // the highest number in use
  firmware: string;
  online: boolean;
  state: { channels: Record<string, unknown>[] } | null; // as reported: the order is the one to show
  updatedAt: Date | null;
};

const SELECT = `SELECT d.id, d.name, d.icon, d.favorite, d.room_id AS "roomId", d.type, d.channels, d.firmware,
    coalesce(s.online, false) AS online, s.state, s.updated_at AS "updatedAt"
  FROM devices d LEFT JOIN device_state s ON s.device_id = d.id`;
const RELEASE = `UPDATE devices SET owner_id = NULL, room_id = NULL, name = '', icon = 'blinds', favorite = true, bound_at = NULL`;

export async function listOwned(q: Queryable, userId: string) {
  const { rows } = await q.query<Device>(`${SELECT} WHERE d.owner_id = $1 ORDER BY d.bound_at, d.id`, [userId]);
  return rows;
}

export async function findOwned(q: Queryable, userId: string, id: string) {
  const { rows } = await q.query<Device>(`${SELECT} WHERE d.id = $1 AND d.owner_id = $2`, [id, userId]);
  return rows[0];
}

export async function updateOwned(q: Queryable, userId: string, id: string, d: DeviceChanges) {
  const { rowCount } = await q.query(
    `UPDATE devices SET name = coalesce($3, name), icon = coalesce($4, icon), favorite = coalesce($5, favorite),
       room_id = CASE WHEN $6 THEN $7::uuid ELSE room_id END
     WHERE id = $1 AND owner_id = $2`,
    [id, userId, d.name, d.icon, d.favorite, d.roomId !== undefined, d.roomId ?? null],
  );
  return rowCount === 1;
}

export async function releaseOwned(q: Queryable, userId: string, id: string) {
  const { rowCount } = await q.query(`${RELEASE} WHERE id = $1 AND owner_id = $2`, [id, userId]);
  return rowCount === 1;
}

export async function releaseAllOwned(q: Queryable, userId: string) {
  const { rows } = await q.query<{ id: string }>(`${RELEASE} WHERE owner_id = $1 RETURNING id`, [userId]);
  return rows.map((d) => d.id);
}

// ---- joining an account

export async function register(q: Queryable, id: string, keyHash: Buffer) {
  await q.query('INSERT INTO devices (id, key_hash) VALUES ($1, $2) ON CONFLICT DO NOTHING', [id, keyHash]);
}

// Locks it until the transaction ends.
export async function lock(q: Queryable, id: string) {
  const { rows } = await q.query<{ keyHash: Buffer; ownerId: string | null }>(
    'SELECT key_hash AS "keyHash", owner_id AS "ownerId" FROM devices WHERE id = $1 FOR UPDATE',
    [id],
  );
  return rows[0];
}

export async function setOwner(
  q: Queryable,
  id: string,
  userId: string,
  d: { name: string; type: string; channels: number; firmware: string },
) {
  await q.query(
    `UPDATE devices SET owner_id = $2, name = CASE WHEN name = '' THEN $3 ELSE name END, type = $4, channels = $5,
       firmware = $6, bound_at = coalesce(bound_at, now()) WHERE id = $1`,
    [id, userId, d.name, d.type, d.channels, d.firmware],
  );
}

// ---- state

// Only for a device that belongs to somebody, and never an older state over a
// newer one. undefined: nothing was stored.
// $3 needs its type at the first use: next to -1 it would become an integer, which is
// too small for the revision of a device.
export async function saveState(q: Queryable, id: string, r: { online?: boolean; rev?: number; state?: unknown }) {
  const { rows } = await q.query<{ ownerId: string; firmware: string; channels: number; online: boolean; state: unknown }>(
    `INSERT INTO device_state AS s (device_id, online, rev, state)
     SELECT id, coalesce($2, false), coalesce($3::bigint, -1), $4::jsonb FROM devices WHERE id = $1 AND owner_id IS NOT NULL
     ON CONFLICT (device_id) DO UPDATE SET
       online = coalesce($2, s.online),
       rev = coalesce($3, s.rev),
       state = coalesce($4::jsonb, s.state),
       updated_at = now()
     WHERE $3::bigint IS NULL OR $3 > s.rev
     RETURNING s.online, s.state, (SELECT owner_id FROM devices WHERE id = $1) AS "ownerId",
       (SELECT firmware FROM devices WHERE id = $1) AS firmware,
       (SELECT channels FROM devices WHERE id = $1) AS channels`,
    [id, r.online ?? null, r.rev ?? null, r.state === undefined ? null : JSON.stringify(r.state)],
  );
  return rows[0];
}

export async function setReported(q: Queryable, id: string, d: { firmware: string; channels: number }) {
  await q.query('UPDATE devices SET firmware = $2, channels = $3 WHERE id = $1 AND owner_id IS NOT NULL', [id, d.firmware, d.channels]);
}

export async function deleteState(q: Queryable, ids: string[]) {
  await q.query('DELETE FROM device_state WHERE device_id = ANY($1)', [ids]);
}
