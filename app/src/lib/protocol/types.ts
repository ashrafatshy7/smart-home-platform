// Messages of the local protocol v1 (docs/PROTOCOL.md). Everything received is
// validated by the parse* functions before use.

export type DeviceInfo = {
  protocol: number;
  deviceId: string;
  deviceType: string;
  name: string;
  model: string;
  firmwareVersion: string;
  channels: number;
  capabilities: string[];
  positionEstimated: boolean;
  claimed: boolean;
  pairing: boolean;
  provSessionId?: string; // EZ mode: tag of the app's session bytes (see ezSessionId)
};

export type Motion = 'opening' | 'closing' | 'idle';

// Shutters and lights share the numbers (1..32) and one list. The device reports it in
// the order of the lines in its sketch, and that is the order shown everywhere: never
// sort it, and never separate the kinds.
export type ShutterState = {
  cap: 'cover';
  ch: number;
  name: string;
  state: string; // opening | closing | open | closed | stopped
  motion: Motion;
  position: number; // 0 closed .. 100 open (estimated from travel times)
  estimated: boolean;
  positionKnown: boolean; // false until the first full run after a power cut (firmware 3.3)
  target?: number;
};

// Firmware 3.5+: a light on a relay.
export type LightState = {
  cap: 'onoff';
  ch: number;
  name: string;
  on: boolean;
};

export type ChannelState = ShutterState | LightState;

export type NetState = {
  state: string; // ProvisioningFsm state, e.g. READY
  ssid: string;
  rssi: number;
  ip: string;
  mqtt: 'off' | 'connected' | 'disconnected';
  pairing: boolean;
  // Firmware 3.0+: whether the cloud (MQTT broker) has the latest state.
  cloud?: 'off' | 'synced' | 'pending' | 'disconnected';
};

// Firmware 3.2+: the device's place in a cloud account (docs/PROTOCOL.md, section 9).
export type CloudState = {
  state: 'none' | 'joining' | 'joined' | 'failed' | 'refused';
  connected: boolean;
  error?: string;
};

export type DeviceState = {
  deviceId: string;
  name: string;
  type: string;
  fw: string;
  uptimeS: number;
  net: NetState;
  cloud?: CloudState;
  channels: ChannelState[];
};

export type ShutterAction = 'open' | 'close' | 'stop' | 'position';

const MAX_CHANNELS = 32;

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max = 128): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown, lo: number, hi: number, dflt = 0): number =>
  typeof v === 'number' && Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : dflt;

export function parseInfo(v: unknown): DeviceInfo | null {
  if (!isObj(v) || typeof v.deviceId !== 'string' || !/^C6-[0-9A-F]{8}$/.test(v.deviceId)) return null;
  if (v.protocol !== 1) return null;
  return {
    protocol: 1,
    deviceId: v.deviceId,
    deviceType: str(v.deviceType, 32),
    name: str(v.name, 64),
    model: str(v.model, 64),
    firmwareVersion: str(v.firmwareVersion, 32),
    channels: num(v.channels, 0, MAX_CHANNELS),
    capabilities: Array.isArray(v.capabilities) ? v.capabilities.filter((c): c is string => typeof c === 'string') : [],
    positionEstimated: v.positionEstimated === true,
    claimed: v.claimed === true,
    pairing: v.pairing === true,
    provSessionId: typeof v.provSessionId === 'string' && /^[0-9a-f]{16}$/.test(v.provSessionId) ? v.provSessionId : undefined,
  };
}

// null: broken, or of a kind that this app does not know.
export function parseChannel(v: unknown): ChannelState | null {
  if (!isObj(v) || typeof v.ch !== 'number') return null;
  const ch = num(v.ch, 1, MAX_CHANNELS, 1);
  const name = str(v.name, 64);
  if (v.cap === 'onoff') return { cap: 'onoff', ch, name, on: v.on === true };
  if (v.cap !== undefined && v.cap !== 'cover') return null; // not said before firmware 3.4: a shutter
  const motion = v.motion === 'opening' || v.motion === 'closing' ? v.motion : 'idle';
  return {
    cap: 'cover',
    ch,
    name,
    state: str(v.state, 16),
    motion,
    position: num(v.position, 0, 100),
    estimated: v.estimated !== false,
    positionKnown: v.positionKnown !== false,
    target: typeof v.target === 'number' ? num(v.target, 0, 100) : undefined,
  };
}

const CLOUD_STATES = ['none', 'joining', 'joined', 'failed', 'refused'] as const;

function parseCloud(v: unknown): CloudState | undefined {
  if (!isObj(v)) return undefined;
  const state = CLOUD_STATES.find((s) => s === v.state);
  return state ? { state, connected: v.connected === true, error: str(v.error, 32) || undefined } : undefined;
}

export function parseState(v: unknown): DeviceState | null {
  if (!isObj(v) || typeof v.deviceId !== 'string' || !Array.isArray(v.channels)) return null;
  const net = isObj(v.net) ? v.net : {};
  const mqtt = net.mqtt === 'connected' || net.mqtt === 'disconnected' ? net.mqtt : 'off';
  return {
    deviceId: v.deviceId,
    name: str(v.name, 64),
    type: str(v.type, 32),
    fw: str(v.fw, 32),
    uptimeS: num(v.uptimeS, 0, 2 ** 32),
    net: {
      state: str(net.state, 32),
      ssid: str(net.ssid, 33),
      rssi: num(net.rssi, -127, 0),
      ip: str(net.ip, 46),
      mqtt,
      pairing: net.pairing === true,
      cloud:
        net.cloud === 'off' || net.cloud === 'synced' || net.cloud === 'pending' || net.cloud === 'disconnected'
          ? net.cloud
          : undefined,
    },
    cloud: parseCloud(v.cloud),
    channels: v.channels.map(parseChannel).filter((c): c is ChannelState => c !== null),
  };
}

// Which kinds a device has. What it reports now counts; as long as that is not known
// (no state yet), what it said about itself when it was added.
export function kindsOf(capabilities: string[], channels: ChannelState[] | null | undefined) {
  if (channels?.length) return { shutters: channels.some((c) => c.cap === 'cover'), lights: channels.some((c) => c.cap === 'onoff') };
  return { shutters: capabilities.includes('open') || capabilities.includes('position'), lights: capabilities.includes('onoff') };
}
