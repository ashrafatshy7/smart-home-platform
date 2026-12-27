// Needs neither a database nor a broker.
import { setTimeout as sleep } from 'node:timers/promises';
import { describe, expect, it, vi } from 'vitest';

import type { Report } from '../src/mqtt/bus.js';
import { ReportQueue } from '../src/mqtt/reportQueue.js';

const state = (deviceId: string, rev: number): Report => ({ deviceId, rev, state: { channels: [] } });
const status = (deviceId: string, online: boolean): Report => ({ deviceId, online });

function setup(limit: number, fail?: (r: Report) => boolean) {
  const done: Report[] = [];
  const running: string[] = [];
  let most = 0;
  const q = new ReportQueue(limit, async (r) => {
    expect(running).not.toContain(r.deviceId); // never two of one device
    running.push(r.deviceId);
    most = Math.max(most, running.length);
    await sleep(5);
    running.splice(running.indexOf(r.deviceId), 1);
    if (fail?.(r)) throw new Error('no database');
    done.push(r);
  });
  return { q, done, most: () => most };
}

describe('reports of the controllers', () => {
  it('are handled side by side, but not more than the limit', async () => {
    const t = setup(3);
    for (let i = 0; i < 20; i++) t.q.add(state(`d${i}`, 1));
    await t.q.drained();
    expect(t.done).toHaveLength(20);
    expect(t.most()).toBe(3);
  });

  it('end with the newest of each kind, without those in between', async () => {
    const t = setup(3);
    for (let rev = 1; rev <= 50; rev++) t.q.add(state('a', rev));
    t.q.add(state('a', 7)); // an old one that came late
    t.q.add(status('a', true));
    t.q.add(status('a', false));
    await t.q.drained();
    expect(t.done).toEqual([state('a', 1), { ...state('a', 50), online: false }]);
  });

  it('saves an online signal with its state in one write when both waited', async () => {
    const t = setup(1);
    t.q.add(state('busy', 1));
    t.q.add(state('a', 10));
    t.q.add(status('a', true));
    t.q.add(state('a', 3));
    expect(t.q.metrics()).toMatchObject({ reportsWaiting: 1, reportsBusy: 1 });
    await t.q.drained();
    expect(t.done).toEqual([state('busy', 1), { ...state('a', 10), online: true }]);
  });

  it('discards queued writes on handover, and waits for any previous write', async () => {
    const t = setup(1);
    t.q.add(state('a', 1));
    t.q.add(state('a', 2));
    t.q.add(status('b', true));
    await t.q.forget('a');
    expect(t.done).toEqual([state('a', 1)]);
    await t.q.drained();
    expect(t.done).toEqual([state('a', 1), status('b', true)]);
  });

  it('go on after one that failed', async () => {
    const log = vi.spyOn(console, 'error').mockImplementation(() => undefined);
    const t = setup(1, (r) => r.deviceId === 'bad');
    t.q.add(state('bad', 1));
    t.q.add(state('good', 1));
    await t.q.drained();
    expect(t.done).toEqual([state('good', 1)]);
    expect(t.q.metrics()).toMatchObject({ reportsWaiting: 0, reportsBusy: 0, reportFailures: 1 });
    expect(log).toHaveBeenCalledOnce();
    log.mockRestore();
    await t.q.drained(); // nothing to wait for
  });
});
