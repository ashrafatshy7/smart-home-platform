// Keeps every device reachable while the app is in the foreground and somebody is
// signed in, in two ways at once:
//  * at home: one authenticated session per device paired with this phone. It
//    reconnects with backoff and follows address changes (DHCP) through discovery.
//  * anywhere: the account's live connection to the server (lib/cloud), which
//    carries every device of the account.
// The direct way is preferred; the server takes over when the phone is away. Live
// state (also changes made with the physical buttons) goes into the store.
import NetInfo from '@react-native-community/netinfo';
import { AppState as RNAppState, type AppStateStatus } from 'react-native';

import i18n from '../../i18n';
import { cloud } from '../cloud';
import { CloudError, type LightCommand, type ShutterCommand } from '../cloud/client';
import { CloudHub } from '../cloud/hub';
import { joinAccount, JoinError } from '../cloud/join';
import type { CloudDevice, CloudRoom } from '../cloud/types';
import { locateDevice } from '../discovery/discovery';
import { type ConnStatus, DeviceConnection, type Reply, RequestError } from '../protocol/connection';
import { getInfo } from '../protocol/http';
import { type ChannelState, type DeviceInfo, type DeviceState, parseState, type ShutterAction } from '../protocol/types';
import { deleteDeviceKey, getClientId, loadDeviceKey } from '../../state/secure';
import { useSession } from '../../state/session';
import { useApp } from '../../state/store';
import { merge, roomFrom } from '../../state/sync';
import { backoffMs } from './backoff';
import { linkOf } from './route';

type Entry = {
  conn: DeviceConnection | null;
  attempt: number;
  timer: ReturnType<typeof setTimeout> | null;
  connecting: boolean;
  status: ConnStatus; // of the local session
};

// While the server reaches the device, the home network is searched only a few
// times (until the network changes): the phone is probably somewhere else.
const LOCAL_TRIES_WHILE_REMOTE = 6;

class DeviceManager {
  private entries = new Map<string, Entry>();
  private remote = new Map<string, { online: boolean; channels: ChannelState[] | null }>(); // as the server reports it
  private foreground = RNAppState.currentState !== 'background';
  private running = false;
  private listening = false;
  private inflight = new Map<string, { params: string; reply: Promise<Reply> }>(); // the last request of each kind
  private hub = new CloudHub(cloud, {
    onSync: (devices, rooms) => this.onSync(devices, rooms),
    onUpdate: (u) => {
      if (!useApp.getState().devices[u.deviceId]) return; // just added: the list follows
      this.setRemote(u.deviceId, u.online, u.state);
    },
    onStatus: (server) => {
      useSession.setState({ server });
      for (const id of Object.keys(useApp.getState().devices)) this.publish(id);
    },
  });

  private get active() {
    return this.running && this.foreground;
  }

  // After signing in.
  start() {
    if (this.running) return;
    this.running = true;
    this.listen();
    this.resume();
  }

  // After signing out.
  stop() {
    this.running = false;
    this.pause();
    this.remote.clear();
  }

  private listen() {
    if (this.listening) return;
    this.listening = true;
    RNAppState.addEventListener('change', (s: AppStateStatus) => {
      const was = this.active;
      this.foreground = s === 'active';
      if (this.active && !was) this.resume();
      if (!this.active && was) this.pause();
    });
    let network = '';
    NetInfo.addEventListener((n) => {
      const now = `${n.isConnected} ${n.type}`;
      if (n.isConnected) this.connectAll(true);
      // The first report only says which network the phone is on already.
      if (network && network !== now) this.hub.restart();
      network = now;
    });
    useApp.subscribe((s, prev) => {
      if (s.devices === prev.devices) return;
      for (const id of this.entries.keys()) if (!s.devices[id]) this.drop(id);
      this.connectAll(false);
    });
  }

  private resume() {
    this.hub.start();
    this.connectAll(true);
  }

  private pause() {
    this.hub.stop();
    for (const [id, e] of this.entries) {
      if (e.timer) clearTimeout(e.timer);
      e.timer = null;
      e.conn?.close();
      e.conn = null;
      this.setStatus(id, 'idle');
    }
  }

