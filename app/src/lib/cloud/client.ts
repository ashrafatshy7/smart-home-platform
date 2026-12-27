// The user's account on the server (server/README.md, "Interface"): sign-in,
// tokens, devices, rooms and commands. No React and no native modules in here, so
// it is tested against the real server.
import { type CloudDevice, type CloudRoom, parseDevice, parseRoom } from './types';

// `code`: the server's reason, or 'network' | 'timeout' | 'signed_out' | 'bad_answer'.
export class CloudError extends Error {
  constructor(
    public readonly code: string,
    public readonly status = 0,
  ) {
    super(code);
  }
}

export type Session = { email: string; accessToken: string; refreshToken: string; expiresAt: number };

// Where the session is kept: the phone's secure storage.
export type SessionStore = {
  load(): Promise<Session | null>;
  save(s: Session): Promise<void>;
  clear(): Promise<void>;
};

export type ShutterCommand =
  | { channel: number | 'all'; action: 'open' | 'close' | 'stop' }
  | { channel: number | 'all'; action: 'position'; position: number };
export type LightCommand = { channel: number; action: 'on' | 'off' };
export type DevicePatch = { name?: string; icon?: string; favorite?: boolean; roomId?: string | null };
export type RoomPatch = { name?: string; icon?: string };

const TIMEOUT_MS = 12000;
const RENEW_BEFORE_MS = 30000;

export class CloudClient {
  private session: Session | null = null;
  private renewing: Promise<string> | null = null;

  constructor(
    readonly url: string,
    private readonly store: SessionStore,
    private readonly o: { onSignedOut?: () => void; fetch?: typeof fetch } = {},
  ) {}

  // ---- sign-in

  // The saved session, without asking the server: the app also starts offline.
  async restore(): Promise<Session | null> {
    this.session = await this.store.load();
    return this.session;
  }

  register(email: string, password: string, clientName: string) {
    return this.enter('/v1/auth/register', email, password, clientName);
  }

  login(email: string, password: string, clientName: string) {
    return this.enter('/v1/auth/login', email, password, clientName);
  }

  private async enter(path: string, email: string, password: string, clientName: string) {
    const address = email.trim().toLowerCase();
    await this.keep(address, await this.send('POST', path, { email: address, password, clientName }));
  }

  // The phone forgets the session even when the server cannot be told.
  async logout() {
    if (this.session) await this.request('POST', '/v1/auth/logout').catch(() => undefined);
    await this.forget();
  }

  async changePassword(password: string, newPassword: string) {
    await this.request('POST', '/v1/me/password', { password, newPassword });
  }

  async deleteAccount(password: string) {
    await this.request('DELETE', '/v1/me', { password });
    await this.forget();
  }

  private async keep(email: string, answer: unknown) {
    const a = answer as { accessToken?: unknown; refreshToken?: unknown; expiresInS?: unknown } | null;
    if (typeof a?.accessToken !== 'string' || typeof a.refreshToken !== 'string' || typeof a.expiresInS !== 'number') throw new CloudError('bad_answer');
    const s: Session = { email, accessToken: a.accessToken, refreshToken: a.refreshToken, expiresAt: Date.now() + a.expiresInS * 1000 };
    await this.store.save(s); // first: a used refresh token does not work again
    this.session = s;
  }

  private async forget() {
    this.session = null;
    await this.store.clear();
  }

  // A valid access token. `rejected`: the one the server just refused.
  accessToken(rejected?: string): Promise<string> {
    const s = this.session;
    if (!s) return Promise.reject(new CloudError('signed_out', 401));
    if (s.accessToken !== rejected && s.expiresAt - Date.now() > RENEW_BEFORE_MS) return Promise.resolve(s.accessToken);
    // One renewal at a time, whoever asks.
    this.renewing ??= this.renew(s).finally(() => (this.renewing = null));
    return this.renewing;
  }

