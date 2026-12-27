// Brings the phone's copy of devices and rooms in line with the account. The
// server decides; what only this phone knows (its keys, addresses) is kept.
import type { CloudDevice, CloudRoom } from '../lib/cloud/types';
import { kindsOf } from '../lib/protocol/types';
import { defaultIcon, type Device, type DeviceIcon, ICONS, type Room } from './store';

const iconOr = (icon: string, fallback: DeviceIcon): DeviceIcon => ICONS.find((i) => i === icon) ?? fallback;

export const roomFrom = (r: CloudRoom): Room => ({ id: r.id, name: r.name, icon: iconOr(r.icon, 'home') });

// A device tells its capabilities only at home. What it reports through the server adds to
// them (a new sketch), and is all that a phone knows that is not paired with it. Nothing
// reported yet: a shutter controller.
function capabilitiesFrom(d: CloudDevice, prev: Device | undefined): string[] {
  const has = kindsOf([], d.state);
  const reported = [...(has.shutters ? ['position'] : []), ...(has.lights ? ['onoff'] : [])];
  if (prev?.paired) return [...new Set([...prev.capabilities, ...reported])];
  return reported.length > 0 ? reported : (prev?.capabilities ?? ['position']);
}

export function deviceFrom(d: CloudDevice, prev: Device | undefined, addedAt: number): Device {
  const capabilities = capabilitiesFrom(d, prev);
  return {
    deviceId: d.id,
    paired: false,
    host: '',
    model: '',
    positionEstimated: true,
    addedAt,
    ...prev,
    capabilities,
    account: true,
    name: d.name || prev?.name || d.id,
    icon: iconOr(d.icon, defaultIcon(kindsOf(capabilities, d.state))),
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
