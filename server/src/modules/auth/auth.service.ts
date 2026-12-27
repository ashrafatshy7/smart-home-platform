// Sign-in: e-mail + password, a short access token (15 min) and a refresh token
// that is replaced on every use.
import { createHmac } from 'node:crypto';
import { jwtVerify, SignJWT } from 'jose';

import type { Config } from '../../config/config.js';
import { type Database, type Queryable, transaction } from '../../database/database.js';
import { hashPassword, randomToken, sha256, verifyPassword } from '../../shared/crypto.js';
import { ApiError } from '../../shared/errors.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as users from '../users/users.repository.js';
import * as sessions from './auth.repository.js';
import { accessClaims, type Login } from './auth.schema.js';

const ACCESS_S = 15 * 60;
const REFRESH_DAYS = 60;
// A phone that lost the answer can retrieve the same pair for a short time.
const REUSE_GRACE_S = 30;
const EMAIL_TOKEN_S = 15 * 60;

export type Identity = { userId: string; sessionId: string; expiresAt: number };
export type Tokens = { accessToken: string; expiresInS: number; refreshToken: string };

export class AuthService {
  private readonly key: Uint8Array;
  private readonly refreshKey: Buffer;
  // Compared against when the e-mail does not exist, so both cases take as long.
  private readonly dummyHash = hashPassword(randomToken());

  constructor(
    private readonly db: Database,
    private readonly c: Config,
    private readonly live: LiveGateway,
  ) {
    this.key = new TextEncoder().encode(c.JWT_SECRET);
    this.refreshKey = createHmac('sha256', this.key).update('refresh token rotation v1').digest();
  }

  async register(b: Login): Promise<Tokens> {
    const hash = await hashPassword(b.password);
    return transaction(this.db, async (tx) => {
      const userId = await users.insert(tx, b.email, hash);
      if (!userId) throw new ApiError(409, 'email_taken');
      return this.startSession(tx, userId, b.clientName, hash);
    });
  }

  async login(b: Login): Promise<Tokens> {
    const user = await users.findLogin(this.db, b.email);
    const ok = await verifyPassword(b.password, user?.passwordHash ?? (await this.dummyHash));
    if (!ok || !user) throw new ApiError(401, 'wrong_credentials');
    return transaction(this.db, (tx) => this.startSession(tx, user.id, b.clientName, user.passwordHash));
  }

  async refresh(refreshToken: string): Promise<Tokens> {
    const hash = sha256(refreshToken);
    const result = await transaction(this.db, async (tx) => {
      const t = await sessions.lockRefreshToken(tx, hash, REUSE_GRACE_S);
      if (!t) throw new ApiError(401, 'unauthorized');
      if (t.replay) {
        await sessions.revokeSession(tx, t.sessionId);
        return { revoked: t };
      }
      // Deterministic successor for retries. The database holds only its hash.
      const next = createHmac('sha256', this.refreshKey).update(refreshToken).digest('base64url');
      const nextHash = sha256(next);
      if (t.usedAt && !(await sessions.isCurrentRefreshToken(tx, t.sessionId, nextHash))) {
        throw new ApiError(401, 'unauthorized');
      }
      const usedAt = t.usedAt ?? (await sessions.rotateRefreshToken(tx, hash, nextHash, REFRESH_DAYS));
      return { tokens: await this.sign(t.userId, t.sessionId, next, usedAt) };
    });
    if (result.revoked) {
      const { userId, sessionId } = result.revoked;
      this.live.drop(userId, (id) => id === sessionId);
      throw new ApiError(401, 'unauthorized');
    }
    return result.tokens;
  }

  async logout(who: Identity) {
    await sessions.revokeSession(this.db, who.sessionId);
    this.live.drop(who.userId, (sessionId) => sessionId === who.sessionId);
  }

  async requestVerification(userId: string) {
    const send = this.mailer();
    const token = randomToken();
    const to = await users.requestVerification(this.db, userId, sha256(token), EMAIL_TOKEN_S);
    if (to) await send(to, 'verify-email', token);
  }

