import type { RequestHandler, Response } from 'express';

import type { AuthService, Identity } from '../modules/auth/auth.service.js';
import { ApiError } from '../shared/errors.js';

// Lets only signed-in users through.
export const authenticate =
  (auth: AuthService): RequestHandler =>
  async (req, res, next) => {
    const m = /^Bearer (\S+)$/.exec(req.headers.authorization ?? '');
    if (!m) throw new ApiError(401, 'unauthorized');
    res.locals.identity = await auth.verify(m[1]!);
    next();
  };

// Who is asking. Only behind authenticate().
export const identity = (res: Response) => res.locals.identity as Identity;
