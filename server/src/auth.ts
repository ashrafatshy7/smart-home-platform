// Accounts and sign-in: e-mail + password, a short access token (15 min) and a
// refresh token that is replaced on every use.
import { Router, type NextFunction, type Request, type Response } from 'express';
import { jwtVerify, SignJWT } from 'jose';
import { z } from 'zod';

import type { Config } from './config.js';
import { hashPassword, randomToken, sha256, verifyPassword } from './crypto.js';
import { type Db, transaction, type Tx } from './db.js';
import { ApiError } from './errors.js';
import { limiter } from './limits.js';
import type { Live } from './live.js';

const ACCESS_S = 15 * 60;
const REFRESH_DAYS = 60;
// A phone that lost the answer may use the same refresh token once more.
const REUSE_GRACE_MS = 30_000;

const email = z.string().trim().toLowerCase().pipe(z.email().max(254));
export const newPassword = z.string().min(10).max(128);
const credentials = z.object({
  email,
  password: newPassword,
  clientName: z.string().max(60).default(''),
});
const refreshBody = z.object({ refreshToken: z.string().min(20).max(100) });

export type Identity = { userId: string; sessionId: string; expiresAt: number };

export class Auth {
  private readonly key: Uint8Array;
  // Compared against when the e-mail does not exist, so both cases take as long.
  private readonly dummyHash = hashPassword(randomToken());

  constructor(
    private readonly db: Db,
    private readonly c: Config,
    private readonly live: Live,
  ) {
    this.key = new TextEncoder().encode(c.JWT_SECRET);
  }

  // Throws 401 unless the token is valid, for this environment, and its session still exists.
  async verify(token: string): Promise<Identity> {
    let sub: string | undefined;
    let sid: unknown;
    let exp = 0;
    try {
      const { payload } = await jwtVerify(token, this.key, {
        algorithms: ['HS256'],
        issuer: this.c.PUBLIC_URL,
        audience: this.c.APP_ENV,
      });
      sub = payload.sub;
      sid = payload.sid;
      exp = payload.exp ?? 0;
    } catch {
      throw new ApiError(401, 'unauthorized');
    }
    const { rowCount } = await this.db.query(
      'SELECT 1 FROM sessions WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL',
      [sid, sub],
    );
    if (!rowCount) throw new ApiError(401, 'unauthorized');
    return { userId: sub!, sessionId: String(sid), expiresAt: exp * 1000 };
  }

  require = async (req: Request, res: Response, next: NextFunction) => {
    const m = /^Bearer (\S+)$/.exec(req.headers.authorization ?? '');
    if (!m) throw new ApiError(401, 'unauthorized');
    res.locals.auth = await this.verify(m[1]!);
    next();
  };

  private async tokens(tx: Tx, userId: string, sessionId: string) {
    const refreshToken = randomToken();
    await tx.query(
      `INSERT INTO refresh_tokens (token_hash, session_id, expires_at) VALUES ($1, $2, now() + make_interval(days => $3))`,
      [sha256(refreshToken), sessionId, REFRESH_DAYS],
    );
    const accessToken = await new SignJWT({ sid: sessionId })
      .setProtectedHeader({ alg: 'HS256' })
      .setSubject(userId)
      .setIssuer(this.c.PUBLIC_URL)
      .setAudience(this.c.APP_ENV)
      .setIssuedAt()
      .setExpirationTime(`${ACCESS_S}s`)
      .sign(this.key);
    return { accessToken, expiresInS: ACCESS_S, refreshToken };
  }

  private async signIn(tx: Tx, userId: string, clientName: string) {
    const { rows } = await tx.query<{ id: string }>(
      'INSERT INTO sessions (user_id, client_name) VALUES ($1, $2) RETURNING id',
      [userId, clientName],
    );
    return this.tokens(tx, userId, rows[0]!.id);
  }

  routes(): Router {
    const r = Router();
    const perIp = limiter({ minutes: 1, limit: 30 });
    // Guessing one account's password from many addresses is limited as well.
    const perAccount = limiter({
      minutes: 15,
      limit: 10,
      failuresOnly: true,
      key: (req) => String(req.body?.email ?? '').trim().toLowerCase().slice(0, 254),
    });

    r.post('/register', perIp, async (req, res) => {
      const b = credentials.parse(req.body);
      const hash = await hashPassword(b.password);
      const out = await transaction(this.db, async (tx) => {
        const { rows } = await tx.query<{ id: string }>(
          'INSERT INTO users (email, password_hash) VALUES ($1, $2) ON CONFLICT DO NOTHING RETURNING id',
          [b.email, hash],
        );
        if (!rows[0]) throw new ApiError(409, 'email_taken');
        return this.signIn(tx, rows[0].id, b.clientName);
      });
      res.status(201).json(out);
    });

    r.post('/login', perIp, perAccount, async (req, res) => {
      const b = credentials.extend({ password: z.string().max(128) }).parse(req.body);
      const { rows } = await this.db.query<{ id: string; password_hash: string }>(
        'SELECT id, password_hash FROM users WHERE lower(email) = $1',
        [b.email],
      );
      const ok = await verifyPassword(b.password, rows[0]?.password_hash ?? (await this.dummyHash));
      if (!ok || !rows[0]) throw new ApiError(401, 'wrong_credentials');
      const user = rows[0];
      res.json(await transaction(this.db, (tx) => this.signIn(tx, user.id, b.clientName)));
    });

    r.post('/refresh', perIp, async (req, res) => {
      const { refreshToken } = refreshBody.parse(req.body);
      const out = await transaction(this.db, async (tx) => {
        const { rows } = await tx.query<{ session_id: string; user_id: string; used_at: Date | null; valid: boolean }>(
          `SELECT t.session_id, s.user_id, t.used_at, (t.expires_at > now() AND s.revoked_at IS NULL) AS valid
             FROM refresh_tokens t JOIN sessions s ON s.id = t.session_id
            WHERE t.token_hash = $1 FOR UPDATE`,
          [sha256(refreshToken)],
        );
        const t = rows[0];
        if (!t?.valid) return null;
        if (t.used_at && Date.now() - t.used_at.getTime() > REUSE_GRACE_MS) {
          // An old token came back: somebody has a copy. End this phone's session.
          await tx.query('UPDATE sessions SET revoked_at = now() WHERE id = $1', [t.session_id]);
          return null;
        }
        await tx.query('UPDATE refresh_tokens SET used_at = coalesce(used_at, now()) WHERE token_hash = $1', [sha256(refreshToken)]);
        return this.tokens(tx, t.user_id, t.session_id);
      });
      if (!out) throw new ApiError(401, 'unauthorized');
      res.json(out);
    });

    r.post('/logout', this.require, async (_req, res) => {
      const a = res.locals.auth as Identity;
      await this.db.query('UPDATE sessions SET revoked_at = now() WHERE id = $1', [a.sessionId]);
      this.live.drop(a.userId, (sessionId) => sessionId === a.sessionId);
      res.status(204).end();
    });
    return r;
  }
}
