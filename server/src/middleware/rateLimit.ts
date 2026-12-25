import type { Request, Response } from 'express';
import { rateLimit as expressRateLimit } from 'express-rate-limit';

type Options = { minutes: number; limit: number; failuresOnly?: boolean; key?: (req: Request, res: Response) => string };

// At most `limit` requests per `minutes`, counted per address or per `key`.
export const rateLimit = ({ minutes, limit, failuresOnly = false, key }: Options) =>
  expressRateLimit({
    windowMs: minutes * 60_000,
    limit,
    skipSuccessfulRequests: failuresOnly,
    standardHeaders: 'draft-8',
    legacyHeaders: false,
    ...(key ? { keyGenerator: key } : {}),
    handler: (_req, res) => void res.status(429).json({ error: 'too_many_requests' }),
  });
