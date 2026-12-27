// A device's names and settings on their way to and from the settings screen. Pure.
//
// Firmware before 3.5 closes the connection on a frame over 1024 bytes, with its MAC, so
// only what changed is sent, in several requests when it is still too long.
import type { ChannelState } from './protocol/types';
import { CHANNEL_NAME_BYTES, cleanName, utf8Length } from './text';

export const MAX_FRAME_BYTES = 1024;

// `shutters` and `lights` are lists by number: an empty object where the number is not of
// that kind. They may be shorter than the highest number. No `lights` before firmware 3.5.
export type DeviceSettingsData = {
  device?: { name?: string };
  led?: { brightness?: number };
  provisioning?: { pairing_window_s?: number };
  shutters?: Partial<{ name: string; travel_up_s: number; travel_down_s: number }>[];
  lights?: { name?: string }[];
};

// What the user types for one channel. up / down: travel times, only of a shutter.
export type ShutterEdit = { cap: 'cover'; ch: number; name: string; up: string; down: string };
export type LightEdit = { cap: 'onoff'; ch: number; name: string };
export type ChannelEdit = ShutterEdit | LightEdit;

export function editsFrom(s: DeviceSettingsData): ChannelEdit[] {
  return [
    ...(s.shutters ?? []).flatMap((x, i): ChannelEdit[] =>
      x.travel_up_s === undefined ? [] : [{ cap: 'cover', ch: i + 1, name: x.name ?? '', up: String(x.travel_up_s), down: String(x.travel_down_s) }],
    ),
    ...(s.lights ?? []).flatMap((x, i): ChannelEdit[] => (x.name === undefined ? [] : [{ cap: 'onoff', ch: i + 1, name: x.name }])),
  ];
}

// The settings do not tell the order of the channels, the device's state does.
export function inOrder(edits: ChannelEdit[], channels: ChannelState[]): ChannelEdit[] {
  return channels.flatMap((c) => edits.filter((e) => e.ch === c.ch && e.cap === c.cap));
}

// A request as lib/protocol/connection.ts sends it, "<mac>.<json>", with the longest `seq`.
const frameBytes = (op: string, params: object) => 64 + 1 + utf8Length(JSON.stringify({ ...params, op, seq: 2 ** 32 - 1 }));

type Rename = { name?: string; channels: { ch: number; name: string }[] };

// The requests (op `rename`) for new names. name: of the device, undefined = it stays.
export function renameRequests(name: string | undefined, channels: Rename['channels']): Rename[] {
  const all: Rename[] = [];
  let next: Rename = { ...(name ? { name } : {}), channels: [] };
  for (const c of channels) {
    const longer = { ...next, channels: [...next.channels, c] };
    if (frameBytes('rename', longer) <= MAX_FRAME_BYTES) next = longer;
    else {
      all.push(next);
      next = { channels: [c] };
    }
  }
  return next.name || next.channels.length > 0 ? [...all, next] : all;
}

// The channels whose name was changed. An empty name is not one: the old name stays.
export function changedNames(s: DeviceSettingsData, edits: ChannelEdit[]): Rename['channels'] {
  return edits
    .map((e) => ({ ch: e.ch, name: cleanName(e.name, CHANNEL_NAME_BYTES), old: (e.cap === 'cover' ? s.shutters : s.lights)?.[e.ch - 1]?.name }))
    .filter((x) => x.name && x.name !== x.old)
    .map(({ ch, name }) => ({ ch, name }));
}

type Travel = { travel_up_s?: number; travel_down_s?: number };
type Patch = { led?: { brightness: number }; shutters?: Travel[] };

// The requests (op `set_settings`) for what else was changed. brightness: undefined = it stays.
export function settingsPatches(s: DeviceSettingsData, brightness: number | undefined, edits: ChannelEdit[]): Patch[] {
  const all: Patch[] = [];
  let next: Patch = brightness === undefined ? {} : { led: { brightness } };
  const seconds = (typed: string) => Number(typed.replace(',', '.'));
  for (const e of edits) {
    if (e.cap !== 'cover') continue;
    const old = s.shutters?.[e.ch - 1];
    const travel: Travel = {};
    if (seconds(e.up) !== old?.travel_up_s) travel.travel_up_s = seconds(e.up);
    if (seconds(e.down) !== old?.travel_down_s) travel.travel_down_s = seconds(e.down);
    if (Object.keys(travel).length === 0) continue;
    const longer = { ...next, shutters: withTravel(next.shutters, e.ch, travel) };
    if (frameBytes('set_settings', { patch: longer }) <= MAX_FRAME_BYTES) next = longer;
    else {
      all.push(next);
      next = { shutters: withTravel([], e.ch, travel) };
    }
  }
  return Object.keys(next).length > 0 ? [...all, next] : all;
}

// The list by number, with an empty object for each shutter that stays as it is.
function withTravel(list: Travel[] = [], ch: number, travel: Travel): Travel[] {
  return Array.from({ length: Math.max(list.length, ch) }, (_, i) => (i === ch - 1 ? travel : (list[i] ?? {})));
}