  private entry(id: string): Entry {
    let e = this.entries.get(id);
    if (!e) {
      e = { conn: null, attempt: 0, timer: null, connecting: false, status: 'idle' };
      this.entries.set(id, e);
    }
    return e;
  }

  // ---- what the screens show

  private isLocal(id: string) {
    return this.entries.get(id)?.conn?.status === 'online';
  }

  private isRemote(id: string) {
    return !this.isLocal(id) && this.hub.status === 'online' && !!useApp.getState().devices[id]?.account && !!this.remote.get(id)?.online;
  }

  private setStatus(id: string, s: ConnStatus) {
    this.entry(id).status = s;
    this.publish(id);
  }

  private publish(id: string) {
    const app = useApp.getState();
    const dev = app.devices[id];
    if (!dev) return;
    const local = this.isLocal(id);
    const remote = this.isRemote(id);
    if (remote) app.setLive(id, this.remoteState(id));
    if (local || remote) app.setVia(id, local ? 'local' : 'remote');
    app.setLink(id, linkOf({ local, remote }, app.live[id]?.net.cloud));
    const atHome = dev.paired ? this.entry(id).status : !this.active ? 'idle' : this.hub.status === 'connecting' ? 'connecting' : 'offline';
    app.setStatus(id, local || remote ? 'online' : atHome);
  }

  private setRemote(id: string, online: boolean, channels: ChannelState[] | null) {
    this.remote.set(id, { online, channels: channels ?? this.remote.get(id)?.channels ?? null });
    // Never seen at home: show the last known state, also while it is offline.
    if (!useApp.getState().live[id] && channels) useApp.getState().setLive(id, this.remoteState(id));
    this.publish(id);
  }

  // The channels are live; the rest is what the device last reported at home.
  private remoteState(id: string): DeviceState {
    const { devices, live } = useApp.getState();
    const [dev, prev] = [devices[id], live[id]];
    const channels = this.remote.get(id)?.channels ?? prev?.channels ?? [];
    const nameOf = ({ ch, cap }: ChannelState) =>
      prev?.channels.find((c) => c.ch === ch && c.cap === cap)?.name || i18n.t(cap === 'onoff' ? 'added.light' : 'added.shutter', { n: ch });
    return {
      deviceId: id,
      name: dev.name,
      type: dev.type,
      fw: dev.firmware,
      uptimeS: prev?.uptimeS ?? 0,
      net: prev?.net ?? { state: '', ssid: '', rssi: 0, ip: '', mqtt: 'off', pairing: false },
      cloud: { state: 'joined', connected: true },
      channels: channels.map((c) => ({ ...c, name: c.name || nameOf(c) })),
    };
  }

  // ---- the account

  private async onSync(devices: CloudDevice[], rooms: CloudRoom[]) {
    await this.uploadRooms(rooms);
    const app = useApp.getState();
    const home = merge(app, devices, rooms);
    app.setHome(home.devices, home.rooms);
    this.remote.clear();
    for (const d of devices) this.setRemote(d.id, d.online, d.state);
    for (const id of Object.keys(home.devices)) this.publish(id);
  }

  // Rooms made before there was an account move to it once.
  private async uploadRooms(rooms: CloudRoom[]) {
    for (const r of useApp.getState().rooms.filter((x) => x.local)) {
      let up = rooms.find((x) => x.name === r.name);
      if (!up) rooms.push((up = await cloud.createRoom(r.name, r.icon)));
      const { devices, rooms: all, setHome } = useApp.getState();
      const saved = roomFrom(up);
      setHome(
        Object.fromEntries(Object.entries(devices).map(([id, d]) => [id, d.roomId === r.id ? { ...d, roomId: saved.id } : d])),
        [...all.filter((x) => x.id !== r.id && x.id !== saved.id), saved],
      );
    }
  }

  // Adds a device this phone reaches at home to the signed-in account.
  async join(id: string) {
    if (!(await this.waitOnline(id, 15000))) throw new JoinError('not_home');
    const d = useApp.getState().devices[id];
    const added = await joinAccount({ deviceId: id, cloud, request: (op, params) => this.localRequest(id, op, params) });
    const { rooms, updateDevice } = useApp.getState();
    // What was chosen on this phone before goes along.
    const roomId = rooms.some((r) => r.id === d.roomId && !r.local) ? d.roomId : null;
    if (added) await cloud.updateDevice(id, { icon: d.icon, favorite: d.favorite, roomId }).catch(() => undefined);
    updateDevice(id, { account: true });
    await this.hub.refresh().catch(() => undefined);
  }

