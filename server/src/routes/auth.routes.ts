import { Router } from 'express';

import { authenticate } from '../middleware/authenticate.js';
import { rateLimit } from '../middleware/rateLimit.js';
import { authController } from '../modules/auth/auth.controller.js';
import type { Services } from './index.js';

export function authRoutes({ auth }: Services): Router {
  const r = Router();
  const c = authController(auth);
  const perAddress = rateLimit({ minutes: 1, limit: 30 });
  // Guessing one account's password from many addresses is limited as well.
  const perAccount = rateLimit({
    minutes: 15,
    limit: 10,
    failuresOnly: true,
    key: (req) => String(req.body?.email ?? '').trim().toLowerCase().slice(0, 254),
  });

  r.post('/register', perAddress, c.register);
  r.post('/login', perAddress, perAccount, c.login);
  r.post('/refresh', perAddress, c.refresh);
  r.post('/logout', authenticate(auth), c.logout);
  return r;
}
