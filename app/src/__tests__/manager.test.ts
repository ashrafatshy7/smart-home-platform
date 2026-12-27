// How a command reaches a device: the direct session at home, the server otherwise.
import type { CloudUpdate } from '../lib/cloud/types';
import { initI18n } from '../i18n';
import { deviceManager } from '../lib/net/manager';
import { type Device, useApp } from '../state/store';

const mockSent: Record<string, unknown>[] = []; // over the direct session
const mockCommand = jest.fn(async (_id: string, _c: object) => undefined);
const mockBoard: { info: object | null; state: object } = { info: null, state: {} };

jest.mock('@react-native-async-storage/async-storage', () => jest.requireActual('@react-native-async-storage/async-storage/jest/async-storage-mock'));
jest.mock('@react-native-community/netinfo', () => ({ __esModule: true, default: { fetch: async () => ({ type: 'wifi' }), addEventListener: () => () => undefined } }));
jest.mock('../state/secure', () => ({ loadDeviceKey: async () => new Uint8Array(32), getClientId: async () => 'client', deleteDeviceKey: async () => undefined, deleteOldSecrets: async () => undefined }));
jest.mock('../lib/discovery/discovery', () => ({ locateDevice: async () => Promise.reject(new Error('device_not_found')) }));
jest.mock('../lib/protocol/http', () => ({ getInfo: async () => mockBoard.info }));
jest.mock('../lib/cloud', () => ({ cloud: { command: (id: string, c: object) => mockCommand(id, c), updateDevice: async () => undefined } }));
jest.mock('../lib/cloud/hub', () => {
  const server: { say?: (u: CloudUpdate) => void } = {};
  return {
    server,
    CloudHub: class {
      status = 'online';
      constructor(_client: unknown, o: { onUpdate: (u: CloudUpdate) => void }) {
        server.say = o.onUpdate;
      }
      start() {}
      stop() {}
      restart() {}
    },
  };
});
jest.mock('../lib/protocol/connection', () => ({
  ...jest.requireActual('../lib/protocol/connection'),
  DeviceConnection: class {
    status = 'idle';
    o: { onStatus: (s: string) => void };
    constructor(o: { onStatus: (s: string) => void }) {
      this.o = o;
    }
    async open() {
      this.status = 'online';
      this.o.onStatus('online');
    }
    close() {
      this.status = 'idle';
    }
    async request(op: string, params: object = {}) {
      mockSent.push({ op, ...params });
      return { re: 1, ok: true, ...(op === 'state' ? { state: mockBoard.state } : {}) };
    }
  },
}));

const [HOME, AWAY] = ['C6-00000001', 'C6-00000002'];
const device = (deviceId: string, more: Partial<Device> = {}): Device => ({
  deviceId, paired: true, account: true, name: 'Home', type: 'smart_home', model: 'M', firmware: '3.5.0', capabilities: ['onoff'], channels: 3,
  positionEstimated: true, host: '10.0.0.5', roomId: null, icon: 'blinds', favorite: true, addedAt: 1, ...more,
});
// The sketch: shutter 1, light 3, shutter 2.
const list = [
  { ch: 1, name: 'Salon', cap: 'cover', state: 'open', motion: 'idle', position: 100 },
  { ch: 3, name: 'Lamp', cap: 'onoff', on: false },
  { ch: 2, name: 'Kitchen', cap: 'cover', state: 'closed', motion: 'idle', position: 0 },
];
const reported = (state: unknown) => jest.requireMock('../lib/cloud/hub').server.say({ deviceId: AWAY, online: true, state });
const order = (id: string) => useApp.getState().live[id].channels.map((c) => c.ch);

