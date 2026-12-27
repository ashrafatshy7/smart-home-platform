import type { CloudDevice } from '../lib/cloud/types';
import { parseDevice, parseUpdate } from '../lib/cloud/types';
import { type AppState, DEFAULT_SETTINGS, defaultIcon, type Device, migrate, shutterDevices } from '../state/store';
import { merge } from '../state/sync';

jest.mock('@react-native-async-storage/async-storage', () => jest.requireActual('@react-native-async-storage/async-storage/jest/async-storage-mock'));

const cloudDevice = (id: string, more: Partial<CloudDevice> = {}): CloudDevice => ({ id, name: 'Salon', icon: 'sofa', favorite: false, roomId: null, type: 'dual_shutter', channels: 2, firmware: '3.2.1', online: true, state: null, ...more });
const device = (deviceId: string, more: Partial<Device> = {}): Device => ({
  deviceId, paired: true, account: true, name: 'Old', type: 'dual_shutter', model: 'M', firmware: '3.2.0', capabilities: ['position'], channels: 2,
  positionEstimated: true, host: '10.0.0.5', roomId: null, icon: 'blinds', favorite: true, addedAt: 7, ...more,
});
const [A, B, C] = ['C6-00000001', 'C6-00000002', 'C6-00000003'];

describe('the account decides', () => {
  it('takes name, room, icon and favorite from the server and keeps what this phone knows', () => {
    const { devices } = merge({ devices: { [A]: device(A) }, rooms: [] }, [cloudDevice(A, { roomId: 'r1' })], [{ id: 'r1', name: 'Up', icon: 'bed' }]);
    expect(devices[A]).toMatchObject({ name: 'Salon', roomId: 'r1', icon: 'sofa', favorite: false, firmware: '3.2.1', paired: true, account: true, host: '10.0.0.5', addedAt: 7 });
  });

  it('adds devices of other phones, and removes them when they leave the account', () => {
    const added = merge({ devices: {}, rooms: [] }, [cloudDevice(A), cloudDevice(B)], [], 100).devices;
    expect(added[A]).toMatchObject({ paired: false, account: true, host: '', addedAt: 100 });
    expect(added[B].addedAt).toBe(101);
    expect(Object.keys(merge({ devices: added, rooms: [] }, [cloudDevice(B)], []).devices)).toEqual([B]);
  });

  it('keeps a device paired with this phone, marked as not in the account', () => {
    const { devices } = merge({ devices: { [C]: device(C, { roomId: 'gone' }) }, rooms: [{ id: 'gone', name: 'x', icon: 'home' }] }, [], []);
    expect(devices[C]).toMatchObject({ paired: true, account: false, roomId: null });
  });

  it('keeps rooms that are not on the server yet', () => {
    const local = { id: 'l1', name: 'Attic', icon: 'home' as const, local: true };
    const { rooms } = merge({ devices: {}, rooms: [local, { id: 'gone', name: 'x', icon: 'home' }] }, [], [{ id: 'r1', name: 'Up', icon: 'spaceship' }]);
    expect(rooms).toEqual([{ id: 'r1', name: 'Up', icon: 'home' }, local]);
  });
});

