// The live side of the account while the app is open and signed in: reads the
// devices and rooms, then follows every change over one WebSocket (also changes
// made on another phone or at the wall buttons). Reconnects with backoff and
// reads everything again after each reconnection, so nothing is missed.
import { spreadBackoffMs } from '../net/backoff';
import { type CloudClient, CloudError } from './client';
import { type CloudDevice, type CloudRoom, type CloudUpdate, parseUpdate } from './types';

export type HubStatus = 'connecting' | 'online' | 'offline';

export type HubOptions = {
  onSync: (devices: CloudDevice[], rooms: CloudRoom[]) => void | Promise<void>;
  onUpdate: (u: CloudUpdate) => void;
  onStatus: (s: HubStatus) => void;
  createSocket?: (url: string) => WebSocket; // injected in tests
};

const READY_TIMEOUT_MS = 10000;
const SILENCE_MS = 75000; // the server says something at least every 30 s

export class CloudHub {
  private ws: WebSocket | null = null;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private attempt = 0;
  private running = false;
  private run = 0; // a stopped run never touches a newer one
  private rejected: string | undefined; // the token the server refused
  private renewing = false; // replacing a connection whose token ended
  private missed: CloudUpdate[] = []; // arrived while the lists were being read
  private refreshing: Promise<void> | null = null;
  private again = false;
  private _status: HubStatus = 'offline';

  constructor(
    private readonly client: CloudClient,
    private readonly o: HubOptions,
  ) {}

  get status() {
    return this._status;
  }

  start() {
    if (this.running) return;
    this.running = true;
    this.attempt = 0;
    this.setStatus('connecting');
    void this.connect(++this.run);
  }

  stop() {
    this.running = false;
    this.run++;
    this.disconnect();
    this.setStatus('offline');
  }

  // The network changed, or the app came back: do not wait for the backoff.
  restart() {
    if (!this.running) return;
    this.attempt = 0;
    this.disconnect();
    this.setStatus('connecting');
    void this.connect(++this.run);
  }

  // Reads the devices and rooms again. One reading at a time: a change that is
  // reported meanwhile starts another one. Throws when the server cannot be reached.
  refresh(): Promise<void> {
    if (this.refreshing) {
      this.again = true;
      return this.refreshing;
    }
    this.refreshing = this.read().finally(() => (this.refreshing = null));
    return this.refreshing;
  }

  private async read() {
    do {
      this.again = false;
      this.missed = [];
      const run = this.run;
      const [devices, rooms] = await Promise.all([this.client.devices(), this.client.rooms()]);
      if (run !== this.run) continue;
      await this.o.onSync(devices, rooms);
      // They may be newer than what was read.
      if (run === this.run) this.missed.forEach((u) => this.o.onUpdate(u));
    } while (this.again);
  }

  private disconnect() {
    if (this.timer) clearTimeout(this.timer);
    this.timer = null;
    const ws = this.ws;
    this.ws = null;
    if (ws) {
      ws.onopen = ws.onmessage = ws.onerror = ws.onclose = null;
      try {
        ws.close();
      } catch {
        // already closed
      }
    }
  }

  private setStatus(s: HubStatus) {
    if (this._status === s) return;
    this._status = s;
    this.o.onStatus(s);
  }

  private retry(run: number) {
    if (run !== this.run) return;
    this.disconnect();
    this.setStatus('offline');
    this.timer = setTimeout(() => void this.connect(run), spreadBackoffMs(this.attempt++));
  }

  private async connect(run: number) {
    let token: string;
    try {
      token = await this.client.accessToken(this.rejected);
    } catch (e) {
      // Signed out: the client has told the app, which stops this hub.
      if (!(e instanceof CloudError && e.code === 'signed_out')) this.retry(run);
      return;
    }
    this.rejected = undefined;
    if (run !== this.run) return;
    const url = `${this.client.url.replace(/^http/, 'ws')}/v1/live`;
    const ws = this.o.createSocket ? this.o.createSocket(url) : new WebSocket(url);
    this.ws = ws;
    this.timer = setTimeout(() => this.retry(run), READY_TIMEOUT_MS);
    ws.onopen = () => ws.send(JSON.stringify({ type: 'auth', token }));
    ws.onmessage = (ev: MessageEvent) => this.receive(run, ev.data);
    ws.onerror = () => this.retry(run);
    ws.onclose = (ev: CloseEvent) => {
      if (ev?.code !== 4401) return this.retry(run);
      // The token ended (it lasts 15 minutes) or was refused: come back with a new
      // one, at once if this connection had worked.
      this.rejected = token;
      if (this._status !== 'online' || this.renewing) return this.retry(run);
      this.renewing = true;
      this.disconnect();
      void this.connect(run);
    };
  }

  private receive(run: number, data: unknown) {
    if (run !== this.run) return;
    let msg: unknown;
    try {
      msg = JSON.parse(String(data));
    } catch {
      return;
    }
    if (this.timer) clearTimeout(this.timer);
    this.timer = setTimeout(() => this.retry(run), SILENCE_MS); // a dead connection makes no sound
    if ((msg as { type?: unknown } | null)?.type === 'ready') {
      // Read only now: whatever changes from here on arrives as an update.
      this.refresh().then(
        () => {
          if (run !== this.run) return;
          this.attempt = 0;
          this.renewing = false;
          this.setStatus('online');
        },
        () => this.retry(run),
      );
      return;
    }
    if ((msg as { type?: unknown } | null)?.type === 'changed') {
      this.refresh().catch(() => this.retry(run));
      return;
    }
    const u = parseUpdate(msg);
    if (!u) return;
    if (this.refreshing) this.missed.push(u);
    this.o.onUpdate(u);
  }
}
