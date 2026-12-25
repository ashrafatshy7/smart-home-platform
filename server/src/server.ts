import { createServer, type IncomingMessage } from 'node:http';
import express, { type NextFunction, type Request, type Response } from 'express';
import helmet from 'helmet';
import { ZodError } from 'zod';

import { accountRoutes } from './account.js';
import { Auth } from './auth.js';
import { bindRoutes } from './bind.js';
import { BrokerAdmin } from './brokerAdmin.js';
import { Bus } from './bus.js';
import type { Config } from './config.js';
import { cleanUp, migrate, openDb } from './db.js';
import { deviceRoutes } from './devices.js';
import { ApiError } from './errors.js';
import { Live } from './live.js';

// The proxy in front says how a request reached it. Plain HTTP there is refused.
// Without a proxy (running on your own computer) only development goes on.
export function cameEncrypted(env: Config['APP_ENV'], forwardedProto: string | string[] | undefined) {
  if (forwardedProto === undefined) return env === 'development';
  return String(forwardedProto).split(',')[0]!.trim() === 'https';
}

export async function startServer(c: Config) {
  const db = openDb(c);
  db.on('error', (e) => console.error('database:', e.message));
  await migrate(db);
  const broker = new BrokerAdmin(c);
  await broker.start();
  const bus = new Bus(db, c);
  await bus.start();

  const app = express();
  const http = createServer(app);
  const live = new Live();
  const auth = new Auth(db, c, live);
  const allowed = (req: IncomingMessage) => cameEncrypted(c.APP_ENV, req.headers['x-forwarded-proto']);
  bus.on('update', (u) => live.send(u));
  live.attach(http, (token) => auth.verify(token), allowed);

  app.set('trust proxy', c.TRUST_PROXY);
  app.use(helmet());
  app.get('/health', async (_req, res) => {
    await db.query('SELECT 1');
    res.status(bus.connected ? 200 : 503).json({ ok: bus.connected });
  });
  app.use((req, _res, next) => next(allowed(req) ? undefined : new ApiError(403, 'https_required')));
  app.use(express.json({ limit: '16kb' }));
  app.use('/v1/auth', auth.routes());
  app.use('/v1', bindRoutes(db, broker, c)); // called by devices
  // Everything below needs a signed-in user.
  app.use('/v1', auth.require, accountRoutes(db, broker, bus, live), deviceRoutes(db, broker, bus));
  app.use((_req, _res, next) => next(new ApiError(404, 'not_found')));
  app.use((e: unknown, _req: Request, res: Response, _next: NextFunction) => {
    if (e instanceof ApiError) return void res.status(e.status).json({ error: e.code });
    if (e instanceof ZodError) return void res.status(400).json({ error: 'bad_request', fields: e.issues.map((i) => i.path.join('.')) });
    const status = (e as { status?: number }).status;
    if (status && status < 500) return void res.status(status).json({ error: 'bad_request' });
    console.error('request failed:', (e as Error).message);
    res.status(500).json({ error: 'internal' });
  });

  const hourly = setInterval(() => void cleanUp(db).catch((e: Error) => console.error('clean-up:', e.message)), 3600_000);
  await new Promise<void>((resolve, reject) => http.once('error', reject).listen(c.PORT, resolve));
  return {
    port: (http.address() as { port: number }).port,
    async stop() {
      clearInterval(hourly);
      live.stop();
      http.closeAllConnections();
      await new Promise((r) => http.close(r));
      await bus.stop();
      await broker.stop();
      await db.end();
    },
  };
}
