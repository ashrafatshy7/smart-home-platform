// Settings from environment variables. Development and production use the same
// code and the same names. Nothing leaves this computer unencrypted in either;
// production additionally refuses to start with a check switched off.
import { readFileSync } from 'node:fs';
import { z } from 'zod';

const bool = z.enum(['true', 'false']).transform((v) => v === 'true');
const optional = z.string().optional().transform((v) => v || undefined);

const schema = z.object({
  APP_ENV: z.enum(['development', 'production']),
  PORT: z.coerce.number().int().min(1).max(65535).default(3000),
  PUBLIC_URL: z.url({ protocol: /^https?$/ }),
  // Reverse proxies in front of this server (they terminate HTTPS).
  TRUST_PROXY: z.coerce.number().int().min(0).default(0),
  // Development: the controllers connect with https directly to this server, on a
  // port of its own. In production the proxy in front does that.
  TLS_PORT: z.coerce.number().int().min(1).max(65535).default(3443),
  TLS_CERT_FILE: optional,
  TLS_KEY_FILE: optional,
  DATABASE_URL: z.url({ protocol: /^postgres(ql)?$/ }),
  DATABASE_CA_FILE: optional,
  MQTT_URL: z.url({ protocol: /^mqtts$/, error: 'must be mqtts:// (encrypted)' }), // for this server
  MQTT_PUBLIC_URL: z.url({ protocol: /^mqtts$/, error: 'must be mqtts:// (encrypted)' }), // for the devices
  MQTT_CA_FILE: optional,
  MQTT_ADMIN_USER: z.string().min(1),
  MQTT_ADMIN_PASSWORD: z.string().min(16),
  MQTT_API_USER: z.string().min(1),
  MQTT_API_PASSWORD: z.string().min(16),
  JWT_SECRET: z.string().min(32),
  // Development only: accept a device that is not in the factory list yet.
  ALLOW_UNREGISTERED_DEVICES: bool.default(false),
});

export type Config = z.infer<typeof schema> & { databaseCa?: string; mqttCa?: string; tls?: { cert: string; key: string } };

export class ConfigError extends Error {}

export const isLocalHost = (url: string) => /^(localhost|127\.0\.0\.1|\[::1\])$/.test(new URL(url).hostname);

export function loadConfig(env: NodeJS.ProcessEnv): Config {
  const parsed = schema.safeParse(env);
  if (!parsed.success) {
    // Names and reasons only: never the values, they may be secrets.
    throw new ConfigError(parsed.error.issues.map((i) => `${i.path.join('.')}: ${i.message}`).join('\n'));
  }
  const c = parsed.data;
  const problems: string[] = [];
  if (c.MQTT_ADMIN_USER === c.MQTT_API_USER) problems.push('MQTT_API_USER: must differ from MQTT_ADMIN_USER');
  if (c.PUBLIC_URL.startsWith('https://') && c.TRUST_PROXY < 1)
    problems.push('TRUST_PROXY: must be at least 1, this server runs behind the proxy that terminates HTTPS');
  if (!c.TLS_CERT_FILE !== !c.TLS_KEY_FILE) problems.push('TLS_CERT_FILE and TLS_KEY_FILE: set both or neither');
  if (c.APP_ENV === 'production') {
    if (!c.PUBLIC_URL.startsWith('https://')) problems.push('PUBLIC_URL: must be https:// in production');
    if (c.ALLOW_UNREGISTERED_DEVICES) problems.push('ALLOW_UNREGISTERED_DEVICES: not allowed in production');
    for (const [k, v] of Object.entries(c)) {
      if (typeof v === 'string' && /example\.com|CHANGE_ME/i.test(v)) problems.push(`${k}: still has the example value`);
    }
  }
  if (problems.length) throw new ConfigError(problems.join('\n'));
  return {
    ...c,
    databaseCa: c.DATABASE_CA_FILE ? readFileSync(c.DATABASE_CA_FILE, 'utf8') : undefined,
    mqttCa: c.MQTT_CA_FILE ? readFileSync(c.MQTT_CA_FILE, 'utf8') : undefined,
    tls: c.TLS_CERT_FILE && c.TLS_KEY_FILE ? { cert: readFileSync(c.TLS_CERT_FILE, 'utf8'), key: readFileSync(c.TLS_KEY_FILE, 'utf8') } : undefined,
  };
}
