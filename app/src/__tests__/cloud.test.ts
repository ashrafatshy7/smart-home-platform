// The account on the server: tokens, the live connection and joining. What the
// server itself does is tested in ../server/test.
import { CloudClient, CloudError, type Session, type SessionStore } from '../lib/cloud/client';
import { apiConfigured } from '../lib/cloud/config';
import { CloudHub, type HubStatus } from '../lib/cloud/hub';
import { joinAccount } from '../lib/cloud/join';
import { RequestError } from '../lib/protocol/connection';

type Call = { method: string; path: string; token: string; body: any };
type Answer = { status: number; body?: unknown } | Error;

function fakeServer(answer: (c: Call) => Answer | Promise<Answer>) {
  const calls: Call[] = [];
  const fetchFn = async (url: string, init: RequestInit) => {
    const headers = init.headers as Record<string, string>;
    const c = { method: init.method!, path: url.replace('https://api.test', ''), token: (headers.authorization ?? '').slice(7), body: init.body ? JSON.parse(String(init.body)) : undefined };
    calls.push(c);
    const a = await answer(c);
    if (a instanceof Error) throw a;
    return { ok: a.status < 400, status: a.status, text: async () => (a.body === undefined ? '' : JSON.stringify(a.body)) } as Response;
  };
  return { calls, fetch: fetchFn as unknown as typeof fetch };
}

function memory(s: Session | null) {
  const m = { value: s, load: async () => m.value, save: async (v: Session) => void (m.value = v), clear: async () => void (m.value = null) };
  return m satisfies SessionStore & { value: Session | null };
}

const session = (accessToken = 'a1', expiresInMs = 900_000): Session => ({ email: 'x@example.org', accessToken, refreshToken: `r-${accessToken}`, expiresAt: Date.now() + expiresInMs });
const tokens = (n: number) => ({ status: 200, body: { accessToken: `a${n}`, refreshToken: `r-a${n}`, expiresInS: 900 } });

async function signedIn(answer: Parameters<typeof fakeServer>[0], s = session()) {
  const server = fakeServer(answer);
  const store = memory(s);
  const signedOut = jest.fn();
  const client = new CloudClient('https://api.test', store, { fetch: server.fetch, onSignedOut: signedOut });
  await client.restore();
  return { client, store, signedOut, calls: server.calls };
}

describe('server address', () => {
  it('is https; plain http only in a debug build', () => {
    expect(apiConfigured('https://api.test', false)).toBe(true);
    expect(apiConfigured('http://192.168.1.35:3000', true)).toBe(true);
    expect(apiConfigured('http://192.168.1.35:3000', false)).toBe(false);
    expect(apiConfigured('', true)).toBe(false);
  });
});

describe('tokens', () => {
  it('renews an ended token once for requests made together, and saves it before using it', async () => {
    const t = await signedIn((c) => (c.path === '/v1/auth/refresh' ? tokens(2) : { status: 200, body: { devices: [], rooms: [] } }), session('a1', 1000));
    await Promise.all([t.client.devices(), t.client.rooms(), t.client.devices()]);
    expect(t.calls.filter((c) => c.path === '/v1/auth/refresh').map((c) => c.body)).toEqual([{ refreshToken: 'r-a1' }]);
    expect(t.calls.slice(1).map((c) => c.token)).toEqual(['a2', 'a2', 'a2']);
    expect(t.store.value?.refreshToken).toBe('r-a2');
  });

  it('renews and repeats a request whose token the server refused', async () => {
    const t = await signedIn((c) => (c.path === '/v1/auth/refresh' ? tokens(2) : c.token === 'a2' ? { status: 202 } : { status: 401, body: { error: 'unauthorized' } }));
    await t.client.command('C6-BD0BF8C4', { channel: 'all', action: 'stop' });
    expect(t.calls.map((c) => `${c.path} ${c.token}`)).toEqual(['/v1/devices/C6-BD0BF8C4/commands a1', '/v1/auth/refresh ', '/v1/devices/C6-BD0BF8C4/commands a2']);
  });

  it('is signed out when the server ends the session, not when it cannot be reached', async () => {
    let answer: Answer = new TypeError('Network request failed');
    const t = await signedIn(() => answer, session('a1', 0));
    await expect(t.client.devices()).rejects.toMatchObject({ code: 'network' });
    expect(t.signedOut).not.toHaveBeenCalled();
    expect(t.store.value).not.toBeNull();
    answer = { status: 401, body: { error: 'unauthorized' } };
    await expect(t.client.devices()).rejects.toMatchObject({ code: 'signed_out' });
    expect(t.signedOut).toHaveBeenCalledTimes(1);
    expect(t.store.value).toBeNull();
  });

  it('forgets the session when signing out, also without a connection', async () => {
    const t = await signedIn(() => new TypeError('Network request failed'));
    await t.client.logout();
    expect(t.store.value).toBeNull();
  });

  it('never keeps the password', async () => {
    const t = await signedIn(() => tokens(1));
    await t.client.login(' X@Example.org ', 'a long password', 'iPhone');
    expect(t.calls[0].body.email).toBe('x@example.org');
    expect(JSON.stringify(t.store.value)).not.toContain('a long password');
  });
});

