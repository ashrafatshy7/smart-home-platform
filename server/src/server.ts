// Creates every part, connects them, and starts listening.
import { createServer } from 'node:http';

import { createApp } from './app.js';
import type { Config } from './config/config.js';
import { openDatabase } from './database/database.js';
import { migrate } from './database/migrate.js';
import { cameEncrypted } from './middleware/requireHttps.js';
import { AuthService } from './modules/auth/auth.service.js';
import { Provisioning } from './modules/binding/binding.provisioning.js';
import { BindingService } from './modules/binding/binding.service.js';
import { DevicesService } from './modules/devices/devices.service.js';
import { LiveGateway } from './modules/live/live.gateway.js';
import { RoomsService } from './modules/rooms/rooms.service.js';
import { UsersService } from './modules/users/users.service.js';
import { BrokerAdmin } from './mqtt/brokerAdmin.js';
import { Bus } from './mqtt/bus.js';

const CLEAN_UP_MS = 3600_000;

export async function startServer(c: Config) {
  const db = openDatabase(c);
  await migrate(db);
  const broker = new BrokerAdmin(c);
  await broker.start();
  const bus = new Bus(c);
  const live = new LiveGateway();

  const auth = new AuthService(db, c, live);
  const provisioning = new Provisioning(db, broker, bus);
  const devices = new DevicesService(db, provisioning, bus, live, c.COMMAND_TIMEOUT_MS);
  const users = new UsersService(db, auth, devices, live);
  const rooms = new RoomsService(db, live);
  const binding = new BindingService(db, provisioning, live, c);
  await bus.start((report, isCurrent) => devices.report(report, isCurrent), () => live.brokerOffline());
  await provisioning.start();

  const isHealthy = async () => {
    await db.query('SELECT 1');
    return bus.connected;
  };
  const metrics = () => ({
    database: { connections: db.totalCount, idle: db.idleCount, waiting: db.waitingCount },
    mqtt: { connected: bus.connected, ...bus.metrics() },
    live: live.metrics(),
  });
  const http = createServer(createApp(c, { auth, users, devices, rooms, binding }, isHealthy, metrics));
  live.attach(http, (token) => auth.verify(token), (req) => cameEncrypted(c.APP_ENV, req.headers));

  const cleanUp = () => Promise.all([auth.cleanUp(), binding.cleanUp()]).catch((e: Error) => console.error('clean-up:', e.message));
  const timer = setInterval(() => void cleanUp(), CLEAN_UP_MS);

  await new Promise<void>((resolve, reject) => http.once('error', reject).listen(c.PORT, resolve));
  return {
    port: (http.address() as { port: number }).port,
    async stop() {
      clearInterval(timer);
      live.stop();
      http.closeAllConnections();
      await new Promise((r) => http.close(r));
      await provisioning.stop();
      await bus.stop();
      await broker.stop();
      await db.end();
    },
  };
}
