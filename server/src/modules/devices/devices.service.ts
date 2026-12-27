// A user's devices. A device of somebody else is treated exactly like a device
// that does not exist.
import { type Database, type Queryable, transaction } from '../../database/database.js';
import type { BrokerAdmin } from '../../mqtt/brokerAdmin.js';
import type { Bus, Report } from '../../mqtt/bus.js';
import type { Kind } from '../../mqtt/topics.js';
import { ApiError, notFound } from '../../shared/errors.js';
import { channelNumber } from '../../shared/schemas.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as rooms from '../rooms/rooms.repository.js';
import * as devices from './devices.repository.js';
import type { Command, DeviceChanges } from './devices.schema.js';

export class DevicesService {
  constructor(
    private readonly db: Database,
    private readonly broker: BrokerAdmin,
    private readonly bus: Bus,
    private readonly live: LiveGateway,
  ) {}

  list(userId: string) {
    return devices.listOwned(this.db, userId);
  }

  async find(userId: string, id: string) {
    const d = await devices.findOwned(this.db, userId, id);
    if (!d) throw notFound();
    return d;
  }

  async update(userId: string, id: string, changes: DeviceChanges) {
    if (changes.roomId && !(await rooms.exists(this.db, userId, changes.roomId))) throw new ApiError(400, 'unknown_room');
    if (!(await devices.updateOwned(this.db, userId, id, changes))) throw notFound();
    this.live.changed(userId);
    return this.find(userId, id);
  }

  // Removes the device from the account; it can then be added to another one.
  async remove(userId: string, id: string) {
    await transaction(this.db, async (tx) => {
      if (!(await devices.releaseOwned(tx, userId, id))) throw notFound();
      await devices.deleteState(tx, [id]);
      await this.disconnect([id]); // fails: the account keeps the device
    });
    this.live.changed(userId);
  }

  // The same for all devices of an account that is being deleted. The caller
  // disconnects them at the end of its transaction.
  async releaseAll(tx: Queryable, userId: string) {
    const ids = await devices.releaseAllOwned(tx, userId);
    await devices.deleteState(tx, ids);
    return ids;
  }

  // Ends their access to the broker and clears what they left there.
  async disconnect(ids: string[]) {
    for (const id of ids) {
      await this.broker.removeDevice(id);
      await this.bus.forget(id);
    }
  }

  async command(userId: string, id: string, c: Command) {
    const d = await this.find(userId, id);
    const kind = c.action === 'on' || c.action === 'off' ? 'light' : 'shutter';
    const channels = numbersOf(d, kind).filter((ch) => c.channel === 'all' || c.channel === ch);
    if (!channels.length) throw new ApiError(400, 'bad_channel');
    if (!d.online || !this.bus.connected) throw new ApiError(409, 'device_offline');
    await this.bus.command(d.id, kind, channels, c.action === 'position' ? { action: c.action, position: c.position } : { action: c.action });
  }

  // Stores what a device reports and passes it on to its owner's phones.
  async report({ deviceId, ...r }: Report) {
    const saved = await devices.saveState(this.db, deviceId, r);
    if (!saved) return;
    this.live.send(saved.ownerId, { deviceId, online: saved.online, state: saved.state });
    // After an update the device itself says which version it runs now, and its highest channel number.
    if (!('rev' in r)) return;
    const { firmware = saved.firmware, channels = saved.channels } = r;
    if (firmware === saved.firmware && channels === saved.channels) return;
    await devices.setReported(this.db, deviceId, { firmware, channels });
    this.live.changed(saved.ownerId);
  }
}

// The numbers of a device's shutters or lights, in the order in which it reports them.
function numbersOf(d: devices.Device, kind: Kind) {
  // Nothing reported yet: taken for shutters, which is all there was before the lights.
  if (!d.state?.channels) return kind === 'shutter' ? Array.from({ length: d.channels }, (_, i) => i + 1) : [];
  const cap = kind === 'shutter' ? 'cover' : 'onoff';
  // Firmware before 3.4 has no "cap": it only knows shutters.
  return d.state.channels.filter((c) => (c.cap ?? 'cover') === cap).flatMap((c) => channelNumber.safeParse(c.ch).data ?? []);
}
