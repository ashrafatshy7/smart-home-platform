import { describe, expect, it, vi } from 'vitest';

import { hashPassword, verifyPassword } from '../src/shared/crypto.js';
import { limiter } from '../src/shared/limiter.js';

describe('the limit on slow work', () => {
  it('runs a few at a time, in order, and goes on after a failure', async () => {
    const run = limiter(2, 1000);
    const started: number[] = [];
    const finish: ((fail?: Error) => void)[] = [];
    const jobs = [0, 1, 2, 3].map((n) => run(() => new Promise<number>((resolve, reject) => {
      started.push(n);
      finish[n] = (e) => (e ? reject(e) : resolve(n));
    })));
    expect(started).toEqual([0, 1]);
    finish[1]!(new Error('failed'));
    await expect(jobs[1]).rejects.toThrow('failed');
    expect(started).toEqual([0, 1, 2]);
    finish[0]!();
    await vi.waitFor(() => expect(started).toEqual([0, 1, 2, 3]));
    finish[2]!();
    finish[3]!();
    expect(await Promise.all([jobs[0], jobs[2], jobs[3]])).toEqual([0, 2, 3]);
  });

  it('refuses what waited too long, and keeps its places', async () => {
    vi.useFakeTimers();
    try {
      const run = limiter(1, 1000);
      let finish!: () => void;
      const first = run(() => new Promise<void>((r) => (finish = r)));
      const late = vi.fn(async () => undefined);
      const refused = expect(run(late)).rejects.toMatchObject({ status: 503, code: 'temporarily_unavailable' });
      await vi.advanceTimersByTimeAsync(1000);
      await refused;
      finish();
      await first;
      expect(late).not.toHaveBeenCalled();
      expect(await run(async () => 'next')).toBe('next');
    } finally {
      vi.useRealTimers();
    }
  });

  it('leaves passwords working when many are checked at once', async () => {
    const stored = await hashPassword('correct horse battery');
    const results = await Promise.all(['correct horse battery', 'wrong', 'correct horse battery', 'wrong'].map((p) => verifyPassword(p, stored)));
    expect(results).toEqual([true, false, true, false]);
  });
});
