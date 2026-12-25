// The signed-in user's own account. Both changes ask for the password again: a
// phone left unlocked must not be enough.
import { Router } from 'express';
import { z } from 'zod';

import { type Identity, newPassword } from './auth.js';
import type { BrokerAdmin } from './brokerAdmin.js';
import type { Bus } from './bus.js';
import { hashPassword, verifyPassword } from './crypto.js';
import { type Db, transaction } from './db.js';
import { ApiError } from './errors.js';
import { limiter } from './limits.js';
import type { Live } from './live.js';

const change = z.object({ password: z.string().max(128), newPassword });
const remove = z.object({ password: z.string().max(128) });

export function accountRoutes(db: Db, broker: BrokerAdmin, bus: Bus, live: Live): Router {
  const r = Router();
  const guessing = limiter({ minutes: 15, limit: 10, failuresOnly: true, key: (_req, res) => (res.locals.auth as Identity).userId });

  const checkPassword = async (userId: string, password: string) => {
    const { rows } = await db.query<{ password_hash: string }>('SELECT password_hash FROM users WHERE id = $1', [userId]);
    if (!rows[0] || !(await verifyPassword(password, rows[0].password_hash))) throw new ApiError(403, 'wrong_credentials');
  };

  r.get('/me', async (_req, res) => {
    const { rows } = await db.query('SELECT id, email, created_at AS "createdAt" FROM users WHERE id = $1', [(res.locals.auth as Identity).userId]);
    res.json(rows[0]);
  });

  // Signs out every other phone.
  r.post('/me/password', guessing, async (req, res) => {
    const { userId, sessionId } = res.locals.auth as Identity;
    const b = change.parse(req.body);
    await checkPassword(userId, b.password);
    const hash = await hashPassword(b.newPassword);
    await transaction(db, async (tx) => {
      await tx.query('UPDATE users SET password_hash = $2 WHERE id = $1', [userId, hash]);
      await tx.query('UPDATE sessions SET revoked_at = now() WHERE user_id = $1 AND id <> $2 AND revoked_at IS NULL', [userId, sessionId]);
    });
    live.drop(userId, (id) => id !== sessionId);
    res.status(204).end();
  });

  // Deletes the account; its devices are free to be added to another one.
  r.delete('/me', guessing, async (req, res) => {
    const { userId } = res.locals.auth as Identity;
    await checkPassword(userId, remove.parse(req.body).password);
    await transaction(db, async (tx) => {
      const { rows } = await tx.query<{ id: string }>(
        `UPDATE devices SET owner_id = NULL, room_id = NULL, name = '', icon = 'blinds', favorite = true, bound_at = NULL
          WHERE owner_id = $1 RETURNING id`,
        [userId],
      );
      await tx.query('DELETE FROM device_state WHERE device_id = ANY($1)', [rows.map((d) => d.id)]);
      await tx.query('DELETE FROM users WHERE id = $1', [userId]);
      for (const d of rows) {
        await broker.removeDevice(d.id); // fails: the account stays
        await bus.forget(d.id);
      }
    });
    live.drop(userId);
    res.status(204).end();
  });
  return r;
}
