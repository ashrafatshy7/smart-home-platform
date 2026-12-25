// A user's devices and rooms. Every query names the owner: a device of somebody
// else answers exactly like a device that does not exist.
import { Router, type Response } from 'express';
import { z } from 'zod';

import type { Identity } from './auth.js';
import type { BrokerAdmin } from './brokerAdmin.js';
import type { Bus } from './bus.js';
import { randomToken, sha256 } from './crypto.js';
import { type Db, transaction } from './db.js';
import { ApiError, notFound } from './errors.js';
import { limiter } from './limits.js';
import { DEVICE_ID } from './topics.js';

export const BIND_TOKEN_MIN = 10;

const icon = z.string().regex(/^[a-z]{1,20}$/);
const name = z.string().trim().min(1).max(48);
const devicePatch = z.strictObject({ name, icon, favorite: z.boolean(), roomId: z.uuid().nullable() }).partial();
const roomBody = z.strictObject({ name, icon: icon.default('home'), position: z.number().int().min(0).max(1000).default(0) });
const roomPatch = z.strictObject({ name, icon, position: z.number().int().min(0).max(1000) }).partial();
const channel = z.union([z.number().int().min(1).max(8), z.literal('all')]);
const bindRequest = z.object({ deviceId: z.string().regex(DEVICE_ID) });
const command = z.union([
  z.strictObject({ channel, action: z.enum(['open', 'close', 'stop']) }),
  z.strictObject({ channel, action: z.literal('position'), position: z.number().min(0).max(100) }),
]);

const DEVICE = `d.id, d.name, d.icon, d.favorite, d.room_id AS "roomId", d.type, d.channels, d.firmware,
  coalesce(s.online, false) AS online, s.state, s.updated_at AS "updatedAt"`;

const user = (res: Response) => (res.locals.auth as Identity).userId;

export function deviceRoutes(db: Db, broker: BrokerAdmin, bus: Bus): Router {
  const r = Router();
  const perUser = limiter({ minutes: 1, limit: 120, key: (_req, res) => user(res) });

  const ownDevice = async (userId: string, id: unknown) => {
    const { rows } = await db.query(
      `SELECT ${DEVICE} FROM devices d LEFT JOIN device_state s ON s.device_id = d.id WHERE d.id = $1 AND d.owner_id = $2`,
      [id, userId],
    );
    if (!rows[0]) throw notFound();
    return rows[0];
  };

  r.get('/devices', async (_req, res) => {
    const { rows } = await db.query(
      `SELECT ${DEVICE} FROM devices d LEFT JOIN device_state s ON s.device_id = d.id WHERE d.owner_id = $1 ORDER BY d.bound_at, d.id`,
      [user(res)],
    );
    res.json({ devices: rows });
  });

  // The app asks for this while it is connected to the device at home, and gives
  // it to the device over that connection; the device then reports to /v1/bind.
  r.post('/devices/bind-token', perUser, async (req, res) => {
    const { deviceId } = bindRequest.parse(req.body);
    const token = randomToken();
    await db.query(
      `INSERT INTO bind_tokens (token_hash, user_id, device_id, expires_at) VALUES ($1, $2, $3, now() + make_interval(mins => $4))`,
      [sha256(token), user(res), deviceId, BIND_TOKEN_MIN],
    );
    res.status(201).json({ bindToken: token, expiresInS: BIND_TOKEN_MIN * 60 });
  });

  r.get('/devices/:id', async (req, res) => void res.json(await ownDevice(user(res), req.params.id)));

  r.patch('/devices/:id', async (req, res) => {
    const b = devicePatch.parse(req.body);
    if (b.roomId) {
      const { rowCount } = await db.query('SELECT 1 FROM rooms WHERE id = $1 AND user_id = $2', [b.roomId, user(res)]);
      if (!rowCount) throw new ApiError(400, 'unknown_room');
    }
    const { rowCount } = await db.query(
      `UPDATE devices SET name = coalesce($3, name), icon = coalesce($4, icon), favorite = coalesce($5, favorite),
         room_id = CASE WHEN $6 THEN $7::uuid ELSE room_id END
       WHERE id = $1 AND owner_id = $2`,
      [req.params.id, user(res), b.name, b.icon, b.favorite, b.roomId !== undefined, b.roomId ?? null],
    );
    if (!rowCount) throw notFound();
    res.json(await ownDevice(user(res), req.params.id));
  });

  // Removes the device from the account; it can then be added to another one.
  r.delete('/devices/:id', async (req, res) => {
    await transaction(db, async (tx) => {
      const { rowCount } = await tx.query(
        `UPDATE devices SET owner_id = NULL, room_id = NULL, name = '', icon = 'blinds', favorite = true, bound_at = NULL
          WHERE id = $1 AND owner_id = $2`,
        [req.params.id, user(res)],
      );
      if (!rowCount) throw notFound();
      await tx.query('DELETE FROM device_state WHERE device_id = $1', [req.params.id]);
      await broker.removeDevice(String(req.params.id)); // fails: the account keeps the device
      await bus.forget(String(req.params.id));
    });
    res.status(204).end();
  });

  r.post('/devices/:id/commands', perUser, async (req, res) => {
    const b = command.parse(req.body);
    const d = await ownDevice(user(res), req.params.id);
    if (b.channel !== 'all' && b.channel > d.channels) throw new ApiError(400, 'bad_channel');
    if (!d.online || !bus.connected) throw new ApiError(409, 'device_offline');
    const channels = b.channel === 'all' ? Array.from({ length: d.channels }, (_, i) => i + 1) : [b.channel];
    await bus.command(d.id, channels, b.action === 'position' ? { action: b.action, position: b.position } : { action: b.action });
    res.status(202).end();
  });

  // ---- rooms

  r.get('/rooms', async (_req, res) => {
    const { rows } = await db.query('SELECT id, name, icon, position FROM rooms WHERE user_id = $1 ORDER BY position, name', [user(res)]);
    res.json({ rooms: rows });
  });

  r.post('/rooms', perUser, async (req, res) => {
    const b = roomBody.parse(req.body);
    const { rows } = await db.query(
      `INSERT INTO rooms (user_id, name, icon, position) SELECT $1, $2, $3, $4
        WHERE (SELECT count(*) FROM rooms WHERE user_id = $1) < 100 RETURNING id, name, icon, position`,
      [user(res), b.name, b.icon, b.position],
    );
    if (!rows[0]) throw new ApiError(409, 'too_many_rooms');
    res.status(201).json(rows[0]);
  });

  r.patch('/rooms/:id', async (req, res) => {
    const id = z.uuid().safeParse(req.params.id);
    if (!id.success) throw notFound();
    const b = roomPatch.parse(req.body);
    const { rows } = await db.query(
      `UPDATE rooms SET name = coalesce($3, name), icon = coalesce($4, icon), position = coalesce($5, position)
        WHERE id = $1 AND user_id = $2 RETURNING id, name, icon, position`,
      [id.data, user(res), b.name, b.icon, b.position],
    );
    if (!rows[0]) throw notFound();
    res.json(rows[0]);
  });

  r.delete('/rooms/:id', async (req, res) => {
    const id = z.uuid().safeParse(req.params.id);
    if (!id.success) throw notFound();
    const { rowCount } = await db.query('DELETE FROM rooms WHERE id = $1 AND user_id = $2', [id.data, user(res)]);
    if (!rowCount) throw notFound();
    res.status(204).end();
  });
  return r;
}
