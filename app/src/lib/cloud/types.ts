// What the server sends. Everything is checked here before it is used.
import { type ChannelState, parseChannel } from '../protocol/types';

export type CloudDevice = {
  id: string;
  name: string;
  icon: string;
  favorite: boolean;
  roomId: string | null;
  type: string;
  channels: number;
  firmware: string;
  online: boolean;
  state: ChannelState[] | null; // null: nothing reported yet
};

export type CloudRoom = { id: string; name: string; icon: string };

// {"type":"state", deviceId, online, state} on the live connection.
export type CloudUpdate = { deviceId: string; online: boolean; state: ChannelState[] | null };

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 64) => (typeof v === 'string' ? v.slice(0, max) : '');
const DEVICE_ID = /^C6-[0-9A-F]{8}$/;

function parseChannels(v: unknown): ChannelState[] | null {
  if (!isObj(v) || !Array.isArray(v.channels)) return null;
  return v.channels.map(parseChannel).filter((c): c is ChannelState => c !== null);
}

export function parseDevice(v: unknown): CloudDevice | null {
  if (!isObj(v) || typeof v.id !== 'string' || !DEVICE_ID.test(v.id)) return null;
  return {
    id: v.id,
    name: str(v.name),
    icon: str(v.icon, 20),
    favorite: v.favorite === true,
    roomId: typeof v.roomId === 'string' ? v.roomId : null,
    type: str(v.type, 40),
    channels: typeof v.channels === 'number' ? v.channels : 0,
    firmware: str(v.firmware, 32),
    online: v.online === true,
    state: parseChannels(v.state),
  };
}

export function parseRoom(v: unknown): CloudRoom | null {
  if (!isObj(v) || typeof v.id !== 'string' || !v.id) return null;
  return { id: v.id, name: str(v.name), icon: str(v.icon, 20) };
}

export function parseUpdate(v: unknown): CloudUpdate | null {
  if (!isObj(v) || v.type !== 'state' || typeof v.deviceId !== 'string' || !DEVICE_ID.test(v.deviceId)) return null;
  return { deviceId: v.deviceId, online: v.online === true, state: parseChannels(v.state) };
}
