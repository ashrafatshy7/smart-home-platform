import type { IncomingHttpHeaders } from 'node:http';
import type { RequestHandler } from 'express';

import type { Config } from '../config/config.js';
import { ApiError } from '../shared/errors.js';

// The proxy in front says how a request reached it. Plain HTTP there is refused.
// Without a proxy (running on your own computer) only development goes on.
export function cameEncrypted(env: Config['APP_ENV'], headers: IncomingHttpHeaders) {
  const proto = headers['x-forwarded-proto'];
  if (proto === undefined) return env === 'development';
  return String(proto).split(',')[0]!.trim() === 'https';
}

export const requireHttps =
  (env: Config['APP_ENV']): RequestHandler =>
  (req, _res, next) =>
    next(cameEncrypted(env, req.headers) ? undefined : new ApiError(403, 'https_required'));
