// Adds a controller to the signed-in account (docs/PROTOCOL.md, section 9):
//   1. the server gives a one-time token for exactly this device
//   2. the token goes to the device over the authenticated session at home
//   3. the device itself reports to the server, over https, with its own secret
// The MQTT login goes from the server to the device; it never passes the phone.
import { type DeviceState, parseState } from '../protocol/types';
import type { CloudClient } from './client';

export type JoinFailure =
  | 'update_needed' // the device's firmware has no cloud connection
  | 'server_unreachable' // this phone cannot reach the server
  | 'device_no_server' // the device cannot reach the server
  | 'other_account' // it belongs to somebody else, who has to remove it first
  | 'not_home' // no direct session with the device
  | 'not_registered' // production: the device is not on the factory list
  | 'failed';

export class JoinError extends Error {
  constructor(
    public readonly code: JoinFailure,
    detail?: string,
  ) {
    super(detail ? `${code}: ${detail}` : code);
  }
}

export type JoinDeps = {
  deviceId: string;
  cloud: Pick<CloudClient, 'device' | 'bindToken'>;
  // The local, authenticated session with the device.
  request: (op: string, params?: Record<string, unknown>) => Promise<Record<string, unknown>>;
  sleep?: (ms: number) => Promise<void>;
};

const POLL_MS = 500;
const TIMEOUT_MS = 40000;

const REASONS: Record<string, JoinFailure> = {
  already_owned: 'other_account',
  unknown_device: 'not_registered',
  server_unreachable: 'device_no_server',
  no_network: 'device_no_server',
  no_server: 'update_needed',
};

// Resolves true when the device is new in the account, false when it was in it before.
export async function joinAccount(d: JoinDeps): Promise<boolean> {
  const sleep = d.sleep ?? ((ms: number) => new Promise<void>((r) => setTimeout(r, ms)));
  const online = <T>(p: Promise<T>) =>
    p.catch((e: unknown) => {
      throw new JoinError('server_unreachable', String((e as Error)?.message ?? e));
    });
  const state = async (): Promise<DeviceState | null> => parseState((await d.request('state')).state);

  const before = await state().catch(() => {
    throw new JoinError('not_home');
  });
  if (!before?.cloud) throw new JoinError('update_needed');
  const added = !(await online(d.cloud.device(d.deviceId)));
  // Added earlier and connected: nothing to do (joining again would restart it).
  if (!added && before.cloud.state === 'joined' && before.cloud.connected) return false;

  const token = await online(d.cloud.bindToken(d.deviceId));
  try {
    await d.request('cloud_bind', { token });
  } catch (e) {
    const code = String((e as { code?: unknown })?.code ?? '');
    throw new JoinError(code === 'unknown_op' ? 'update_needed' : (REASONS[code] ?? 'failed'), code);
  }

  for (let waited = 0; waited < TIMEOUT_MS; waited += POLL_MS) {
    await sleep(POLL_MS);
    let now: DeviceState | null;
    try {
      now = await state();
    } catch {
      // A device that was in an account before restarts with its new login, which
      // ends this session. The server knows whether it worked.
      if (added && (await online(d.cloud.device(d.deviceId)))) return added;
      continue;
    }
    const c = now?.cloud;
    if (c?.state === 'failed') throw new JoinError(REASONS[c.error ?? ''] ?? 'failed', c.error);
    if (c && c.state !== 'joining' && (await online(d.cloud.device(d.deviceId)))) return added;
  }
  throw new JoinError('failed', 'timeout');
}
