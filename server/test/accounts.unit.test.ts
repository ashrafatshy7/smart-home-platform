import { randomUUID } from 'node:crypto';
import { SignJWT } from 'jose';
import { describe, expect, it, vi } from 'vitest';

import { loadConfig } from '../src/config/config.js';
import type { Database } from '../src/database/database.js';
import { AuthService } from '../src/modules/auth/auth.service.js';
import type { LiveGateway } from '../src/modules/live/live.gateway.js';

const env = {
  APP_ENV: 'development', DATABASE_URL: 'postgres://localhost/test', JWT_SECRET: 'a'.repeat(32),
  MQTT_URL: 'mqtts://broker.test', MQTT_USER: 'admin', MQTT_PASSWORD: 'password',
};
const uid = randomUUID();
const sid = randomUUID();
const sign = (claims: object) => new SignJWT({ ...claims }).setAudience(env.APP_ENV)
  .setProtectedHeader({ alg: 'HS256' }).sign(new TextEncoder().encode(env.JWT_SECRET));

describe('account checks without external services', () => {
  it('requires both UUIDs and an expiration, and checks session activity only in full verification', async () => {
    const query = vi.fn().mockResolvedValue({ rowCount: 0 });
    const auth = new AuthService({ query } as unknown as Database, loadConfig(env), {} as LiveGateway);
    const exp = Math.floor(Date.now() / 1000) + 60;
    for (const claims of [{ sub: uid, sid }, { sid, exp }, { sub: uid, exp }, { sub: uid, sid: 'invalid', exp }]) {
      await expect(auth.verifyClaims(await sign(claims))).rejects.toMatchObject({ status: 401 });
    }
    const signed = await sign({ sub: uid, sid, exp });
    expect(await auth.verifyClaims(signed)).toEqual({ userId: uid, sessionId: sid, expiresAt: exp * 1000 });
    expect(query).not.toHaveBeenCalled();
    await expect(auth.verify(signed)).rejects.toMatchObject({ status: 401 });
    expect(query).toHaveBeenCalledOnce();
  });

  it('requires an authenticated HTTPS mail provider before issuing any email token', async () => {
    const token = 'z'.repeat(32);
    expect(() => loadConfig({ ...env, MAIL_WEBHOOK_TOKEN: token })).toThrow();
    expect(() => loadConfig({ ...env, MAIL_WEBHOOK_URL: 'https://mail.test' })).toThrow();
    expect(() => loadConfig({ ...env, MAIL_WEBHOOK_URL: 'http://mail.test', MAIL_WEBHOOK_TOKEN: token })).toThrow();
    const query = vi.fn();
    const auth = new AuthService({ query } as unknown as Database, loadConfig(env), {} as LiveGateway);
    expect(() => auth.forgotPassword('account@example.org')).toThrow('mail_unavailable');
    await expect(auth.requestVerification(uid)).rejects.toMatchObject({ status: 503 });
    expect(query).not.toHaveBeenCalled();
  });
});
