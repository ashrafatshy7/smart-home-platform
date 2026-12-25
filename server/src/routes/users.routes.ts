import { Router } from 'express';

import { identity } from '../middleware/authenticate.js';
import { rateLimit } from '../middleware/rateLimit.js';
import { usersController } from '../modules/users/users.controller.js';
import type { Services } from './index.js';

export function usersRoutes({ users }: Services): Router {
  const r = Router();
  const c = usersController(users);
  const guessing = rateLimit({ minutes: 15, limit: 10, failuresOnly: true, key: (_req, res) => identity(res).userId });

  r.get('/', c.me);
  r.delete('/', guessing, c.remove);
  r.post('/password', guessing, c.changePassword);
  return r;
}
