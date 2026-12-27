// Every query names the owner.
import type { Queryable } from '../../database/database.js';
import { ACTIVE_SESSION } from '../auth/auth.repository.js';
import type { Identity } from '../auth/auth.service.js';
import type { NewRoom, RoomChanges } from './rooms.schema.js';

export type Room = { id: string; name: string; icon: string; position: number };

export async function list(q: Queryable, who: Identity) {
  const { rows } = await q.query<Room>(
    `SELECT r.id, r.name, r.icon, r.position FROM (${ACTIVE_SESSION}) a
       LEFT JOIN rooms r ON r.user_id = a.user_id ORDER BY r.position, r.name`,
    [who.sessionId, who.userId],
  );
  // No session produces no rows. A valid session without rooms produces a NULL room.
  if (!rows.length) return undefined;
  return rows[0]!.id === null ? [] : rows;
}

// undefined: the user already has `limit` rooms.
export async function insert(q: Queryable, userId: string, r: NewRoom, limit: number) {
  const { rows } = await q.query<Room>(
    `INSERT INTO rooms (user_id, name, icon, position) SELECT $1, $2, $3, $4
      WHERE (SELECT count(*) FROM rooms WHERE user_id = $1) < $5 RETURNING id, name, icon, position`,
    [userId, r.name, r.icon, r.position, limit],
  );
  return rows[0];
}

export async function update(q: Queryable, userId: string, id: string, r: RoomChanges) {
  const { rows } = await q.query<Room>(
    `UPDATE rooms SET name = coalesce($3, name), icon = coalesce($4, icon), position = coalesce($5, position)
      WHERE id = $1 AND user_id = $2 RETURNING id, name, icon, position`,
    [id, userId, r.name, r.icon, r.position],
  );
  return rows[0];
}

export async function remove(q: Queryable, userId: string, id: string) {
  const { rowCount } = await q.query('DELETE FROM rooms WHERE id = $1 AND user_id = $2', [id, userId]);
  return rowCount === 1;
}