  // The device's own name counts. A rename at home reaches the other phones too.
  renamed(id: string, name: string) {
    const d = useApp.getState().devices[id];
    if (!name || !d || d.name === name) return;
    useApp.getState().updateDevice(id, { name });
    if (d.account) cloud.updateDevice(id, { name }).catch(() => undefined);
  }

  // ---- the home network

  connectAll(now: boolean) {
    if (!this.active) return;
    for (const d of Object.values(useApp.getState().devices)) {
      if (!d.paired) continue;
      const e = this.entry(d.deviceId);
      if (e.conn?.status === 'online' || e.connecting) continue;
      if (now) {
        e.attempt = 0;
        if (e.timer) clearTimeout(e.timer);
        e.timer = null;
      }
      if (!e.timer) void this.connect(d.deviceId);
    }
  }

  private drop(id: string) {
    const e = this.entries.get(id);
    if (e?.timer) clearTimeout(e.timer);
    this.entries.delete(id);
    this.remote.delete(id);
    e?.conn?.close();
  }

  private schedule(id: string) {
    const e = this.entry(id);
    if (!this.active || e.timer || !useApp.getState().devices[id]?.paired) return;
    if (this.isRemote(id) && e.attempt >= LOCAL_TRIES_WHILE_REMOTE) return;
    const delay = backoffMs(e.attempt++);
    e.timer = setTimeout(() => {
      e.timer = null;
      void this.connect(id);
    }, delay);
  }

  private async connect(id: string) {
    const e = this.entry(id);
    const dev = useApp.getState().devices[id];
    if (!dev?.paired || e.connecting || !this.active) return;
    e.connecting = true;
    try {
      const key = await loadDeviceKey(id);
      if (!key) {
        this.setStatus(id, 'unauthorized');
        return;
      }
      // Only on Wi-Fi / Ethernet can the device be on the same network.
      const net = await NetInfo.fetch();
      let host: string | null = null;
      let info: DeviceInfo | null = null;
      if (net.type === 'wifi' || net.type === 'ethernet') {
        host = dev.host || null;
        info = host ? await getInfo(host, 2500) : null;
        if (!info) {
          // Address changed (DHCP) or device not here: look for it by ID.
          try {
            const found = await locateDevice(id, { hints: host ? [host] : [], timeoutMs: 8000 });
            host = found.host;
            info = found.info;
            useApp.getState().updateDevice(id, { host });
          } catch {
            host = null;
          }
        }
      }
      if (!host) {
        this.setStatus(id, 'offline');
        this.schedule(id);
        return;
      }
      const clientId = await getClientId();
      if (!this.active || this.entries.get(id) !== e) return; // paused or removed meanwhile
      e.conn?.close();
      const conn = new DeviceConnection({
        deviceId: id,
        clientId,
        clientKey: key,
        onStatus: (s) => {
          if (this.entries.get(id)?.conn !== conn) return;
          this.setStatus(id, s);
          if (s === 'offline') this.schedule(id);
        },
        onState: (st) => this.onLocalState(id, st),
      });
      e.conn = conn;
      await conn.open(host);
      e.attempt = 0;
      // Another sketch may have given the board its first shutter or light meanwhile.
      if (info && info.capabilities.join() !== dev.capabilities.join()) useApp.getState().updateDevice(id, { capabilities: info.capabilities });
      const reply = await conn.request('state');
      const st = parseState(reply.state);
      if (st) this.onLocalState(id, st);
    } catch (err) {
      if (err instanceof RequestError && err.code === 'unauthorized') {
        this.setStatus(id, 'unauthorized');
      } else {
        this.schedule(id);
      }
    } finally {
      e.connecting = false;
    }
  }

  private onLocalState(id: string, st: DeviceState) {
    if (!this.isLocal(id)) return;
    useApp.getState().setLive(id, st);
    this.publish(id); // the device's cloud sync state may have changed
    this.renamed(id, st.name);
  }

