import { derivePairingSecrets, ezSessionId } from '../lib/crypto/pairing';
import {
  type FlowDeps,
  FlowError,
  type FlowParams,
  esptouchReserved,
  nextStep,
  runAp,
  runClaimOnly,
  runEz,
  type StageEvent,
} from '../lib/provisioning/flow';
import { fromHex } from '../lib/crypto/hmac';
import { RequestError } from '../lib/protocol/connection';
import { HttpError } from '../lib/protocol/http';
import type { DeviceInfo } from '../lib/protocol/types';
import { V } from './vectors';

const info: DeviceInfo = {
  protocol: 1, deviceId: V.deviceId, deviceType: 'dual_shutter', name: 'Shutters', model: 'm', firmwareVersion: '2.0.0',
  channels: 2, capabilities: ['open', 'close', 'stop', 'position'], positionEstimated: true, claimed: false, pairing: true,
};

const params: FlowParams = {
  deviceId: V.deviceId,
  secrets: derivePairingSecrets(V.setupCode, V.deviceId),
  apSsid: V.apSsid,
  network: { ssid: 'Home', bssid: 'aa:bb:cc:dd:ee:ff', password: 'secret-pass' },
  clientId: V.protocol.clientId,
  clientName: 'Phone',
  sessionHex: V.ezSession.sessionHex,
};

// EZ mode: no device ID and no setup code.
const ezParams: FlowParams = { ...params, deviceId: null, secrets: null };

const hex = (b: Uint8Array) => Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
// The device as it answers /api/v1/info right after EZ mode delivered this attempt.
const ezInfo: DeviceInfo = { ...info, provSessionId: ezSessionId(V.ezSession.sessionHex, V.deviceId) };

function deps(over: Partial<{ [K in keyof FlowDeps]: Partial<FlowDeps[K]> | FlowDeps[K] }> = {}) {
  const calls: string[] = [];
  const d: FlowDeps = {
    esptouch: {
      available: () => true,
      run: async (p) => {
        calls.push(`esptouch:${p.ssid}:${p.aesKey}:${p.reservedHex}`);
        return { address: '10.0.0.7' };
      },
      ...(over.esptouch as object),
    },
    softap: {
      join: async (s, pw) => void calls.push(`join:${s}:${pw}`),
      connect: async (s, pop) => void calls.push(`connect:${s}:${pop}`),
      provision: async (s) => void calls.push(`provision:${s}`),
      leave: async (s) => void calls.push(`leave:${s}`),
      ...(over.softap as object),
    },
    locate: (over.locate as FlowDeps['locate']) ?? (async (match, hints) => {
      calls.push(`locate:${hints.join(',')}`);
      if (!match(ezInfo)) throw new Error('device_not_found');
      return { host: hints[0] ?? '10.0.0.9', info: ezInfo };
    }),
    claim: (over.claim as FlowDeps['claim']) ?? (async (host, id, key) => {
      calls.push(`claim:${host}:${id}:${hex(key)}`);
      return new Uint8Array(32).fill(7);
    }),
    connect: (over.connect as FlowDeps['connect']) ?? (async (host) => {
      calls.push(`connect-session:${host}`);
      return null;
    }),
  };
  return { d, calls };
}

const collect = () => {
  const events: StageEvent[] = [];
  return { events, emit: (e: StageEvent) => events.push(e) };
};