beforeAll(async () => {
  initI18n('en');
  mockBoard.info = { capabilities: ['open', 'close', 'stop', 'position', 'calibrate', 'onoff'] };
  mockBoard.state = { deviceId: HOME, name: 'Home', type: 'smart_home', fw: '3.5.0', channels: list };
  useApp.setState({ devices: { [HOME]: device(HOME), [AWAY]: device(AWAY, { paired: false, host: '', capabilities: ['position'], addedAt: 2 }) } });
  deviceManager.start();
  expect(await deviceManager.waitOnline(HOME, 2000)).toBe(true);
});
afterAll(() => deviceManager.stop());
beforeEach(() => {
  mockSent.length = 0;
  mockCommand.mockClear();
});

describe('at home', () => {
  it('shows the channels in the order of the device', () => {
    expect(order(HOME)).toEqual([1, 3, 2]);
  });
  it('switches a light over the direct session', async () => {
    await deviceManager.light(HOME, 3, true);
    await deviceManager.light(HOME, 3, false);
    expect(mockSent).toEqual([{ op: 'light', ch: 3, action: 'on' }, { op: 'light', ch: 3, action: 'off' }]);
    expect(mockCommand).not.toHaveBeenCalled();
  });
  it('sends a double tap once', async () => {
    await Promise.all([deviceManager.light(HOME, 3, true), deviceManager.light(HOME, 3, true)]);
    expect(mockSent).toHaveLength(1);
  });
  it('learns that the board has other channels than when it was added', () => {
    expect(useApp.getState().devices[HOME].capabilities).toContain('position');
  });
});

describe('through the server', () => {
  it('switches a light and moves a shutter', async () => {
    reported(list);
    await deviceManager.light(AWAY, 3, true);
    await deviceManager.shutter(AWAY, 2, 'position', 40);
    expect(mockCommand.mock.calls).toEqual([[AWAY, { channel: 3, action: 'on' }], [AWAY, { channel: 2, action: 'position', position: 40 }]]);
    expect(mockSent).toEqual([]);
  });
  it('sends on, off, on as three commands, also when the first answer is late', async () => {
    reported(list);
    let answer = () => {};
    mockCommand.mockImplementationOnce(() => new Promise((r) => (answer = () => r(undefined))));
    const first = deviceManager.light(AWAY, 3, true);
    await deviceManager.light(AWAY, 3, false);
    const last = deviceManager.light(AWAY, 3, true);
    expect(deviceManager.light(AWAY, 3, true)).toBe(last); // a double tap
    expect(mockCommand.mock.calls.map(([, c]) => (c as { action: string }).action)).toEqual(['on', 'off', 'on']);
    answer();
    await Promise.all([first, last]);
    await deviceManager.light(AWAY, 3, true);
    expect(mockCommand).toHaveBeenCalledTimes(4); // nothing is remembered after the answer
  });
  it('allows nothing else', async () => {
    reported(list);
    await expect(deviceManager.request(AWAY, 'rename', { name: 'x' })).rejects.toMatchObject({ code: 'remote_unsupported' });
    expect(mockCommand).not.toHaveBeenCalled();
  });
  it('keeps the order, and names a light without a name as a light', () => {
    reported(list.map((c) => (c.ch === 1 ? c : { ...c, name: '' })));
    expect(order(AWAY)).toEqual([1, 3, 2]);
    expect(useApp.getState().live[AWAY].channels.map((c) => c.name)).toEqual(['Salon', 'Lamp', 'Kitchen']); // as known before
    reported([{ ch: 7, cap: 'onoff', name: '', on: true }, { ch: 5, cap: 'cover', name: '' }, { ch: 3, cap: 'cover', name: '' }]);
    expect(useApp.getState().live[AWAY].channels.map((c) => c.name)).toEqual(['Light 7', 'Shutter 5', 'Shutter 3']); // 3 was a light
  });
});

describe('all together', () => {
  it('is for the shutters, never for a light', async () => {
    reported(list);
    const r = await deviceManager.group([HOME, AWAY], 'close');
    expect(r.map((x) => x.status)).toEqual(['fulfilled', 'fulfilled']);
    expect(mockSent).toEqual([{ op: 'shutter', ch: 'all', action: 'close' }]);
    expect(mockCommand.mock.calls).toEqual([[AWAY, { channel: 'all', action: 'close' }]]);
  });
});
