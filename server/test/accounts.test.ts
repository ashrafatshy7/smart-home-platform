import { SignJWT } from 'jose';
import { afterAll, beforeAll, describe, expect, it, vi } from 'vitest';

import { password, startTest, type Test, waitFor } from './support/harness.js';

let t: Test;
beforeAll(async () => void (t = await startTest()));
afterAll(() => t.stop());

describe('accounts', () => {
  it('signs up, signs in on a second phone and shows the same account', async () => {
    const a = await t.phone('Dana@Example.org');
    const b = await t.phone('dana@example.org', 'login');
    const me = await a.call('GET', '/v1/me');
    expect(me.body.email).toBe('dana@example.org');
    expect((await b.call('GET', '/v1/me')).body.id).toBe(me.body.id);
  });

  it('allows one account per e-mail, whatever the capitals', async () => {
    await t.phone('one@example.org');
    expect(await t.api('POST', '/v1/auth/register', { email: 'ONE@example.org', password })).toEqual({ status: 409, body: { error: 'email_taken' } });
  });

  it('stores neither passwords nor tokens in readable form', async () => {
    const p = await t.phone('stored@example.org');
    const { rows } = await t.db.query("SELECT password_hash FROM users WHERE email = 'stored@example.org'");
    expect(rows[0].password_hash).toMatch(/^scrypt\$/);
    const all = JSON.stringify([rows, (await t.db.query("SELECT encode(token_hash, 'escape') FROM refresh_tokens")).rows]);
    expect(all).not.toContain(password);
    expect(all).not.toContain(p.refreshToken);
  });

  it('refuses a weak password and a broken request', async () => {
    expect((await t.api('POST', '/v1/auth/register', { email: 'weak@example.org', password: 'short' })).body).toEqual({ error: 'bad_request', fields: ['password'] });
    expect((await t.api('POST', '/v1/auth/login', { email: ['x'], password: { $ne: 1 } })).status).toBe(400);
  });

  it('answers a wrong password and an unknown e-mail the same way', async () => {
    await t.phone('known@example.org');
    const wrong = await t.api('POST', '/v1/auth/login', { email: 'known@example.org', password: 'not the password' });
    const unknown = await t.api('POST', '/v1/auth/login', { email: 'nobody@example.org', password: 'not the password' });
    expect(wrong).toEqual({ status: 401, body: { error: 'wrong_credentials' } });
    expect(unknown).toEqual(wrong);
  });

  it('stops password guessing on one account, even from many addresses', async () => {
    await t.phone('guess@example.org');
    const codes: number[] = [];
    for (let i = 0; i < 12; i++) codes.push((await t.api('POST', '/v1/auth/login', { email: 'guess@example.org', password: `guess number ${i}` })).status);
    expect(codes.slice(0, 10)).toEqual(Array(10).fill(401));
    expect(codes.slice(10)).toEqual([429, 429]);
  });

  it('refuses every request without a valid access token', async () => {
    const p = await t.phone('jwt@example.org');
    const [, payload] = p.token.split('.');
    const none = `${Buffer.from('{"alg":"none"}').toString('base64url')}.${payload}.`;
    const sign = (secret: string, aud: string, exp: string) => {
      const claims = JSON.parse(Buffer.from(payload!, 'base64url').toString());
      return new SignJWT({ sid: claims.sid }).setProtectedHeader({ alg: 'HS256' }).setSubject(claims.sub).setAudience(aud).setExpirationTime(exp).sign(new TextEncoder().encode(secret));
    };
    const good = await sign(t.c.JWT_SECRET, 'development', '1m');
    expect((await t.api('GET', '/v1/devices', undefined, good)).status).toBe(200);
    const bad = [
      undefined,
      'x',
      none,
      await sign('another secret, also long enough to be used', 'development', '1m'),
      await sign(t.c.JWT_SECRET, 'production', '1m'), // from the other environment
      await sign(t.c.JWT_SECRET, 'development', '-1m'), // expired
    ];
    for (const token of bad) expect((await t.api('GET', '/v1/devices', undefined, token)).status).toBe(401);
  });

  it('replaces the refresh token on use, and ends the session when an old one comes back', async () => {
    const p = await t.phone('refresh@example.org');
    const other = await t.phone('refresh@example.org', 'login');
    const live = await p.live();
    const otherLive = await other.live();
    const refresh = (refreshToken: string) => t.api('POST', '/v1/auth/refresh', { refreshToken });
    const [next, retry] = await Promise.all([refresh(p.refreshToken), refresh(p.refreshToken)]);
    expect(next.status).toBe(200);
    expect(next.body.refreshToken).not.toBe(p.refreshToken);
    expect(retry.body.refreshToken).toBe(next.body.refreshToken);
    expect(retry.body.accessToken).toBe(next.body.accessToken);
    const later = await refresh(next.body.refreshToken);
    expect(later.status).toBe(200);
    // Even within the grace period, the grandparent cannot create a new branch.
    expect((await refresh(p.refreshToken)).status).toBe(401);
    expect((await t.api('GET', '/v1/devices', undefined, later.body.accessToken)).status).toBe(200);
    // Much later it can only be a stolen copy.
    await t.db.query("UPDATE refresh_tokens SET used_at = now() - interval '5 minutes' WHERE used_at IS NOT NULL");
    expect((await refresh(p.refreshToken)).status).toBe(401);
    expect((await refresh(later.body.refreshToken)).status).toBe(401);
    expect((await t.api('GET', '/v1/devices', undefined, next.body.accessToken)).status).toBe(401);
    await waitFor('replayed session disconnected', () => live.closed() === 4401);
    expect(otherLive.closed()).toBe(0);
    otherLive.ws.close();
  });

  it('signs out one phone only', async () => {
    const a = await t.phone('out@example.org');
    const b = await t.phone('out@example.org', 'login');
    const live = [await a.live(), await b.live()];
    expect((await a.call('POST', '/v1/auth/logout')).status).toBe(204);
    expect((await a.call('GET', '/v1/devices')).status).toBe(401);
    expect((await t.api('POST', '/v1/auth/refresh', { refreshToken: a.refreshToken })).status).toBe(401);
    expect((await b.call('GET', '/v1/devices')).status).toBe(200);
    expect(live.map((l) => l.closed())).toEqual([4401, 0]);
  });

  it('changes the password only with the old one, and signs out the other phones', async () => {
    const a = await t.phone('change@example.org');
    const b = await t.phone('change@example.org', 'login');
    const newPassword = 'a completely new one';
    expect((await a.call('POST', '/v1/me/password', { password: 'wrong wrong', newPassword })).status).toBe(403);
    expect((await a.call('POST', '/v1/me/password', { password, newPassword })).status).toBe(204);
    expect((await a.call('GET', '/v1/me')).status).toBe(200);
    expect((await b.call('GET', '/v1/me')).status).toBe(401);
    expect((await t.api('POST', '/v1/auth/login', { email: 'change@example.org', password })).status).toBe(401);
    expect((await t.api('POST', '/v1/auth/login', { email: 'change@example.org', password: newPassword })).status).toBe(200);
  });
});

