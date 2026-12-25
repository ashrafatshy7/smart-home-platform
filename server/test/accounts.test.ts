import { SignJWT } from 'jose';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';

import { password, startTest, type Test } from './harness.js';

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
      return new SignJWT({ sid: claims.sid }).setProtectedHeader({ alg: 'HS256' }).setSubject(claims.sub).setIssuer(t.c.PUBLIC_URL).setAudience(aud).setExpirationTime(exp).sign(new TextEncoder().encode(secret));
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
    const next = await t.api('POST', '/v1/auth/refresh', { refreshToken: p.refreshToken });
    expect(next.status).toBe(200);
    expect(next.body.refreshToken).not.toBe(p.refreshToken);
    // A lost answer: the same token works again for a moment.
    expect((await t.api('POST', '/v1/auth/refresh', { refreshToken: p.refreshToken })).status).toBe(200);
    // Much later it can only be a stolen copy.
    await t.db.query("UPDATE refresh_tokens SET used_at = now() - interval '5 minutes' WHERE used_at IS NOT NULL");
    expect((await t.api('POST', '/v1/auth/refresh', { refreshToken: p.refreshToken })).status).toBe(401);
    expect((await t.api('POST', '/v1/auth/refresh', { refreshToken: next.body.refreshToken })).status).toBe(401);
    expect((await t.api('GET', '/v1/devices', undefined, next.body.accessToken)).status).toBe(401);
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
