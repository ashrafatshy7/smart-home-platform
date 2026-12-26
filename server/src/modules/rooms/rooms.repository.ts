// Every query names the owner.
import type { Queryable } from '../../database/database.js';
import type { NewRoom, RoomChanges } from './rooms.schema.js';

export type Room = { id: string; name: string; icon: string; position: number };

export async function list(q: Queryable, userId: string) {
  const { rows } = await q.query<Room>('SELECT id, name, icon, position FROM rooms WHERE user_id = $1 ORDER BY position, name', [userId]);
  return rows;
}

export async function exists(q: Queryable, userId: string, id: string) {
  const { rowCount } = await q.query('SELECT 1 FROM rooms WHERE id = $1 AND user_id = $2', [id, userId]);
  return rowCount === 1;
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
