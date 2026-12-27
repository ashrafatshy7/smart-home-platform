import type { Database } from '../../database/database.js';
import type { Bus, Report } from '../../mqtt/bus.js';
import type { Kind } from '../../mqtt/topics.js';
import { ApiError, notFound } from '../../shared/errors.js';
import { channelNumber, MAX_CHANNELS } from '../../shared/schemas.js';
import type { Identity } from '../auth/auth.service.js';
import type { Provisioning } from '../binding/binding.provisioning.js';
import type { LiveGateway } from '../live/live.gateway.js';
import * as devices from './devices.repository.js';
import type { Command, DeviceChanges } from './devices.schema.js';

export class DevicesService {
  // A slow SQL lookup must never let an earlier movement overtake a STOP.
  // Each connection has at most one timestamp per physical shutter.
  private readonly lastStop = new WeakMap<object, Map<number, number>>();

  constructor(
    private readonly db: Database,
    private readonly provisioning: Provisioning,
    private readonly bus: Bus,
    private readonly live: LiveGateway,
    private readonly commandTimeoutMs: number,
  ) {}

  private current(d: devices.Device) {
    return { ...d, online: d.online && this.bus.ready(d.id) };
  }

  async home(who: Identity) {
    const data = await devices.home(this.db, who);
    if (!data || who.expiresAt <= Date.now()) throw new ApiError(401, 'unauthorized');
    return {
      rooms: data.rooms,
      devices: data.devices.map((d) => this.current({ ...d, updatedAt: d.updatedAt ? new Date(d.updatedAt) : null })),
    };
  }

  async list(who: Identity) {
    const rows = await devices.readOwned(this.db, who);
    if (!rows || who.expiresAt <= Date.now()) throw new ApiError(401, 'unauthorized');
    return rows.map((d) => this.current(d));
  }

  async find(who: Identity, id: string) {
    const rows = await devices.readOwned(this.db, who, id);
    if (!rows || who.expiresAt <= Date.now()) throw new ApiError(401, 'unauthorized');
    if (!rows[0]) throw notFound();
    return this.current(rows[0]);
  }

  async update(userId: string, id: string, changes: DeviceChanges) {
    const { validRoom, device } = await devices.updateOwned(this.db, userId, id, changes);
    if (!validRoom) throw new ApiError(400, 'unknown_room');
    if (!device) throw notFound();
    this.live.changed(userId, { event: 'device.updated', deviceId: id, changes });
    return this.current(device);
  }

  async remove(userId: string, id: string) {
    await this.provisioning.remove(userId, id);
    this.live.changed(userId, { event: 'device.removed', deviceId: id });
  }

  removeAccount(userId: string, oldHash: string, onDeleted: () => void) {
    return this.provisioning.removeAccount(userId, oldHash, onDeleted);
  }

  private async target(who: Identity, id: string) {
    const d = await this.live.checkSession(() => devices.commandTarget(this.db, who, id), () => who);
    if (!d) throw new ApiError(401, 'unauthorized');
    if (!d.id) throw notFound();
    return d;
  }

  async command(who: Identity, id: string, c: Command, arrival: { time: number; order: number }, disconnected: () => boolean) {
    const deadline = Math.min(arrival.time + this.commandTimeoutMs, who.expiresAt);
    const connection = this.bus.readyEpoch(id);
    const d = await this.target(who, id);
    if (disconnected() || !Number.isFinite(deadline) || Date.now() >= deadline) throw new ApiError(504, 'command_expired');
    if (!d.online || !connection || this.bus.readyEpoch(id) !== connection) throw new ApiError(409, 'device_offline');
    const kind = c.action === 'on' || c.action === 'off' ? 'light' : 'shutter';
    const channels = numbersOf(d, kind).filter((ch) => c.channel === 'all' || c.channel === ch);
    if (!channels.length) throw new ApiError(400, 'bad_channel');
    if (kind === 'shutter') {
      const stops = this.lastStop.get(connection) ?? new Map<number, number>();
      if (c.action === 'stop') {
        for (const ch of channels) stops.set(ch, Math.max(arrival.order, stops.get(ch) ?? 0));
        this.lastStop.set(connection, stops);
      } else if (channels.some((ch) => (stops.get(ch) ?? 0) >= arrival.order)) {
        throw new ApiError(409, 'command_superseded');
      }
    }
    const action = c.action === 'position' ? { action: c.action, position: c.position } : { action: c.action };
    return this.bus.command(id, kind, channels, action, who.userId, deadline);
  }

  async status(who: Identity, id: string, commandId: string) {
    await this.target(who, id);
    const status = this.bus.commandStatus(who.userId, id, commandId);
    if (!status) throw notFound();
    return status;
  }

  async report({ deviceId, ...r }: Report, isCurrent: () => boolean) {
    const saved = await devices.saveState(this.db, deviceId, r);
    if (!saved || !isCurrent()) return false;
    this.live.send(saved.ownerId, { deviceId, online: saved.online, state: saved.state });
    if (saved.metadataChanged && 'rev' in r) {
      this.live.changed(saved.ownerId, { event: 'device.updated', deviceId, changes: { firmware: r.firmware, channels: r.channels } });
    }
    return !saved.stale;
  }
}

// A channel count alone is never a capability map. Only a reported channel on
// identified pre-3.4 firmware may omit cap. Unknown future kinds are skipped.
function numbersOf(d: devices.Target, kind: Kind) {
  if (!d.channels || d.channels.length > MAX_CHANNELS) throw new ApiError(409, 'device_not_ready');
  const legacy = /^(?:[12]\.\d+|3\.[0-3])(?:\.\d+)?$/.test(d.firmware);
  const seen = new Set<number>();
  const result: number[] = [];
  for (const c of d.channels) {
    const ch = channelNumber.safeParse(c.ch).data;
    if (!ch || seen.has(ch)) throw new ApiError(409, 'device_not_ready');
    seen.add(ch);
    const cap = c.cap === undefined && legacy ? 'cover' : c.cap;
    if (cap === (kind === 'shutter' ? 'cover' : 'onoff')) result.push(ch);
  }
  return result;
}
