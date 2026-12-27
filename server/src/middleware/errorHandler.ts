import type { ErrorRequestHandler, RequestHandler } from 'express';
import { ZodError } from 'zod';

import { ApiError, notFound } from '../shared/errors.js';

export const unknownPath: RequestHandler = (_req, _res, next) => next(notFound());

// The one place that turns an error into an answer. The app gets a code; details
// of unexpected errors only go to the log.
export const errorHandler: ErrorRequestHandler = (e, _req, res, _next) => {
  if (e instanceof ApiError) return void res.status(e.status).json({ error: e.code });
  if (['57014', '55P03', 'ETIMEDOUT'].includes(e.code) || /timeout exceeded|query read timeout|connection timeout/i.test(e.message))
    return void res.status(503).json({ error: 'temporarily_unavailable' });
  if (e instanceof ZodError) return void res.status(400).json({ error: 'bad_request', fields: e.issues.map((i) => i.path.join('.')) });
  if (e.status && e.status < 500) return void res.status(e.status).json({ error: 'bad_request' }); // from express.json()
  console.error('request failed:', e.message);
  res.status(500).json({ error: 'internal' });
};
