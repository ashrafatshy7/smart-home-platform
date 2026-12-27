import { Router } from 'express';

import { authenticate, identity, signedClaims } from '../middleware/authenticate.js';
import { rateLimit } from '../middleware/rateLimit.js';
import { roomsController } from '../modules/rooms/rooms.controller.js';
import type { Services } from './index.js';

export function roomsRoutes({ rooms, auth }: Services): Router {
  const r = Router();
  const c = roomsController(rooms);
  const perUser = rateLimit({ minutes: 1, limit: 120, key: (_req, res) => identity(res).userId });

  r.get('/', signedClaims(auth), c.list);
  r.use(authenticate(auth));
  r.post('/', perUser, c.create);
  r.patch('/:id', c.update);
  r.delete('/:id', c.remove);
  return r;
}