  async verifyEmail(userId: string, token: string) {
    if (!(await users.verifyEmail(this.db, userId, sha256(token)))) throw new ApiError(400, 'invalid_email_token');
  }

  forgotPassword(email: string) {
    const send = this.mailer();
    const token = randomToken();
    // Return the same 202 before lookup/delivery for unknown and known addresses.
    void users.requestPasswordReset(this.db, email, sha256(token), EMAIL_TOKEN_S)
      .then((to) => to ? send(to, 'reset-password', token) : undefined)
      .catch(() => console.error('Password recovery request failed'));
  }

  async resetPassword(token: string, newPassword: string) {
    const hash = sha256(token);
    // Avoid an expensive scrypt on arbitrary input. The update rechecks atomically.
    if (!(await users.resetTokenValid(this.db, hash))) throw new ApiError(400, 'invalid_email_token');
    const passwordHash = await hashPassword(newPassword);
    const userId = await transaction(this.db, async (tx) => {
      const id = await users.resetPassword(tx, hash, passwordHash);
      if (!id) throw new ApiError(400, 'invalid_email_token');
      await sessions.revokeSessions(tx, id);
      return id;
    });
    this.live.drop(userId);
  }

  // Use on its own only when the data query also enforces an active session.
  async verifyClaims(accessToken: string): Promise<Identity> {
    const payload = await jwtVerify(accessToken, this.key, { algorithms: ['HS256'], audience: this.c.APP_ENV }).then(
      (r) => r.payload,
      () => null,
    );
    const claims = accessClaims.safeParse(payload);
    if (!claims.success) throw new ApiError(401, 'unauthorized');
    return { userId: claims.data.sub, sessionId: claims.data.sid, expiresAt: claims.data.exp * 1000 };
  }

  async verify(accessToken: string): Promise<Identity> {
    const who = await this.verifyClaims(accessToken);
    if (!(await sessions.sessionIsActive(this.db, who.sessionId, who.userId)) || who.expiresAt <= Date.now()) {
      throw new ApiError(401, 'unauthorized');
    }
    return who;
  }

  async endOtherSessions(tx: Queryable, who: Identity) {
    await sessions.revokeSessions(tx, who.userId, who.sessionId);
  }

  async cleanUp() {
    await sessions.deleteExpired(this.db);
  }

  private mailer() {
    const { MAIL_WEBHOOK_URL: url, MAIL_WEBHOOK_TOKEN: key } = this.c;
    if (!url || !key) throw new ApiError(503, 'mail_unavailable');
    return async (to: string, purpose: 'verify-email' | 'reset-password', token: string) => {
      try {
        const response = await fetch(url, {
          method: 'POST',
          headers: { authorization: `Bearer ${key}`, 'content-type': 'application/json' },
          body: JSON.stringify({ to, purpose, token, expiresInS: EMAIL_TOKEN_S }),
          signal: AbortSignal.timeout(5000),
          redirect: 'error',
        });
        await response.body?.cancel();
        if (!response.ok) throw new Error();
      } catch {
        throw new ApiError(503, 'mail_unavailable');
      }
    };
  }

  private async startSession(tx: Queryable, userId: string, clientName: string, hash: string) {
    const sessionId = await sessions.insertSession(tx, userId, clientName, hash);
    if (!sessionId) throw new ApiError(401, 'wrong_credentials');
    const refreshToken = randomToken();
    await sessions.insertRefreshToken(tx, sha256(refreshToken), sessionId, REFRESH_DAYS);
    return this.sign(userId, sessionId, refreshToken, new Date());
  }

  private async sign(userId: string, sessionId: string, refreshToken: string, issued: Date): Promise<Tokens> {
    const iat = Math.floor(issued.getTime() / 1000);
    const accessToken = await new SignJWT({ sid: sessionId })
      .setProtectedHeader({ alg: 'HS256' })
      .setSubject(userId)
      .setAudience(this.c.APP_ENV)
      .setIssuedAt(iat)
      .setExpirationTime(iat + ACCESS_S)
      .sign(this.key);
    return { accessToken, expiresInS: iat + ACCESS_S - Math.floor(Date.now() / 1000), refreshToken };
  }
}
