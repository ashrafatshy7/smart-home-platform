import { createHash, randomBytes, scrypt, type ScryptOptions, timingSafeEqual } from 'node:crypto';

import { limiter } from './limiter.js';

// scrypt with OWASP's 32 MiB parameter set.
const N = 2 ** 15;
const R = 8;
const P = 3;
const KEY_LEN = 32;

// Node has 4 threads for slow work, and checking the token of every request needs
// one too. Passwords use at most half of them, so many sign-ins at once do not hold
// up everybody else. The app gives up after 12 s: a later start would be for nobody.
const inTurn = limiter(2, 8000);

const derive = (password: string, salt: Buffer, len: number, o: ScryptOptions) =>
  inTurn(
    () =>
      new Promise<Buffer>((resolve, reject) =>
        scrypt(password.normalize('NFKC'), salt, len, o, (err, key) => (err ? reject(err) : resolve(key))),
      ),
  );

export async function hashPassword(password: string): Promise<string> {
  const salt = randomBytes(16);
  const key = await derive(password, salt, KEY_LEN, { N, r: R, p: P, maxmem: 64 * 1024 * 1024 });
  return ['scrypt', N, R, P, salt.toString('base64'), key.toString('base64')].join('$');
}

export async function verifyPassword(password: string, stored: string): Promise<boolean> {
  const [kind, n, r, p, salt, key] = stored.split('$');
  if (kind !== 'scrypt' || !salt || !key) return false;
  const expected = Buffer.from(key, 'base64');
  const o = { N: Number(n), r: Number(r), p: Number(p) };
  const actual = await derive(password, Buffer.from(salt, 'base64'), expected.length, { ...o, maxmem: 256 * o.N * o.r });
  return timingSafeEqual(actual, expected);
}

export const randomToken = () => randomBytes(32).toString('base64url');
// Only for secrets with full entropy (random tokens, device keys), never for passwords.
export const sha256 = (v: string) => createHash('sha256').update(v).digest();
export const sameHash = (a: Buffer, b: Buffer) => a.length === b.length && timingSafeEqual(a, b);
