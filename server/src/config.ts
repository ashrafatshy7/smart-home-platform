// Settings from environment variables (.env.example lists them). Development and
// production use the same code and the same names. Nothing leaves this computer
// unencrypted in either.
import { createHmac } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { z } from 'zod';

const optional = z.string().optional().transform((v) => v || undefined);

const schema = z.object({
  APP_ENV: z.enum(['development', 'production']),
  PUBLIC_URL: z.url({ protocol: /^https?$/, error: 'must be an address like https://…' }),
  DATABASE_URL: z.url({ protocol: /^postgres(ql)?$/, error: 'must be an address like postgres://…' }),
  MQTT_URL: z.url({ protocol: /^mqtts$/, error: 'must be mqtts:// (encrypted)' }),
  MQTT_USER: z.string().min(1, 'is missing'),
  MQTT_PASSWORD: z.string().min(8, 'is missing or too short'),
  JWT_SECRET: z.string().min(32, 'must have at least 32 characters'),
  // Only when needed:
  PORT: z.coerce.number().int().min(1).max(65535).default(3000), // most hosting services set it
  TRUST_PROXY: z.coerce.number().int().min(1).optional(), // reverse proxies in front of this server
  DATABASE_CA_FILE: optional, // a provider with a certificate authority of its own
  MQTT_CA_FILE: optional, // tests only: the controllers trust the public authorities
});

type Values = z.infer<typeof schema>;
export type Config = Omit<Values, 'TRUST_PROXY'> & {
  trustProxy: number;
  // The server's everyday account at the broker. It makes that account itself.
  mqttApi: { user: string; password: string };
  // Development accepts a controller that is not in the factory list yet.
  allowUnregisteredDevices: boolean;
  databaseCa?: string;
  mqttCa?: string;
};

export class ConfigError extends Error {}

export const isLocalHost = (url: string) => /^(localhost|127\.0\.0\.1|\[::1\])$/.test(new URL(url).hostname);

export function loadConfig(env: NodeJS.ProcessEnv): Config {
  const parsed = schema.safeParse(env);
  if (!parsed.success) {
    // Names and reasons only: never the values, they may be secrets.
    throw new ConfigError(parsed.error.issues.map((i) => `${i.path.join('.')}: ${i.message}`).join('\n'));
  }
  const { TRUST_PROXY, ...c } = parsed.data;
  const https = c.PUBLIC_URL.startsWith('https://');
  if (c.APP_ENV === 'production' && !https) throw new ConfigError('PUBLIC_URL: must be https:// in production');
  const file = (path?: string) => (path ? readFileSync(path, 'utf8') : undefined);
  return {
    ...c,
    PUBLIC_URL: c.PUBLIC_URL.replace(/\/+$/, ''),
    trustProxy: TRUST_PROXY ?? (https ? 1 : 0), // https ends at the hosting service's proxy
    mqttApi: { user: 'smarthome-api', password: createHmac('sha256', c.JWT_SECRET).update('mqtt api account').digest('base64url') },
    allowUnregisteredDevices: c.APP_ENV === 'development',
    databaseCa: file(c.DATABASE_CA_FILE),
    mqttCa: file(c.MQTT_CA_FILE),
  };
}
