// Called by the device itself, over HTTPS, to join the account of the user who
// stands next to it. It needs two things: the user's one-time bind token, which
// it only gets over the paired connection at home, and the device's own secret.
import { Router } from 'express';
import { z } from 'zod';

import type { BrokerAdmin } from './brokerAdmin.js';
import type { Config } from './config.js';
import { randomToken, sameHash, sha256 } from './crypto.js';
import { type Db, transaction } from './db.js';
import { ApiError } from './errors.js';
import { limiter } from './limits.js';
import { baseTopic, DEVICE_ID } from './topics.js';

const body = z.object({
  deviceId: z.string().regex(DEVICE_ID),
  deviceKey: z.string().regex(/^[0-9a-f]{64}$/),
  bindToken: z.string().min(20).max(100),
  name: z.string().trim().max(48).default(''),
  type: z.string().max(40).default('dual_shutter'),
  channels: z.number().int().min(1).max(8).default(2),
  firmware: z.string().max(20).default(''),
});

export function bindRoutes(db: Db, broker: BrokerAdmin, c: Config): Router {
  const r = Router();
  r.post('/bind', limiter({ minutes: 1, limit: 20 }), async (req, res) => {
    const b = body.parse(req.body);
    // Used up whatever happens next, so a token never gets a second try.
    const { rows: tokens } = await db.query<{ user_id: string }>(
      `UPDATE bind_tokens SET used_at = now()
        WHERE token_hash = $1 AND device_id = $2 AND used_at IS NULL AND expires_at > now() RETURNING user_id`,
      [sha256(b.bindToken), b.deviceId],
    );
    const userId = tokens[0]?.user_id;
    if (!userId) throw new ApiError(403, 'bad_bind_token');

    const keyHash = sha256(b.deviceKey);
    const password = randomToken();
    await transaction(db, async (tx) => {
      if (c.ALLOW_UNREGISTERED_DEVICES)
        await tx.query('INSERT INTO devices (id, key_hash) VALUES ($1, $2) ON CONFLICT DO NOTHING', [b.deviceId, keyHash]);
      const { rows } = await tx.query<{ key_hash: Buffer; owner_id: string | null }>(
        'SELECT key_hash, owner_id FROM devices WHERE id = $1 FOR UPDATE',
        [b.deviceId],
      );
      const d = rows[0];
      if (!d || !sameHash(d.key_hash, keyHash)) throw new ApiError(403, 'unknown_device');
      if (d.owner_id && d.owner_id !== userId) throw new ApiError(409, 'already_owned');
      await tx.query(
        `UPDATE devices SET owner_id = $2, name = CASE WHEN name = '' THEN $3 ELSE name END, type = $4, channels = $5,
           firmware = $6, bound_at = coalesce(bound_at, now()) WHERE id = $1`,
        [b.deviceId, userId, b.name, b.type, b.channels, b.firmware],
      );
      // The device's revision may start again (new flash): forget the old state.
      await tx.query('DELETE FROM device_state WHERE device_id = $1', [b.deviceId]);
      await broker.putDevice(b.deviceId, password); // fails: nothing is changed
    });
    res.status(201).json({
      mqtt: { url: c.MQTT_PUBLIC_URL, clientId: b.deviceId, username: b.deviceId, password, baseTopic: baseTopic(b.deviceId) },
    });
  });
  return r;
}
