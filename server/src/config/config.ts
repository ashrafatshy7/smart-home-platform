// Settings from environment variables (.env.example lists them). Development and
// production use the same code and the same names. Nothing leaves this computer
// unencrypted in either.
import { createHmac } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { z } from 'zod';

const optional = z.string().optional().transform((v) => v || undefined);

const schema = z.object({
  APP_ENV: z.enum(['development', 'production']),
  DATABASE_URL: z
    .url({ protocol: /^postgres(ql)?$/, error: 'must be an address like postgresql://…' })
    .refine((v) => !/\[[^\]]*PASSWORD\]/i.test(decodeURIComponent(v)), 'write your database password in place of [YOUR-PASSWORD]'),
  MQTT_URL: z.url({ protocol: /^mqtts$/, error: 'must be mqtts:// (encrypted)' }),
  MQTT_USER: z.string().min(1, 'is missing'),
  MQTT_PASSWORD: z.string().min(8, 'is missing or too short'),
  JWT_SECRET: z.string().min(32, 'must have at least 32 characters'),
  MAIL_WEBHOOK_URL: z.url({ protocol: /^https$/ }).optional(),
  MAIL_WEBHOOK_TOKEN: z.string().min(32).optional(),
  COMMAND_TIMEOUT_MS: z.coerce.number().int().min(100).max(10000).default(2000),
  METRICS_TOKEN: z.string().min(32).optional(),
  // Only when needed:
  PORT: z.coerce.number().int().min(1).max(65535).default(3000), // most hosting services set it
  TRUST_PROXY: z.coerce.number().int().min(1).default(1), // reverse proxies in front of this server (they end https)
  // Connections to the database. Supabase's session pooler refuses more than the
  // project's "Pool Size" (Database Settings), so stay below that.
  DATABASE_POOL: z.coerce.number().int().min(2).max(100).default(10),
  DATABASE_CA_FILE: optional, // tests only: Supabase's certificate authority is built in
  MQTT_CA_FILE: optional, // tests only: the controllers trust the public authorities
}).refine((v) => !!v.MAIL_WEBHOOK_URL === !!v.MAIL_WEBHOOK_TOKEN, {
  path: ['MAIL_WEBHOOK_URL'], message: 'set MAIL_WEBHOOK_URL and MAIL_WEBHOOK_TOKEN together',
});

type Values = z.infer<typeof schema>;
export type Config = Values & {
  // The server's everyday account at the broker. It makes that account itself.
  mqttApi: { user: string; password: string };
  // Development accepts a controller that is not in the factory list yet.
  allowUnregisteredDevices: boolean;
  databaseCa?: string;
  mqttCa?: string;
};

export class ConfigError extends Error {}

const SUPABASE_CA = new URL('../../certs/supabase-ca.crt', import.meta.url);
const isSupabase = (url: string) => /\.supabase\.(co|com)$/.test(new URL(url).hostname);
export const isLocalHost = (url: string) => /^(localhost|127\.0\.0\.1|\[::1\])$/.test(new URL(url).hostname);

export function loadConfig(env: NodeJS.ProcessEnv): Config {
  const parsed = schema.safeParse(env);
  if (!parsed.success) {
    // Names and reasons only: never the values, they may be secrets.
    throw new ConfigError(parsed.error.issues.map((i) => `${i.path.join('.')}: ${i.message}`).join('\n'));
  }
  const c = parsed.data;
  const file = (path?: string | URL) => (path ? readFileSync(path, 'utf8') : undefined);
  return {
    ...c,
    mqttApi: { user: 'smarthome-api', password: createHmac('sha256', c.JWT_SECRET).update('mqtt api account').digest('base64url') },
    allowUnregisteredDevices: c.APP_ENV === 'development',
    databaseCa: file(c.DATABASE_CA_FILE ?? (isSupabase(c.DATABASE_URL) ? SUPABASE_CA : undefined)),
    mqttCa: file(c.MQTT_CA_FILE),
  };
}
