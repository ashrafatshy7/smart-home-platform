// Sign-in: e-mail + password, a short access token (15 min) and a refresh token
// that is replaced on every use.
import { jwtVerify, SignJWT } from 'jose';

import type { Config } from '../../config/config.js';
import { type Database, type Queryable, transaction } from '../../database/database.js';
import { hashPassword, randomToken, sha256, verifyPassword } from '../../shared/crypto.js';
import { ApiError } from '../../shared/errors.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as users from '../users/users.repository.js';
import * as sessions from './auth.repository.js';
import type { Login } from './auth.schema.js';

const ACCESS_S = 15 * 60;
const REFRESH_DAYS = 60;
// A phone that lost the answer may use the same refresh token once more.
const REUSE_GRACE_MS = 30_000;

export type Identity = { userId: string; sessionId: string; expiresAt: number };
export type Tokens = { accessToken: string; expiresInS: number; refreshToken: string };

export class AuthService {
  private readonly key: Uint8Array;
  // Compared against when the e-mail does not exist, so both cases take as long.
  private readonly dummyHash = hashPassword(randomToken());

  constructor(
    private readonly db: Database,
    private readonly c: Config,
    private readonly live: LiveGateway,
  ) {
    this.key = new TextEncoder().encode(c.JWT_SECRET);
  }

  async register(b: Login): Promise<Tokens> {
    const hash = await hashPassword(b.password);
    return transaction(this.db, async (tx) => {
      const userId = await users.insert(tx, b.email, hash);
      if (!userId) throw new ApiError(409, 'email_taken');
      return this.startSession(tx, userId, b.clientName);
    });
  }

  async login(b: Login): Promise<Tokens> {
    const user = await users.findLogin(this.db, b.email);
    const ok = await verifyPassword(b.password, user?.passwordHash ?? (await this.dummyHash));
    if (!ok || !user) throw new ApiError(401, 'wrong_credentials');
    return transaction(this.db, (tx) => this.startSession(tx, user.id, b.clientName));
  }

  async refresh(refreshToken: string): Promise<Tokens> {
    const hash = sha256(refreshToken);
    const tokens = await transaction(this.db, async (tx) => {
      const t = await sessions.lockRefreshToken(tx, hash);
      if (!t) return null;
      if (t.usedAt && Date.now() - t.usedAt.getTime() > REUSE_GRACE_MS) {
        // An old token came back: somebody has a copy. End this phone's session.
        await sessions.revokeSession(tx, t.sessionId);
        return null;
      }
      await sessions.markRefreshTokenUsed(tx, hash);
      return this.issueTokens(tx, t.userId, t.sessionId);
    });
    if (!tokens) throw new ApiError(401, 'unauthorized');
    return tokens;
  }

  async logout(who: Identity) {
    await sessions.revokeSession(this.db, who.sessionId);
    this.live.drop(who.userId, (sessionId) => sessionId === who.sessionId);
  }

  // Throws 401 unless the token is valid, for this environment, and its session still exists.
  async verify(accessToken: string): Promise<Identity> {
    const payload = await jwtVerify(accessToken, this.key, { algorithms: ['HS256'], audience: this.c.APP_ENV }).then(
      (r) => r.payload,
      () => null,
    );
    if (!payload || !(await sessions.sessionIsActive(this.db, payload.sid, payload.sub))) throw new ApiError(401, 'unauthorized');
    return { userId: payload.sub!, sessionId: String(payload.sid), expiresAt: (payload.exp ?? 0) * 1000 };
  }

  async endOtherSessions(tx: Queryable, who: Identity) {
    await sessions.revokeOtherSessions(tx, who.userId, who.sessionId);
  }

  async cleanUp() {
    await sessions.deleteExpired(this.db);
  }

  private async startSession(tx: Queryable, userId: string, clientName: string) {
    return this.issueTokens(tx, userId, await sessions.insertSession(tx, userId, clientName));
  }

  private async issueTokens(tx: Queryable, userId: string, sessionId: string): Promise<Tokens> {
    const refreshToken = randomToken();
    await sessions.insertRefreshToken(tx, sha256(refreshToken), sessionId, REFRESH_DAYS);
    const accessToken = await new SignJWT({ sid: sessionId })
      .setProtectedHeader({ alg: 'HS256' })
      .setSubject(userId)
      .setAudience(this.c.APP_ENV)
      .setIssuedAt()
      .setExpirationTime(`${ACCESS_S}s`)
      .sign(this.key);
    return { accessToken, expiresInS: ACCESS_S, refreshToken };
  }
}