  // ---- commands

  // Over the direct session only: settings, pairing, joining an account.
  private localRequest(id: string, op: string, params: Record<string, unknown> = {}): Promise<Reply> {
    const conn = this.entries.get(id)?.conn;
    if (!conn || conn.status !== 'online') return Promise.reject(new RequestError('offline'));
    return conn.request(op, params);
  }

  // Sends one command. The same command to the same device while an identical
  // one is still waiting for its answer is not sent twice (double taps). Only the last
  // one counts: on, off, on are three commands, however slow the answers are.
  request(id: string, op: string, params: Record<string, unknown> = {}): Promise<Reply> {
    const key = `${id}|${op}`;
    const sent = JSON.stringify(params);
    const last = this.inflight.get(key);
    if (last?.params === sent) return last.reply;
    let p: Promise<Reply>;
    if (this.isLocal(id)) p = this.localRequest(id, op, params);
    else if (this.isRemote(id)) p = this.remoteRequest(id, op, params);
    else {
      this.connectAll(true);
      return Promise.reject(new RequestError('offline'));
    }
    const entry = {
      params: sent,
      reply: p.finally(() => {
        if (this.inflight.get(key) === entry) this.inflight.delete(key);
      }),
    };
    this.inflight.set(key, entry);
    return entry.reply;
  }

  // Through the server only the shutters and lights can be controlled.
  private async remoteRequest(id: string, op: string, { ch, action, position }: Record<string, unknown>): Promise<Reply> {
    if (op !== 'shutter' && op !== 'light') throw new RequestError('remote_unsupported');
    try {
      await cloud.command(id, { channel: ch, action, ...(position === undefined ? {} : { position }) } as ShutterCommand | LightCommand);
      return { re: 0, ok: true };
    } catch (e) {
      throw new RequestError(e instanceof CloudError ? e.code : 'failed');
    }
  }

  shutter(id: string, ch: number | 'all', action: ShutterAction, position?: number): Promise<Reply> {
    return this.request(id, 'shutter', position === undefined ? { ch, action } : { ch, action, position });
  }

  light(id: string, ch: number, on: boolean): Promise<Reply> {
    return this.request(id, 'light', { ch, action: on ? 'on' : 'off' });
  }

  // Group control: every shutter of every given device, in parallel. Never a light.
  async group(ids: string[], action: Exclude<ShutterAction, 'position'>) {
    return Promise.allSettled(ids.map((id) => this.shutter(id, 'all', action)));
  }

  // ---- removing

  // Removes the device from the account, and with it from every phone, and ends
  // this phone's own pairing. Rejects when the server cannot be reached.
  async forget(id: string) {
    if (useApp.getState().devices[id]?.account) {
      await cloud.removeDevice(id).catch((e: unknown) => {
        if (!(e instanceof CloudError && e.status === 404)) throw e; // 404: removed already
      });
    }
    await this.unpair(id);
    this.drop(id);
    useApp.getState().removeDevice(id);
  }

  async unpairAll() {
    await Promise.all(Object.keys(useApp.getState().devices).map((id) => this.unpair(id)));
  }

  // The device is asked to forget this phone's key as well (so the key is useless
  // even if it were ever recovered); when it is offline the key is still deleted here.
  private async unpair(id: string) {
    try {
      await this.localRequest(id, 'client_remove', { clientId: await getClientId() });
    } catch {
      // offline: the device keeps the entry until removed from another app or reset
    }
    await deleteDeviceKey(id);
  }

  // ---- waiting

  // Resolves true once the direct session is up (or false after timeoutMs).
  async waitOnline(id: string, timeoutMs = 10000): Promise<boolean> {
    const deadline = Date.now() + timeoutMs;
    this.connectAll(true);
    while (Date.now() < deadline) {
      if (this.isLocal(id)) return true;
      await new Promise((r) => setTimeout(r, 250));
    }
    return false;
  }

  reconnect(id: string) {
    this.hub.restart();
    const e = this.entry(id);
    e.attempt = 0;
    if (e.timer) clearTimeout(e.timer);
    e.timer = null;
    void this.connect(id);
  }
}

export const deviceManager = new DeviceManager();
