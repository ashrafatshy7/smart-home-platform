// App state. Persisted (AsyncStorage): devices (no secrets), rooms and settings.
// In memory only: live connection status and device state. Devices and rooms of the
// account come from the server (state/sync.ts); this copy is what the app shows offline.
import AsyncStorage from '@react-native-async-storage/async-storage';
import { create } from 'zustand';
import { createJSONStorage, persist } from 'zustand/middleware';

import type { ConnStatus } from '../lib/protocol/connection';
import { type DeviceState, kindsOf } from '../lib/protocol/types';
import { deleteOldSecrets } from './secure';

export const ICONS = ['blinds', 'window', 'door', 'sun', 'home', 'bed', 'sofa', 'kitchen', 'light'] as const;
export type DeviceIcon = (typeof ICONS)[number];

// Of a new device, until the user chooses another one.
export const defaultIcon = (has: ReturnType<typeof kindsOf>): DeviceIcon => (has.lights && !has.shutters ? 'light' : 'blinds');

export type Device = {
  deviceId: string;
  paired: boolean; // this phone has a key of its own: direct control at home
  account: boolean; // in the user's account: control from anywhere, on every phone
  name: string;
  type: string;
  model: string;
  firmware: string;
  capabilities: string[];
  channels: number;
  positionEstimated: boolean;
  host: string; // last known address ('' = never seen at home by this phone)
  roomId: string | null;
  icon: DeviceIcon;
  favorite: boolean;
  addedAt: number;
};

// local: made before the app had accounts, not on the server yet (state/sync.ts)
export type Room = { id: string; name: string; icon: DeviceIcon; local?: boolean };

export type ThemePref = 'system' | 'light' | 'dark';
export type LanguagePref = 'system' | 'en' | 'he' | 'ar';

export type Settings = {
  theme: ThemePref;
  language: LanguagePref;
  haptics: boolean;
  clientName: string; // shown in the device's list of paired apps
  ezFallbackToAp: boolean; // offer AP mode automatically when EZ mode fails
};

// How a device is reached right now: its own local session, or through the server.
export type Via = 'local' | 'remote';
// What the connection indicator shows (lib/net/route.ts).
export type Link = 'local' | 'cloud' | 'offline' | 'pending';

type Persisted = {
  owner: string | null; // the account this phone's devices and rooms belong to
  devices: Record<string, Device>;
  rooms: Room[];
  settings: Settings;
};

type Live = {
  status: Record<string, ConnStatus>;
  live: Record<string, DeviceState>;
  via: Record<string, Via>;
  link: Record<string, Link>;
};

type Actions = {
  setOwner: (email: string | null) => void;
  setHome: (devices: Record<string, Device>, rooms: Room[]) => void;
  clearHome: () => void;
  upsertDevice: (d: Device) => void;
  updateDevice: (id: string, patch: Partial<Device>) => void;
  removeDevice: (id: string) => void;
  putRoom: (r: Room) => void;
  removeRoom: (id: string) => void;
  setSettings: (patch: Partial<Settings>) => void;
  setStatus: (id: string, s: ConnStatus) => void;
  setLive: (id: string, s: DeviceState) => void;
  setVia: (id: string, v: Via) => void;
  setLink: (id: string, l: Link) => void;
};

export type AppState = Persisted & Live & Actions;

export const DEFAULT_SETTINGS: Settings = {
  theme: 'system',
  language: 'system',
  haptics: true,
  clientName: '',
  ezFallbackToAp: true,
};

// Version 1 had no accounts: its devices are paired with this phone only, and it
// could keep a Home Assistant token for remote control.
export function migrate(old: unknown): Persisted {
  const p = (old ?? {}) as Partial<Persisted>;
  const { haUrl: _, ...settings } = (p.settings ?? {}) as Partial<Settings> & { haUrl?: string };
  void deleteOldSecrets().catch(() => undefined);
  return {
    owner: null,
    devices: Object.fromEntries(Object.entries(p.devices ?? {}).map(([id, d]) => [id, { ...d, paired: true, account: false }])),
    rooms: (p.rooms ?? []).map((r) => ({ ...r, local: true })),
    settings: { ...DEFAULT_SETTINGS, ...settings },
  };
}

export const useApp = create<AppState>()(
  persist(
    (set) => ({
      owner: null,
      devices: {},
      rooms: [],
      settings: DEFAULT_SETTINGS,
      status: {},
      live: {},
      via: {},
      link: {},
      setOwner: (owner) => set({ owner }),
      setHome: (devices, rooms) => set({ devices, rooms }),
      clearHome: () => set({ owner: null, devices: {}, rooms: [], status: {}, live: {}, via: {}, link: {} }),
      upsertDevice: (d) => set((s) => ({ devices: { ...s.devices, [d.deviceId]: d } })),
      updateDevice: (id, patch) =>
        set((s) => (s.devices[id] ? { devices: { ...s.devices, [id]: { ...s.devices[id], ...patch } } } : s)),
      removeDevice: (id) =>
        set((s) => {
          const devices = { ...s.devices };
          const status = { ...s.status };
          const live = { ...s.live };
          const via = { ...s.via };
          const link = { ...s.link };
          delete devices[id];
          delete status[id];
          delete live[id];
          delete via[id];
          delete link[id];
          return { devices, status, live, via, link };
        }),
      putRoom: (r) => set((s) => ({ rooms: s.rooms.some((x) => x.id === r.id) ? s.rooms.map((x) => (x.id === r.id ? r : x)) : [...s.rooms, r] })),
      removeRoom: (id) =>
        set((s) => ({
          rooms: s.rooms.filter((r) => r.id !== id),
          devices: Object.fromEntries(
            Object.entries(s.devices).map(([k, d]) => [k, d.roomId === id ? { ...d, roomId: null } : d]),
          ),
        })),
      setSettings: (patch) => set((s) => ({ settings: { ...s.settings, ...patch } })),
      setStatus: (id, st) => set((s) => (s.status[id] === st ? s : { status: { ...s.status, [id]: st } })),
      setLive: (id, st) => set((s) => ({ live: { ...s.live, [id]: st } })),
      setVia: (id, v) => set((s) => (s.via[id] === v ? s : { via: { ...s.via, [id]: v } })),
      setLink: (id, l) => set((s) => (s.link[id] === l ? s : { link: { ...s.link, [id]: l } })),
    }),
    {
      name: 'smarthome-app',
      version: 2,
      migrate,
      storage: createJSONStorage(() => AsyncStorage),
      partialize: (s): Persisted => ({ owner: s.owner, devices: s.devices, rooms: s.rooms, settings: s.settings }),
      merge: (persisted, current) => {
        const p = (persisted ?? {}) as Partial<Persisted>;
        return { ...current, ...p, settings: { ...DEFAULT_SETTINGS, ...(p.settings ?? {}) } };
      },
    },
  ),
);

export const deviceList = (s: AppState) => Object.values(s.devices).sort((a, b) => a.addedAt - b.addedAt);

// The devices with a shutter: only for them is there anything to open, close and stop.
export const shutterDevices = (s: AppState) =>
  deviceList(s)
    .filter((d) => kindsOf(d.capabilities, s.live[d.deviceId]?.channels).shutters)
    .map((d) => d.deviceId);
