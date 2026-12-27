import type { RequestHandler, Response } from 'express';

import type { AuthService, Identity } from '../modules/auth/auth.service.js';
import { ApiError } from '../shared/errors.js';

const bearer =
  (verify: (token: string) => Promise<Identity>): RequestHandler =>
  async (req, res, next) => {
    const m = /^Bearer (\S+)$/.exec(req.headers.authorization ?? '');
    if (!m) throw new ApiError(401, 'unauthorized');
    res.locals.identity = await verify(m[1]!);
    next();
  };

export const authenticate = (auth: AuthService) => bearer((token) => auth.verify(token));

// Only for operations that validate the active session inside their own SQL statement.
export const signedClaims = (auth: AuthService) => bearer((token) => auth.verifyClaims(token));

export const identity = (res: Response) => res.locals.identity as Identity;
