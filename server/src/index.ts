import { ConfigError, loadConfig } from './config.js';
import { startServer } from './server.js';

function explain(e: unknown) {
  if (e instanceof ConfigError) return `Settings are not valid:\n${e.message}`;
  if ((e as { code?: string }).code === 'ECONNREFUSED')
    return 'The database or the MQTT broker is not running.\nIn development: open Docker Desktop, wait until it is running, then: npm run services';
  return e;
}

try {
  const c = loadConfig(process.env);
  const s = await startServer(c);
  console.log(`${c.APP_ENV} server on port ${s.port}${s.tlsPort ? `, https on port ${s.tlsPort}` : ''}`);
  for (const sig of ['SIGINT', 'SIGTERM'] as const) process.once(sig, () => void s.stop().then(() => process.exit(0)));
} catch (e) {
  console.error(explain(e));
  process.exit(1);
}
