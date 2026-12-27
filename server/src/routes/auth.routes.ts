import { type Request, Router } from 'express';

import { authenticate, identity } from '../middleware/authenticate.js';
import { rateLimit } from '../middleware/rateLimit.js';
import { authController } from '../modules/auth/auth.controller.js';
import type { Services } from './index.js';

export function authRoutes({ auth }: Services): Router {
  const r = Router();
  r.use((_req, res, next) => {
    res.set('Cache-Control', 'no-store');
    next();
  });
  const c = authController(auth);
  const perAddress = rateLimit({ minutes: 1, limit: 30 });
  const emailKey = (req: Request) => typeof req.body?.email === 'string' ? req.body.email.trim().toLowerCase().slice(0, 254) : '';
  const verificationMail = rateLimit({ minutes: 15, limit: 3, key: (_req, res) => identity(res).userId });
  const recoveryMail = rateLimit({ minutes: 15, limit: 3, key: emailKey });
  // Guessing one account's password from many addresses is limited as well.
  const perAccount = rateLimit({
    minutes: 15,
    limit: 10,
    failuresOnly: true,
    key: emailKey,
  });

  r.post('/register', perAddress, c.register);
  r.post('/login', perAddress, perAccount, c.login);
  r.post('/refresh', perAddress, c.refresh);
  r.post('/logout', authenticate(auth), c.logout);
  r.post('/request-verification', perAddress, authenticate(auth), verificationMail, c.requestVerification);
  r.post('/verify-email', perAddress, authenticate(auth), c.verifyEmail);
  r.post('/forgot-password', perAddress, recoveryMail, c.forgotPassword);
  r.post('/reset-password', perAddress, c.resetPassword);
  return r;
}