describe('commands', () => {
  it('sends shutters and lights the way the server expects them', async () => {
    const t = await signedIn(() => ({ status: 202 }));
    await t.client.command('C6-BD0BF8C4', { channel: 1, action: 'position', position: 40 });
    await t.client.command('C6-BD0BF8C4', { channel: 3, action: 'on' });
    expect(t.calls.map((c) => c.body)).toEqual([{ channel: 1, action: 'position', position: 40 }, { channel: 3, action: 'on' }]);
  });
});

describe('live connection', () => {
  const ID = 'C6-BD0BF8C4';
  type Sock = { sent: string[]; onopen: () => void; onmessage: (e: { data: string }) => void; onclose: (e: { code: number }) => void; onerror: () => void; closed: boolean };
  const flush = async () => {
    for (let i = 0; i < 20; i++) await Promise.resolve();
  };

  async function start(answer: Parameters<typeof fakeServer>[0] = (c) => (c.path === '/v1/auth/refresh' ? tokens(2) : { status: 200, body: { devices: [], rooms: [] } })) {
    const t = await signedIn(answer);
    const socks: Sock[] = [];
    const seen: string[] = [];
    const status: HubStatus[] = [];
    const hub = new CloudHub(t.client, {
      onSync: () => void seen.push('sync'),
      onUpdate: (u) => void seen.push(`${u.deviceId} ${u.online}`),
      onStatus: (s) => status.push(s),
      createSocket: (url) => {
        expect(url).toBe('wss://api.test/v1/live');
        const s = { sent: [] as string[], closed: false, send: (x: string) => s.sent.push(x), close: () => (s.closed = true) } as unknown as Sock & { send: (x: string) => void; close: () => void };
        socks.push(s);
        return s as unknown as WebSocket;
      },
    });
    hub.start();
    await flush();
    const say = async (m: object, s = socks[socks.length - 1]) => {
      s.onmessage({ data: JSON.stringify(m) });
      await flush();
    };
    const ready = async () => {
      socks[socks.length - 1].onopen();
      await say({ type: 'ready' });
    };
    return { ...t, hub, socks, seen, status, say, ready };
  }

  beforeEach(() => jest.useFakeTimers());
  afterEach(() => jest.useRealTimers());

  it('signs in with the first message, reads the lists, then follows changes', async () => {
    const h = await start();
    await h.ready();
    expect(h.socks[0].sent).toEqual([JSON.stringify({ type: 'auth', token: 'a1' })]);
    expect(h.status).toEqual(['connecting', 'online']);
    await h.say({ type: 'state', deviceId: ID, online: true, state: null });
    await h.say({ type: 'state', deviceId: '../x', online: true, state: null });
    await h.say({ type: 'changed' });
    expect(h.seen).toEqual(['sync', `${ID} true`, 'sync']);
    h.hub.stop();
  });

  it('applies updates that arrived while the lists were being read', async () => {
    const waiting: (() => void)[] = [];
    const h = await start(async () => {
      await new Promise<void>((r) => waiting.push(r));
      return { status: 200, body: { devices: [], rooms: [] } };
    });
    await h.ready();
    await h.say({ type: 'state', deviceId: ID, online: false, state: null });
    expect(h.seen).toEqual([`${ID} false`]);
    waiting.forEach((r) => r());
    await flush();
    expect(h.seen).toEqual([`${ID} false`, 'sync', `${ID} false`]);
    h.hub.stop();
  });

  it('replaces a connection whose token ended without going offline', async () => {
    const h = await start();
    await h.ready();
    h.socks[0].onclose({ code: 4401 });
    await flush();
    expect(h.socks).toHaveLength(2);
    await h.ready();
    expect(h.socks[1].sent[0]).toContain('"a2"');
    expect(h.status).toEqual(['connecting', 'online']);
    h.hub.stop();
  });

  it('does not hammer a server that refuses every token', async () => {
    const h = await start();
    await h.ready();
    for (let i = 0; i < 5; i++) {
      h.socks[h.socks.length - 1].onclose?.({ code: 4401 });
      await flush();
    }
    expect(h.socks).toHaveLength(2);
    expect(h.status).toEqual(['connecting', 'online', 'offline']);
    h.hub.stop();
  });

  it('notices a dead connection, and reads everything again after coming back', async () => {
    const h = await start();
    await h.ready();
    for (let i = 0; i < 4; i++) {
      jest.advanceTimersByTime(30_000);
      await h.say({ type: 'ping' });
    }
    expect(h.status).toEqual(['connecting', 'online']);
    jest.advanceTimersByTime(75_000);
    expect(h.status.slice(2)).toEqual(['offline']);
    jest.advanceTimersByTime(1500); // 1 s, up to half longer
    await flush();
    await h.ready();
    expect(h.status.slice(3)).toEqual(['online']);
    expect(h.seen).toEqual(['sync', 'sync']);
    h.hub.stop();
    jest.advanceTimersByTime(300_000);
    await flush();
    expect(h.socks).toHaveLength(2);
  });
});

