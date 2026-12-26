// The Express application: what happens to a request, in order.
import express, { type Express } from 'express';
import helmet from 'helmet';

import type { Config } from './config/config.js';
import { errorHandler, unknownPath } from './middleware/errorHandler.js';
import { requireHttps } from './middleware/requireHttps.js';
import { routes, type Services } from './routes/index.js';

export function createApp(c: Config, services: Services, isHealthy: () => Promise<boolean>): Express {
  const app = express();
  app.set('trust proxy', c.TRUST_PROXY);
  app.use(helmet());
  // For the hosting service, which asks from inside, without https.
  app.get('/health', async (_req, res) => {
    const ok = await isHealthy();
    res.status(ok ? 200 : 503).json({ ok });
  });
  app.use(requireHttps(c.APP_ENV));
  app.use(express.json({ limit: '16kb' }));
  app.use('/v1', routes(services));
  app.use(unknownPath);
  app.use(errorHandler);
  return app;
}