describe('EZ mode flow', () => {
  it('needs no code: sends unencrypted, finds the device by its session tag, pairs with the session key', async () => {
    const { d, calls } = deps();
    const { events, emit } = collect();
    const r = await runEz(ezParams, d, emit, new AbortController().signal);
    expect(calls).toEqual([
      `esptouch:Home::${esptouchReserved(params.sessionHex)}`,
      'locate:10.0.0.7',
      `claim:10.0.0.7:${V.deviceId}:${V.ezSession.claimKeyHex}`,
      'connect-session:10.0.0.7',
    ]);
    expect(r.info.deviceId).toBe(V.deviceId);
    expect(r.host).toBe('10.0.0.7');
    expect(events.filter((e) => e.status === 'done').map((e) => e.stage)).toEqual(['sendCredentials', 'deviceJoining', 'locate', 'claim', 'connect']);
  });

  it('sends the session as ASCII hex text (bytes below 128)', () => {
    const r = esptouchReserved(V.ezSession.sessionHex);
    expect(r).toHaveLength(64);
    const bytes = fromHex(r);
    expect(String.fromCharCode(...bytes)).toBe(V.ezSession.sessionHex);
    expect([...bytes].every((x) => x < 128)).toBe(true);
  });

  it('never pairs with a device that reports another session', async () => {
    const { d, calls } = deps();
    const other = { ...ezParams, sessionHex: 'ffeeddccbbaa99887766554433221100' };
    await expect(runEz(other, d, () => undefined, new AbortController().signal)).rejects.toMatchObject({ code: 'device_not_found', stage: 'locate' });
    expect(calls.some((c) => c.startsWith('claim'))).toBe(false);
  });

  it('reports a timeout and offers AP mode', async () => {
    const { d } = deps({ esptouch: { run: async () => { throw new Error('timeout'); } } });
    const { events, emit } = collect();
    const err = await runEz(ezParams, d, emit, new AbortController().signal).catch((e) => e);
    expect(err).toBeInstanceOf(FlowError);
    expect(err.code).toBe('ez_timeout');
    expect(events[events.length - 1]).toEqual({ stage: 'sendCredentials', status: 'failed', detail: 'ez_timeout' });
    expect(nextStep(err.code, 'ez')).toBe('fallbackToAp');
  });

  it('fails clearly without the native module', async () => {
    const { d } = deps({ esptouch: { available: () => false } });
    await expect(runEz(ezParams, d, () => undefined, new AbortController().signal)).rejects.toMatchObject({ code: 'ez_unavailable' });
  });

  it('stops when cancelled', async () => {
    const ac = new AbortController();
    const { d } = deps({
      esptouch: {
        run: (_p, signal) => new Promise((_, rej) => signal.addEventListener('abort', () => rej(new Error('cancelled')))),
      },
    });
    const pending = runEz(ezParams, d, () => undefined, ac.signal);
    ac.abort();
    await expect(pending).rejects.toMatchObject({ code: 'cancelled' });
    expect(nextStep('cancelled', 'ez')).toBe('none');
  });
});

describe('AP mode flow', () => {
  it('joins the protected AP with the derived password and PoP, provisions, then leaves', async () => {
    const { d, calls } = deps();
    await runAp(params, d, () => undefined, new AbortController().signal);
    expect(calls).toEqual([
      `join:${V.apSsid}:${V.secrets.apPassword}`,
      `connect:${V.apSsid}:${V.secrets.pop}`,
      'provision:Home',
      `leave:${V.apSsid}`,
      'locate:',
      `claim:10.0.0.9:${V.deviceId}:${V.secrets.claimKeyHex}`,
      'connect-session:10.0.0.9',
    ]);
  });

  it('needs the setup code', async () => {
    const { d, calls } = deps();
    await expect(runAp(ezParams, d, () => undefined, new AbortController().signal)).rejects.toMatchObject({ code: 'wrong_code' });
    expect(calls).toEqual([]);
  });

  it('returns the phone to its network when provisioning fails', async () => {
    const { d, calls } = deps({ softap: { provision: async () => { throw new Error('Auth error'); } } });
    const err = await runAp(params, d, () => undefined, new AbortController().signal).catch((e) => e);
    expect(err.code).toBe('wrong_password');
    expect(calls[calls.length - 1]).toBe(`leave:${V.apSsid}`);
    expect(nextStep(err.code, 'ap')).toBe('retryPassword');
  });

  it('a wrong setup code fails the secure session', async () => {
    const { d, calls } = deps({ softap: { connect: async () => { throw new Error('handshake failed'); } } });
    const err = await runAp(params, d, () => undefined, new AbortController().signal).catch((e) => e);
    expect(err.code).toBe('secure_session_failed');
    expect(calls).toContain(`leave:${V.apSsid}`);
    expect(nextStep(err.code, 'ap')).toBe('checkCode');
  });

  it('a declined join is reported as such and nothing is left joined', async () => {
    const { d, calls } = deps({ softap: { join: async () => { throw new Error('denied'); } } });
    const err = await runAp(params, d, () => undefined, new AbortController().signal).catch((e) => e);
    expect(err.code).toBe('ap_join_denied');
    expect(calls.some((c) => c.startsWith('leave'))).toBe(false);
  });

  it('a network the device cannot see is reported', async () => {
    const { d } = deps({ softap: { provision: async () => { throw new Error('network_not_found'); } } });
    await expect(runAp(params, d, () => undefined, new AbortController().signal)).rejects.toMatchObject({ code: 'network_not_found' });
  });
});

