import { EventEmitter, once } from 'node:events';
import { type AddressInfo, createServer, type Socket } from 'node:net';
import mqtt from 'mqtt';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { type Database, reopenAtOnce, transaction } from '../src/database/database.js';
import { reconnectAtOnce, reconnectOptions } from '../src/mqtt/reconnect.js';

afterEach(() => void vi.restoreAllMocks());

describe('a lost broker connection', () => {
  // Accepts every login (CONNACK) while `up`, otherwise hangs up.
  async function startBroker() {
    const b = { up: true, attempts: [] as number[], socket: undefined as Socket | undefined };
    const server = createServer((s) => {
      b.attempts.push(performance.now());
      s.on('error', () => {});
      if (!b.up) return void s.destroy();
      b.socket = s;
      s.once('data', () => s.write(Buffer.from([0x20, 2, 0, 0])));
    }).listen(0, '127.0.0.1');
    await once(server, 'listening');
    const client = await mqtt.connectAsync(`mqtt://127.0.0.1:${(server.address() as AddressInfo).port}`, reconnectOptions);
    client.on('error', () => {});
    reconnectAtOnce(client);
    return { b, client, stop: async () => { await client.endAsync(true); server.close(); } };
  }
  const later = (ms: number) => { const now = Date.now(); vi.spyOn(Date, 'now').mockReturnValue(now + ms); };

  it('is opened again at once, and then every second', async () => {
    const { b, client, stop } = await startBroker();
    try {
      later(60_000);
      b.up = false;
      const lost = performance.now();
      b.socket!.resetAndDestroy();
      await vi.waitFor(() => expect(b.attempts).toHaveLength(3), 4000);
      expect(b.attempts[1]! - lost).toBeLessThan(500);
      expect(b.attempts[2]! - b.attempts[1]!).toBeGreaterThan(900);
      b.up = true;
      await vi.waitFor(() => expect(client.connected).toBe(true), 3000);
    } finally {
      await stop();
    }
  });

  it('waits when it had only just been opened', async () => {
    const { b, stop } = await startBroker();
    try {
      const lost = performance.now();
      b.socket!.resetAndDestroy();
      await vi.waitFor(() => expect(b.attempts).toHaveLength(2), 3000);
      expect(b.attempts[1]! - lost).toBeGreaterThan(900);
    } finally {
      await stop();
    }
  });
});

describe('a lost database connection', () => {
  it('fails only the transaction that was using it', async () => {
    const logged = vi.spyOn(console, 'error').mockImplementation(() => {});
    let connected = true;
    const query = vi.fn(async () => { if (!connected) throw new Error('not queryable'); });
    const tx = Object.assign(new EventEmitter(), { query, release: vi.fn() });
    const db = { connect: async () => tx } as unknown as Database;
    await expect(transaction(db, async (q) => {
      connected = false;
      tx.emit('error', new Error('terminating connection')); // throws when nobody listens
      await q.query('SELECT 1');
    })).rejects.toThrow('not queryable');
    expect(logged).toHaveBeenCalledWith('database:', 'terminating connection');
    expect(tx.release).toHaveBeenCalledExactlyOnceWith(true);
    expect(tx.listenerCount('error')).toBe(0);

    connected = true;
    await transaction(db, async () => undefined);
    expect(tx.release).toHaveBeenLastCalledWith(false);
  });

  it('is opened again at once, by one attempt at a time, until it works', async () => {
    vi.useFakeTimers();
    try {
      const query = vi.fn().mockRejectedValueOnce(new Error('away')).mockResolvedValue({ rows: [] });
      const db = Object.assign(new EventEmitter(), { query, ending: false });
      reopenAtOnce(db as unknown as Database);
      db.emit('error', new Error('read ECONNRESET'));
      db.emit('error', new Error('read ECONNRESET'));
      expect(query).toHaveBeenCalledTimes(1);
      await vi.advanceTimersByTimeAsync(1000);
      expect(query).toHaveBeenCalledTimes(2);
      await vi.advanceTimersByTimeAsync(5000);
      expect(query).toHaveBeenCalledTimes(2);

      db.emit('error', new Error('read ECONNRESET'));
      expect(query).toHaveBeenCalledTimes(3);
      await vi.advanceTimersByTimeAsync(0);
      db.ending = true;
      db.emit('error', new Error('read ECONNRESET'));
      expect(query).toHaveBeenCalledTimes(3);
    } finally {
      vi.useRealTimers();
    }
  });
});
