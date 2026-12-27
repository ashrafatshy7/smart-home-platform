// Coordinate PostgreSQL ownership and Mosquitto credentials. A durable cleanup
// marker blocks new bindings until old access and retained data are gone.
// Pending binds are aborted on restart, so no MQTT password needs storing.
import { randomUUID } from 'node:crypto';

import { type Database, type Queryable, transaction } from '../../database/database.js';
import type { BrokerAdmin } from '../../mqtt/brokerAdmin.js';
import type { Bus } from '../../mqtt/bus.js';
import { randomToken, sameHash, sha256 } from '../../shared/crypto.js';
import { ApiError, notFound } from '../../shared/errors.js';
import * as devices from '../devices/devices.repository.js';
import * as users from '../users/users.repository.js';
import * as journal from './binding.repository.js';
import type { BindRequest } from './binding.schema.js';

const RETRY_MS = 15_000;

export class Provisioning {
  // One server per environment. Register a new operation before its SQL commit
  // so even a very fast retry pass cannot revoke credentials being provisioned.
  private readonly active = new Set<string>();
  private retry?: NodeJS.Timeout;
  private sweep?: Promise<void>;

  constructor(
    private readonly db: Database,
    private readonly broker: Pick<BrokerAdmin, 'putDevice' | 'removeDevice' | 'restrictDevice'>,
    private readonly bus: Pick<Bus, 'forget' | 'invalidate'>,
  ) {}

  async start() {
    const ids = await journal.legacyRoles(this.db);
    for (const id of ids) await this.broker.restrictDevice(id);
    if (ids.length) await journal.markRestricted(this.db, ids);
    await this.recover();
    this.retry = setInterval(() => {
      if (this.sweep) return;
      this.sweep = this.recover()
        .catch((e: Error) => console.error('broker cleanup:', e.message))
        .finally(() => (this.sweep = undefined));
    }, RETRY_MS);
  }

  async stop() {
    clearInterval(this.retry);
    await this.sweep;
  }

  private async run<T>(fn: (operation: string) => Promise<T>) {
    const operation = randomUUID();
    this.active.add(operation);
    try {
      return await fn(operation);
    } finally {
      this.active.delete(operation);
    }
  }

  private async stage(tx: Queryable, ids: string[], operation: string) {
    if (!ids.length) return;
    if (!(await journal.queueCleanup(tx, ids, operation))) throw new ApiError(409, 'device_busy');
    await devices.deleteState(tx, ids);
  }

  async bind(userId: string, b: BindRequest, allowUnregistered: boolean) {
    return this.run(async (operation) => {
      const id = b.deviceId;
      const keyHash = sha256(b.deviceKey);
      await transaction(this.db, async (tx) => {
        if (allowUnregistered) await devices.register(tx, id, keyHash);
        const d = await devices.lock(tx, id);
        if (!d || !sameHash(d.keyHash, keyHash)) throw new ApiError(403, 'unknown_device');
        if (d.ownerId && d.ownerId !== userId) throw new ApiError(409, 'already_owned');
        await this.stage(tx, [id], operation);
      });

      const password = randomToken();
      try {
        await this.bus.invalidate(id);
        await this.revoke(id);
        await this.broker.putDevice(id, password);
      } catch {
        // A retry will erase partial broker changes. The previous owner stays
        // the only user who can pair again in the case of a firmware reset.
        throw new ApiError(503, 'broker_unavailable');
      }
      await transaction(this.db, async (tx) => {
        if (!(await journal.lockOwner(tx, userId))) throw new ApiError(403, 'bad_bind_token');
        if (!(await journal.finishCleanup(tx, id, operation))) throw new ApiError(409, 'device_busy');
        await devices.setOwner(tx, id, userId, b);
      });
      return password;
    });
  }

  async remove(userId: string, id: string) {
    await this.run(async (operation) => {
      await transaction(this.db, async (tx) => {
        if (!(await devices.releaseOwned(tx, userId, id))) throw notFound();
        await this.stage(tx, [id], operation);
      });
      await this.bus.invalidate(id);
      await this.cleanup(id, operation);
    });
  }

  async removeAccount(userId: string, oldHash: string, onDeleted: () => void) {
    await this.run(async (operation) => {
      const ids = await transaction(this.db, async (tx) => {
        if ((await users.passwordHash(tx, userId, true)) !== oldHash) throw new ApiError(403, 'wrong_credentials');
        const ids = await devices.releaseAllOwned(tx, userId);
        await this.stage(tx, ids, operation);
        await users.remove(tx, userId);
        return ids;
      });
      onDeleted();
      await Promise.all(ids.map((id) => this.bus.invalidate(id)));
      for (const id of ids) await this.cleanup(id, operation);
    });
  }

  private async revoke(id: string) {
    await this.broker.removeDevice(id);
    await this.bus.forget(id);
  }

  // After SQL deletion the account has already lost access. Broker failures
  // keep the device quarantined, including across restarts.
  private async cleanup(id: string, operation: string) {
    try {
      await this.revoke(id);
      await journal.finishCleanup(this.db, id, operation);
    } catch (e) {
      console.error('broker cleanup pending:', id, (e as Error).message);
    }
  }

  private async recover() {
    for (const { id, operation } of await journal.pendingCleanups(this.db)) {
      if (this.active.has(operation)) continue;
      // A whole binding could have finished since we fetched the list.
      if (await journal.stillPending(this.db, id, operation)) await this.cleanup(id, operation);
    }
  }
}