describe('optional email verification and recovery', () => {
  it('requires a verified address, consumes each token once and signs out all phones after a reset', async () => {
    const mailbox: { to: string; purpose: string; token: string; expiresInS: number }[] = [];
    const url = 'https://mail.test/send';
    const key = 'test'.repeat(10);
    const fetch = globalThis.fetch;
    const send = vi.spyOn(globalThis, 'fetch').mockImplementation(async (input, init) => {
      if (input !== url) return fetch(input, init);
      expect(init?.redirect).toBe('error');
      expect(new Headers(init?.headers).get('authorization')).toBe(`Bearer ${key}`);
      mailbox.push(JSON.parse(String(init?.body)));
      return new Response(null, { status: 204 });
    });
    const old = { MAIL_WEBHOOK_URL: t.c.MAIL_WEBHOOK_URL, MAIL_WEBHOOK_TOKEN: t.c.MAIL_WEBHOOK_TOKEN };
    try {
      Object.assign(t.c, { MAIL_WEBHOOK_URL: url, MAIL_WEBHOOK_TOKEN: key });
      const email = 'recovery@example.org';
      const a = await t.phone(email);
      const b = await t.phone(email, 'login');
      const other = await t.phone('separate@example.org');
      const live = [await a.live(), await b.live()];
      const newPassword = 'recovered account password';
      const forgot = (email: string) => t.api('POST', '/v1/auth/forgot-password', { email });
      const reset = (token: string) => t.api('POST', '/v1/auth/reset-password', { token, newPassword });
      const verify = '/v1/auth/verify-email';
      expect(await forgot('absent@example.org')).toEqual({ status: 202, body: null });
      expect(await forgot(email)).toEqual({ status: 202, body: null });
      expect((await a.call('GET', '/v1/me')).body.emailVerified).toBe(false);
      expect((await a.call('POST', '/v1/auth/request-verification')).status).toBe(202);
      expect(mailbox).toEqual([{ to: email, purpose: 'verify-email', token: expect.any(String), expiresInS: 900 }]);
      const { token } = mailbox[0]!;
      expect((await reset(token)).status).toBe(400);
      expect((await other.call('POST', verify, { token })).status).toBe(400);
      expect((await a.call('POST', verify, { token })).status).toBe(204);
      expect((await a.call('POST', verify, { token })).status).toBe(400);
      expect((await a.call('GET', '/v1/me')).body.emailVerified).toBe(true);
      expect(await forgot(email)).toEqual({ status: 202, body: null });
      const message = await waitFor('recovery token', () => mailbox[1]);
      expect(message).toMatchObject({ to: email, purpose: 'reset-password', expiresInS: 900 });
      await t.db.query("UPDATE users SET reset_expires_at = now() - interval '1 minute' WHERE email = $1", [email]);
      expect((await reset(message.token)).status).toBe(400);
      expect((await forgot(email)).status).toBe(202);
      const latest = await waitFor('replacement token', () => mailbox[2]);
      expect((await forgot(email)).status).toBe(429);
      const results = await Promise.all([reset(latest.token), reset(latest.token)]);
      expect(results.map((r) => r.status).sort()).toEqual([204, 400]);
      await waitFor('all sessions disconnected', () => live.every((l) => l.closed() === 4401));
      expect((await a.call('GET', '/v1/me')).status).toBe(401);
      expect((await t.api('POST', '/v1/auth/refresh', { refreshToken: b.refreshToken })).status).toBe(401);
      expect((await t.api('POST', '/v1/auth/login', { email, password })).status).toBe(401);
      expect((await t.api('POST', '/v1/auth/login', { email, password: newPassword })).status).toBe(200);
    } finally {
      Object.assign(t.c, old);
      send.mockRestore();
    }
  });
});
