// Brings the phone's copy of devices and rooms in line with the account. The
// server decides; what only this phone knows (its keys, addresses) is kept.
import type { CloudDevice, CloudRoom } from '../lib/cloud/types';
import { type Device, type DeviceIcon, ICONS, type Room } from './store';

const iconOr = (icon: string, fallback: DeviceIcon): DeviceIcon => ICONS.find((i) => i === icon) ?? fallback;

export const roomFrom = (r: CloudRoom): Room => ({ id: r.id, name: r.name, icon: iconOr(r.icon, 'home') });

export function deviceFrom(d: CloudDevice, prev: Device | undefined, addedAt: number): Device {
  return {
    deviceId: d.id,
    paired: false,
    host: '',
    model: '',
    capabilities: ['position'], // of a shutter controller, until the device is seen at home
    positionEstimated: true,
    addedAt,
    ...prev,
    account: true,
    name: d.name || prev?.name || d.id,
    icon: iconOr(d.icon, 'blinds'),
    favorite: d.favorite,
    roomId: d.roomId,
    type: d.type,
    channels: d.channels,
    firmware: d.firmware || (prev?.firmware ?? ''),
  };
}

export function merge(home: { devices: Record<string, Device>; rooms: Room[] }, devices: CloudDevice[], rooms: CloudRoom[], now = Date.now()) {
  const next: Record<string, Device> = {};
  // Paired with this phone but not (any more) in the account: still works at home.
  for (const [id, d] of Object.entries(home.devices)) if (d.paired) next[id] = { ...d, account: false };
  // The server lists them in the order they were added.
  devices.forEach((d, i) => (next[d.id] = deviceFrom(d, home.devices[d.id], now + i)));
  const allRooms = [...rooms.map(roomFrom), ...home.rooms.filter((r) => r.local)];
  for (const d of Object.values(next)) if (d.roomId && !allRooms.some((r) => r.id === d.roomId)) d.roomId = null;
  return { devices: next, rooms: allRooms };
}