describe('controllers with lights', () => {
  const reported = (...caps: ('cover' | 'onoff')[]) => parseDevice({ id: A, state: { channels: caps.map((cap, i) => ({ ch: i + 1, cap })) } })!.state;
  const first = (d: CloudDevice, prev?: Device) => merge({ devices: prev ? { [A]: prev } : {}, rooms: [] }, [d], []).devices[A];

  it('are known by their channels on a phone that is not paired with them', () => {
    const added = first(cloudDevice(A));
    expect(added.capabilities).toEqual(['position']); // nothing reported yet
    expect(first(cloudDevice(A, { state: reported('onoff') }), added).capabilities).toEqual(['onoff']);
    const mixed = first(cloudDevice(A, { state: reported('onoff', 'cover') }), added);
    expect(mixed.capabilities).toEqual(['position', 'onoff']);
    expect(first(cloudDevice(A), mixed).capabilities).toEqual(['position', 'onoff']);
    // A paired phone has it from the device itself, but may be away when that gets another sketch.
    const paired = (capabilities: string[], ...caps: ('cover' | 'onoff')[]) => first(cloudDevice(A, { state: reported(...caps) }), device(A, { capabilities })).capabilities;
    expect(paired(['open', 'position'], 'cover')).toEqual(['open', 'position']);
    expect(paired(['open', 'position'], 'cover', 'onoff')).toEqual(['open', 'position', 'onoff']);
    expect(paired(['onoff'], 'onoff', 'cover')).toEqual(['onoff', 'position']);
  });

  it('have the light icon only when there is no shutter, and keep the chosen one', () => {
    expect(defaultIcon({ shutters: false, lights: true })).toBe('light');
    expect(defaultIcon({ shutters: true, lights: true })).toBe('blinds');
    expect(defaultIcon({ shutters: false, lights: false })).toBe('blinds');
    expect(first(cloudDevice(A, { icon: 'spaceship', state: reported('onoff') })).icon).toBe('light');
    expect(first(cloudDevice(A, { icon: 'light', state: reported('cover') })).icon).toBe('light');
    expect(first(cloudDevice(A, { icon: 'bed', state: reported('onoff') })).icon).toBe('bed');
  });

  it('are not opened and closed together with the shutters', () => {
    const live = (...caps: ('cover' | 'onoff')[]) => ({ channels: reported(...caps) });
    const state = {
      devices: { [A]: device(A, { addedAt: 3 }), [B]: device(B, { addedAt: 1 }), [C]: device(C, { addedAt: 2, capabilities: ['onoff'] }) },
      live: { [A]: live('onoff', 'cover'), [B]: live('onoff', 'onoff') },
    } as unknown as AppState;
    expect(shutterDevices(state)).toEqual([A]);
    // Before the first state: what each said when it was added.
    expect(shutterDevices({ ...state, live: {} })).toEqual([B, A]);
  });
});

describe('answers of the server are checked', () => {
  it('refuses what is not a device and drops broken channels', () => {
    expect(parseDevice({ id: '../../etc' })).toBeNull();
    expect(parseDevice({ id: A, state: { channels: [{ ch: 1, position: 500 }, 'x', { position: 3 }] } })?.state).toMatchObject([{ ch: 1, position: 100 }]);
    expect(parseUpdate({ type: 'state', deviceId: 'nope', online: true })).toBeNull();
  });

  it('keeps the order of the channels, and leaves out a kind it does not know', () => {
    const state = { channels: [{ ch: 1, cap: 'cover' }, { ch: 3, cap: 'onoff', on: true }, { ch: 4, cap: 'fan' }, { ch: 2, cap: 'cover' }] };
    for (const list of [parseDevice({ id: A, state })!.state!, parseUpdate({ type: 'state', deviceId: A, online: true, state })!.state!]) {
      expect(list.map((c) => c.ch)).toEqual([1, 3, 2]);
      expect(list[1]).toMatchObject({ cap: 'onoff', on: true });
    }
  });
});

describe('data of the version without accounts', () => {
  it('keeps devices and rooms, and drops the Home Assistant address', () => {
    const { paired: _p, account: _a, ...old } = device(A);
    const p = migrate({ devices: { [A]: old }, rooms: [{ id: 'l1', name: 'Attic', icon: 'home' }], settings: { theme: 'dark', haUrl: 'https://ha.example' } });
    expect(p.owner).toBeNull();
    expect(p.devices[A]).toMatchObject({ paired: true, account: false, name: 'Old' });
    expect(p.rooms).toEqual([{ id: 'l1', name: 'Attic', icon: 'home', local: true }]);
    expect(p.settings).toEqual({ ...DEFAULT_SETTINGS, theme: 'dark' });
  });
});
