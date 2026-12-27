// What the settings screen shows and sends: the order of the device, only what was
// changed, and never a frame that closes the connection of older firmware.
import { signFrame } from '../lib/protocol/auth';
import { parseState } from '../lib/protocol/types';
import { changedNames, type ChannelEdit, type DeviceSettingsData, editsFrom, inOrder, MAX_FRAME_BYTES, renameRequests, settingsPatches } from '../lib/settings';
import { CHANNEL_NAME_BYTES, cleanName, utf8Length } from '../lib/text';

const shutter = (name: string, up = 20, down = 19) => ({ name, travel_up_s: up, travel_down_s: down, end_overrun_s: 1 });
// The sketch: shutter 1, light 3, shutter 2.
const mixed: DeviceSettingsData = {
  device: { name: 'Home' }, led: { brightness: 120 },
  shutters: [shutter('Salon'), shutter('Kitchen', 30.5, 28)], lights: [{}, {}, { name: 'Lamp' }],
};
const state = (...list: [number, string][]) => parseState({ deviceId: 'C6-00000001', channels: list.map(([ch, cap]) => ({ ch, cap })) })!.channels;
const change = (edits: ChannelEdit[], ch: number, to: object) => edits.map((e) => (e.ch === ch ? { ...e, ...to } : e));

// As lib/protocol/connection.ts sends it.
const bytes = (op: string, params: object) => utf8Length(signFrame(new Uint8Array(32), 'c', JSON.stringify({ ...params, op, seq: 4294967295 })));

describe('the channels of a device', () => {
  it('are shown in the order of its state, both kinds mixed', () => {
    const rows = inOrder(editsFrom(mixed), state([1, 'cover'], [3, 'onoff'], [2, 'cover']));
    expect(rows).toEqual([
      { cap: 'cover', ch: 1, name: 'Salon', up: '20', down: '19' },
      { cap: 'onoff', ch: 3, name: 'Lamp' },
      { cap: 'cover', ch: 2, name: 'Kitchen', up: '30.5', down: '28' },
    ]);
    expect(inOrder(editsFrom(mixed), state([3, 'onoff'], [2, 'cover'], [1, 'cover'])).map((e) => e.ch)).toEqual([3, 2, 1]);
  });
  it('can be only lights, or only shutters of older firmware', () => {
    expect(editsFrom({ shutters: [{}, {}], lights: [{ name: 'Hall' }, { name: 'Porch' }] }).map((e) => `${e.cap} ${e.ch}`)).toEqual(['onoff 1', 'onoff 2']);
    expect(editsFrom({ shutters: [shutter('A'), {}, shutter('C')] }).map((e) => `${e.cap} ${e.ch}`)).toEqual(['cover 1', 'cover 3']);
    expect(editsFrom({})).toEqual([]);
  });
});

describe('saving', () => {
  const edits = editsFrom(mixed);
  it('sends nothing when nothing was changed', () => {
    expect(renameRequests(undefined, changedNames(mixed, edits))).toEqual([]);
    expect(settingsPatches(mixed, undefined, edits)).toEqual([]);
  });
  it('sends only the changed names, of shutters and lights', () => {
    const changed = change(change(edits, 3, { name: ' Lampe ' }), 1, { name: '' }); // an empty name is not saved
    expect(renameRequests(undefined, changedNames(mixed, changed))).toEqual([{ channels: [{ ch: 3, name: 'Lampe' }] }]);
    expect(renameRequests('House', [])).toEqual([{ name: 'House', channels: [] }]);
  });
  it('sends only the changed travel times, by number', () => {
    expect(settingsPatches(mixed, undefined, change(edits, 2, { up: '31,5' }))).toEqual([{ shutters: [{}, { travel_up_s: 31.5 }] }]);
    expect(settingsPatches(mixed, 255, change(edits, 1, { up: '20.0', down: '18' }))).toEqual([{ led: { brightness: 255 }, shutters: [{ travel_down_s: 18 }] }]);
    expect(settingsPatches(mixed, 0, change(edits, 3, { name: 'x' }))).toEqual([{ led: { brightness: 0 } }]);
  });
});

describe('frames (1024 bytes with the MAC before firmware 3.5)', () => {
  const channels = Array.from({ length: 32 }, (_, i) => ({ ch: i + 1, name: cleanName('תאורת הכניסה ליד הדלת הגדולה', CHANNEL_NAME_BYTES) }));

  it('one request while it fits', () => {
    expect(renameRequests('Home', channels.slice(0, 8))).toEqual([{ name: 'Home', channels: channels.slice(0, 8) }]);
  });
  it('several for many long names: each fits, nothing is lost or moved', () => {
    const all = renameRequests('שם ארוך של בקר בבית', channels);
    expect(bytes('rename', { name: 'x', channels })).toBeGreaterThan(MAX_FRAME_BYTES);
    expect(all.length).toBeGreaterThan(1);
    for (const r of all) expect(bytes('rename', r)).toBeLessThanOrEqual(MAX_FRAME_BYTES);
    expect(all.flatMap((r) => r.channels)).toEqual(channels);
    expect(all.map((r) => r.name)).toEqual(['שם ארוך של בקר בבית', ...all.slice(1).map(() => undefined)]);
  });
  it('counts what JSON adds to a name', () => {
    const quotes = channels.map(({ ch }) => ({ ch, name: '"'.repeat(CHANNEL_NAME_BYTES) }));
    const all = renameRequests('"'.repeat(31), quotes);
    for (const r of all) expect(bytes('rename', r)).toBeLessThanOrEqual(MAX_FRAME_BYTES);
    expect(all.flatMap((r) => r.channels)).toEqual(quotes);
  });
  it('several for the travel times of many shutters, each for the right one', () => {
    const many: DeviceSettingsData = { shutters: Array.from({ length: 32 }, (_, i) => shutter(`S${i}`)) };
    const all = settingsPatches(many, 40, editsFrom(many).map((e) => ({ ...e, up: String(100.25 + e.ch), down: String(200.25 + e.ch) })));
    expect(all.length).toBeGreaterThan(1);
    for (const patch of all) expect(bytes('set_settings', { patch })).toBeLessThanOrEqual(MAX_FRAME_BYTES);
    const merged: object[] = [];
    for (const p of all) p.shutters?.forEach((s, i) => (merged[i] = { ...merged[i], ...s }));
    expect(merged).toEqual(Array.from({ length: 32 }, (_, i) => ({ travel_up_s: 101.25 + i, travel_down_s: 201.25 + i })));
    expect(all.filter((p) => p.led)).toHaveLength(1);
  });
});
