// Devices and their last known state. devices.owner_id is the one place that says
// who may reach a device, and every query made for a user names the owner.
import type { Queryable } from '../../database/database.js';
import { ACTIVE_SESSION } from '../auth/auth.repository.js';
import type { Identity } from '../auth/auth.service.js';
import type { Room } from '../rooms/rooms.repository.js';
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

const FIELDS = `d.id, d.name, d.icon, d.favorite, d.room_id AS "roomId", d.type, d.channels, d.firmware,
    coalesce(s.online, false) AS online, s.state, s.updated_at AS "updatedAt"`;
const RELEASE = `UPDATE devices SET owner_id = NULL, room_id = NULL, name = '', icon = 'blinds', favorite = true, bound_at = NULL`;

// Keep the session on the left: zero rows means revoked, a NULL id means no
// matching device. Filtering by owner in ON keeps foreign and missing ids alike.
const OWNED = `FROM (${ACTIVE_SESSION}) a
  LEFT JOIN devices d ON d.owner_id = a.user_id AND d.mqtt_pending IS NULL`;
const STATE = 'LEFT JOIN device_state s ON s.device_id = d.id';

// Independent aggregates avoid a rooms × devices product. One statement also
// gives both lists the same database snapshot during a room move or removal.
export async function home(q: Queryable, who: Identity) {
  type DeviceJSON = Omit<Device, 'updatedAt'> & { updatedAt: string | null };
  const { rows } = await q.query<{ rooms: Room[]; devices: DeviceJSON[] }>(
    `SELECT
       ARRAY(SELECT row_to_json(room) FROM (
         SELECT id, name, icon, position FROM rooms WHERE user_id = a.user_id ORDER BY position, name
       ) room) AS rooms,
       ARRAY(SELECT row_to_json(device) FROM (
         SELECT ${FIELDS} FROM devices d ${STATE}
         WHERE d.owner_id = a.user_id AND d.mqtt_pending IS NULL ORDER BY d.bound_at, d.id
       ) device) AS devices
     FROM (${ACTIVE_SESSION}) a`,
    [who.sessionId, who.userId],
  );
  return rows[0];
}

export async function readOwned(q: Queryable, who: Identity, id?: string) {
  const { rows } = await q.query<Device>(
    `SELECT ${FIELDS} ${OWNED} ${id === undefined ? '' : 'AND d.id = $3'} ${STATE} ORDER BY d.bound_at, d.id`,
    id === undefined ? [who.sessionId, who.userId] : [who.sessionId, who.userId, id],
  );
  if (!rows.length) return undefined;
  return rows[0]!.id === null ? [] : rows;
}

export type Target = { id: string | null; online: boolean; firmware: string; channels: { ch: unknown; cap?: unknown }[] | null };

export async function commandTarget(q: Queryable, who: Identity, id: string) {
  const { rows } = await q.query<Target>(
    `SELECT d.id, d.firmware, coalesce(s.online, false) AS online,
       CASE WHEN jsonb_typeof(s.state->'channels') = 'array' THEN
         (SELECT coalesce(jsonb_agg(jsonb_build_object('ch', c->'ch') ||
            CASE WHEN c ? 'cap' THEN jsonb_build_object('cap', c->'cap') ELSE '{}'::jsonb END ORDER BY ord), '[]'::jsonb)
          FROM jsonb_array_elements(s.state->'channels') WITH ORDINALITY AS channel(c, ord))
       END AS channels
     ${OWNED} AND d.id = $3 ${STATE}`,
    [who.sessionId, who.userId, id],
  );
  return rows[0];
}

export async function updateOwned(q: Queryable, userId: string, id: string, d: DeviceChanges) {
  const { rows } = await q.query<Device & { validRoom: boolean }>(
    `WITH valid AS (
       SELECT $7::uuid IS NULL OR EXISTS (
         SELECT 1 FROM rooms WHERE id = $7 AND user_id = $2 FOR KEY SHARE
       ) AS ok
     ), updated AS (
       UPDATE devices SET name = coalesce($3, name), icon = coalesce($4, icon), favorite = coalesce($5, favorite),
         room_id = CASE WHEN $6 THEN $7 ELSE room_id END
       WHERE id = $1 AND owner_id = $2 AND mqtt_pending IS NULL AND (SELECT ok FROM valid)
       RETURNING *
     )
     SELECT ${FIELDS}, valid.ok AS "validRoom" FROM valid LEFT JOIN updated d ON true ${STATE}`,
    [id, userId, d.name, d.icon, d.favorite, d.roomId !== undefined, d.roomId ?? null],
  );
  const { validRoom, ...device } = rows[0]!;
  return { validRoom, device: device.id === null ? undefined : device };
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

// A queued connectivity change is independent of the reported revision. Never
// accept stale channels or firmware just because a status was coalesced with them.
type StateReport = { online?: boolean; rev?: number; state?: unknown; firmware?: string; channels?: number };

export async function saveState(q: Queryable, id: string, r: StateReport) {
  const { rows } = await q.query<{ ownerId: string; online: boolean; state: unknown; metadataChanged: boolean; stale: boolean }>(
    `WITH target AS MATERIALIZED (
       SELECT d.id, d.owner_id, d.channels, d.firmware, coalesce(s.rev, -1) AS rev
       FROM devices d LEFT JOIN device_state s ON s.device_id = d.id
       WHERE d.id = $1 AND owner_id IS NOT NULL AND mqtt_pending IS NULL FOR NO KEY UPDATE OF d
     ), saved AS (
       INSERT INTO device_state AS s (device_id, online, rev, state)
       SELECT id, coalesce($2, false), coalesce($3::bigint, -1), $4::jsonb FROM target
       ON CONFLICT (device_id) DO UPDATE SET
         online = CASE WHEN $3::bigint < s.rev OR ($3 = s.rev AND $4 IS DISTINCT FROM s.state)
                       THEN false ELSE coalesce($2, s.online) END,
         rev = greatest(s.rev, excluded.rev),
         state = CASE WHEN excluded.rev > s.rev THEN excluded.state ELSE s.state END,
         updated_at = now()
       WHERE $2 IS NOT NULL OR excluded.rev > s.rev
       RETURNING s.online, s.state, s.rev
     ), metadata AS (
       UPDATE devices d SET firmware = coalesce($5::text, t.firmware), channels = coalesce($6::smallint, t.channels)
       FROM target t WHERE d.id = t.id AND $3::bigint > t.rev
         AND (t.firmware <> $5 OR t.channels <> $6)
       RETURNING d.id
     )
     SELECT t.owner_id AS "ownerId", s.online, s.state,
            ($3::bigint IS NOT NULL AND ($3 < s.rev OR $4 IS DISTINCT FROM s.state)) AS stale,
            EXISTS (SELECT 1 FROM metadata) AS "metadataChanged"
       FROM target t CROSS JOIN saved s`,
    [id, r.online ?? null, r.rev ?? null, r.state === undefined ? null : JSON.stringify(r.state), r.firmware ?? null, r.channels ?? null],
  );
  return rows[0];
}

export async function deleteState(q: Queryable, ids: string[]) {
  await q.query('DELETE FROM device_state WHERE device_id = ANY($1)', [ids]);
}