  private async renew(s: Session): Promise<string> {
    try {
      await this.keep(s.email, await this.send('POST', '/v1/auth/refresh', { refreshToken: s.refreshToken }));
    } catch (e) {
      if (!(e instanceof CloudError) || e.status !== 401) throw e; // no connection: still signed in
      // Signed out elsewhere, or the password was changed.
      if (this.session === s) {
        await this.forget();
        this.o.onSignedOut?.();
      }
      throw new CloudError('signed_out', 401);
    }
    return this.session!.accessToken;
  }

  // ---- devices and rooms

  async devices(): Promise<CloudDevice[]> {
    const r = (await this.request('GET', '/v1/devices')) as { devices?: unknown };
    if (!Array.isArray(r?.devices)) throw new CloudError('bad_answer');
    return r.devices.map(parseDevice).filter((d): d is CloudDevice => d !== null);
  }

  // null: not in this account (or it does not exist, the server does not tell).
  async device(id: string): Promise<CloudDevice | null> {
    try {
      return parseDevice(await this.request('GET', `/v1/devices/${id}`));
    } catch (e) {
      if (e instanceof CloudError && e.status === 404) return null;
      throw e;
    }
  }

  async updateDevice(id: string, patch: DevicePatch) {
    await this.request('PATCH', `/v1/devices/${id}`, patch);
  }

  async removeDevice(id: string) {
    await this.request('DELETE', `/v1/devices/${id}`);
  }

  async command(id: string, c: ShutterCommand | LightCommand) {
    await this.request('POST', `/v1/devices/${id}/commands`, c);
  }

  // One-time permission to add exactly this device to this account.
  async bindToken(deviceId: string): Promise<string> {
    const r = (await this.request('POST', '/v1/devices/bind-token', { deviceId })) as { bindToken?: unknown };
    if (typeof r?.bindToken !== 'string') throw new CloudError('bad_answer');
    return r.bindToken;
  }

  async rooms(): Promise<CloudRoom[]> {
    const r = (await this.request('GET', '/v1/rooms')) as { rooms?: unknown };
    if (!Array.isArray(r?.rooms)) throw new CloudError('bad_answer');
    return r.rooms.map(parseRoom).filter((x): x is CloudRoom => x !== null);
  }

  async createRoom(name: string, icon: string): Promise<CloudRoom> {
    const room = parseRoom(await this.request('POST', '/v1/rooms', { name, icon }));
    if (!room) throw new CloudError('bad_answer');
    return room;
  }

  async updateRoom(id: string, patch: RoomPatch) {
    await this.request('PATCH', `/v1/rooms/${id}`, patch);
  }

  async removeRoom(id: string) {
    await this.request('DELETE', `/v1/rooms/${id}`);
  }

  // ---- requests

  private async request(method: string, path: string, body?: unknown): Promise<unknown> {
    const token = await this.accessToken();
    try {
      return await this.send(method, path, body, token);
    } catch (e) {
      if (!(e instanceof CloudError) || e.status !== 401) throw e;
      return this.send(method, path, body, await this.accessToken(token));
    }
  }

  private async send(method: string, path: string, body?: unknown, token?: string): Promise<unknown> {
    const ac = new AbortController();
    const timer = setTimeout(() => ac.abort(), TIMEOUT_MS);
    try {
      const r = await (this.o.fetch ?? fetch)(this.url + path, {
        method,
        headers: { ...(body === undefined ? {} : { 'content-type': 'application/json' }), ...(token ? { authorization: `Bearer ${token}` } : {}) },
        body: body === undefined ? undefined : JSON.stringify(body),
        signal: ac.signal,
      });
      const text = await r.text();
      let json: unknown = null;
      try {
        json = text ? JSON.parse(text) : null;
      } catch {
        if (r.ok) throw new CloudError('bad_answer', r.status);
      }
      if (!r.ok) {
        const code = (json as { error?: unknown } | null)?.error;
        throw new CloudError(typeof code === 'string' ? code : `http_${r.status}`, r.status);
      }
      return json;
    } catch (e) {
      if (e instanceof CloudError) throw e;
      throw new CloudError(ac.signal.aborted ? 'timeout' : 'network');
    } finally {
      clearTimeout(timer);
    }
  }
}
