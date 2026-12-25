import { ConfigError, loadConfig } from './config/config.js';
import { startServer } from './server.js';

const names: Record<string, string> = { ECONNREFUSED: 'refused the connection', ENOTFOUND: 'was not found', EAI_AGAIN: 'was not found', ETIMEDOUT: 'did not answer' };
function explain(e: unknown) {
  if (e instanceof ConfigError) return `Settings are not valid (.env.example explains them):\n${e.message}`;
  const { code = '', message } = e as { code?: string; message?: string };
  if (names[code]) return `The database or the MQTT broker ${names[code]}. Check DATABASE_URL and MQTT_URL.\n${message}`;
  return `Cannot start: ${message ?? e}`;
}

try {
  const c = loadConfig(process.env);
  const s = await startServer(c);
  console.log(`${c.APP_ENV} server on port ${s.port}`);
  for (const sig of ['SIGINT', 'SIGTERM'] as const) process.once(sig, () => void s.stop().then(() => process.exit(0)));
} catch (e) {
  console.error(explain(e));
  process.exit(1);
}