describe('claim errors', () => {
  const run = (e: unknown) => {
    const { d } = deps({ claim: async () => { throw e; } });
    return runClaimOnly(params, d, () => undefined, new AbortController().signal, ['10.0.0.3']).catch((x) => x.code);
  };
  it('maps device answers', async () => {
    await expect(run(new HttpError(403, 'pairing_closed'))).resolves.toBe('pairing_closed');
    await expect(run(new HttpError(401, 'bad_proof'))).resolves.toBe('wrong_code');
    await expect(run(new HttpError(0, 'device_not_verified'))).resolves.toBe('wrong_code');
    await expect(run(new HttpError(429, 'too_many_attempts'))).resolves.toBe('locked');
    expect(nextStep('pairing_closed', 'ez')).toBe('repeatGesture');
  });
  it('is patient with a device that is busy after joining the network', async () => {
    jest.useFakeTimers();
    try {
      const failures = [new HttpError(503, 'busy'), new TypeError('Network request failed'), new HttpError(409, 'nonce_expired')];
      let sessions = 0;
      const { d } = deps({
        claim: async () => {
          const e = failures.shift();
          if (e) throw e;
          return new Uint8Array(32).fill(7);
        },
        connect: async () => {
          if (++sessions === 1) throw new RequestError('offline', 'handshake_timeout');
          return null;
        },
      });
      const done = runClaimOnly(params, d, () => undefined, new AbortController().signal, ['10.0.0.3']);
      await jest.advanceTimersByTimeAsync(5000);
      await expect(done).resolves.toMatchObject({ host: '10.0.0.3' });
      expect(sessions).toBe(2);

      const never = run(new Error('network'));
      await jest.advanceTimersByTimeAsync(60000);
      await expect(never).resolves.toBe('claim_failed'); // but not for ever
    } finally {
      jest.useRealTimers();
    }
  });
  it('stops trying when the user cancels', async () => {
    const ac = new AbortController();
    let tries = 0;
    const { d } = deps({
      claim: async () => {
        tries++;
        ac.abort();
        throw new HttpError(503, 'busy');
      },
    });
    await expect(runClaimOnly(params, d, () => undefined, ac.signal, ['10.0.0.3'])).rejects.toMatchObject({ code: 'cancelled' });
    expect(tries).toBe(1);
  });
  it('a device that cannot be found is reported', async () => {
    const { d } = deps({ locate: async () => { throw new Error('device_not_found'); } });
    await expect(runClaimOnly(params, d, () => undefined, new AbortController().signal)).rejects.toMatchObject({ code: 'device_not_found', stage: 'locate' });
  });
});

describe('manual AP join (no Hotspot entitlement)', () => {
  it('asks the user to join in Settings, then retries', async () => {
    const { d, calls } = deps({ softap: { join: async () => { throw new Error('manual join needed'); } } });
    const err = await runAp(params, d, () => undefined, new AbortController().signal).catch((e) => e);
    expect(err.code).toBe('ap_join_manual');
    expect(calls).not.toContain(`leave:${V.apSsid}`);
    expect(nextStep('ap_join_manual', 'ap')).toBe('joinManually');
  });
});
