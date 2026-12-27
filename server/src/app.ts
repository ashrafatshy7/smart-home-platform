// The Express application: what happens to a request, in order.
import express, { type Express } from 'express';
import helmet from 'helmet';

import type { Config } from './config/config.js';
import { errorHandler, unknownPath } from './middleware/errorHandler.js';
import { requireHttps } from './middleware/requireHttps.js';
import { routes, type Services } from './routes/index.js';
import { sameHash, sha256 } from './shared/crypto.js';

export function createApp(c: Config, services: Services, isHealthy: () => Promise<boolean>, metrics: () => object): Express {
  const app = express();
  const counters = { requests: 0, serverErrors: 0, rateLimited: 0 };
  const commandTimes: number[] = [];
  let commands = 0;
  app.set('trust proxy', c.TRUST_PROXY);
  app.use(helmet());
  // For the hosting service, which asks from inside, without https.
  app.get('/health', async (_req, res) => {
    const ok = await isHealthy().catch(() => false);
    res.status(ok ? 200 : 503).json({ ok });
  });
  app.use(requireHttps(c.APP_ENV));
  if (c.METRICS_TOKEN) {
    const credential = sha256(`Bearer ${c.METRICS_TOKEN}`);
    app.get('/metrics', (req, res) => {
      if (!sameHash(credential, sha256(req.headers.authorization ?? ''))) return void res.sendStatus(404);
      const latencies = [...commandTimes].sort((a, b) => a - b);
      const p95 = latencies[Math.ceil(latencies.length * 0.95) - 1] ?? null;
      res.set('Cache-Control', 'no-store').json({ ...metrics(), ...counters, commands, commandP95Ms: p95 });
    });
  }
  app.use((req, res, next) => {
    // Preserve arrival order even for two commands within one millisecond.
    const start = performance.now();
    res.locals.arrival = { time: Date.now(), order: start };
    res.once('finish', () => {
      counters.requests++;
      if (res.statusCode >= 500) counters.serverErrors++;
      if (res.statusCode === 429) counters.rateLimited++;
      if (req.method === 'POST' && req.route?.path === '/:id/commands') {
        commandTimes[commands++ % 512] = Math.round(performance.now() - start);
      }
    });
    next();
  });
  app.use(express.json({ limit: '16kb' }));
  app.use('/v1', routes(services));
  app.use(unknownPath);
  app.use(errorHandler);
  return app;
}