describe('joining an account', () => {
  const ID = 'C6-BD0BF8C4';
  // A device that answers `state` with these cloud states, one after the other.
  function setup(clouds: (object | undefined | Error)[], o: { inAccount?: boolean; bind?: Error; joins?: boolean } = {}) {
    let bound = false;
    const ops: string[] = [];
    const token = jest.fn(async () => 'token-1');
    const run = joinAccount({
      deviceId: ID,
      cloud: { bindToken: token, device: async () => (o.inAccount || (bound && o.joins !== false) ? ({ id: ID } as never) : null) },
      request: async (op, params) => {
        ops.push(op === 'state' ? op : `${op} ${JSON.stringify(params)}`);
        if (op === 'cloud_bind') {
          if (o.bind) throw o.bind;
          bound = true;
          return { ok: true };
        }
        const c = clouds.length > 1 ? clouds.shift() : clouds[0];
        if (c instanceof Error) throw c;
        return { ok: true, state: { deviceId: ID, channels: [], net: {}, cloud: c } };
      },
      sleep: async () => undefined,
    });
    return { run, ops, token };
  }
  const none = { state: 'none', connected: false };
  const joining = { state: 'joining', connected: false };
  const joined = { state: 'joined', connected: true };

  it('hands over only the one-time token and waits for the device', async () => {
    const s = setup([none, joining, joining, joined]);
    await expect(s.run).resolves.toBe(true);
    expect(s.ops.filter((o) => o !== 'state')).toEqual(['cloud_bind {"token":"token-1"}']);
  });

  it('leaves a device alone that is in the account and connected', async () => {
    const s = setup([joined], { inAccount: true });
    await expect(s.run).resolves.toBe(false);
    expect(s.token).not.toHaveBeenCalled();
  });

  it('survives the restart of a device that had another login', async () => {
    const gone = new RequestError('offline');
    await expect(setup([{ state: 'refused', connected: false }, joining, gone, gone]).run).resolves.toBe(true);
  });

  it.each([
    ['update_needed', [undefined], {}],
    ['update_needed', [none], { bind: new RequestError('unknown_op') }],
    ['not_home', [new RequestError('offline')], {}],
    ['device_no_server', [none], { bind: new RequestError('no_network') }],
    ['device_no_server', [none, joining, { state: 'failed', connected: false, error: 'server_unreachable' }], {}],
    ['other_account', [none, joining, { state: 'failed', connected: false, error: 'already_owned' }], {}],
    ['not_registered', [none, { state: 'failed', connected: false, error: 'unknown_device' }], {}],
    ['failed', [none, { state: 'failed', connected: false, error: 'http_500' }], {}],
    ['failed', [none, joining], { joins: false }],
  ] as const)('says why: %s', async (code, clouds, o) => {
    await expect(setup([...clouds], o).run).rejects.toMatchObject({ code });
  });

  it('says when this phone has no internet', async () => {
    const run = joinAccount({
      deviceId: ID,
      cloud: { bindToken: async () => '', device: async () => Promise.reject(new CloudError('network')) },
      request: async () => ({ state: { deviceId: ID, channels: [], cloud: none } }),
    });
    await expect(run).rejects.toMatchObject({ code: 'server_unreachable' });
  });
});
