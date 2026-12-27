import { fromHex, toHex } from '../lib/crypto/hmac';
import { authMac, claimedProof, claimProof, clientKeyFor, deviceProof, macEquals, sessionKey, signFrame, verifyFrame } from '../lib/protocol/auth';
import { kindsOf, parseInfo, parseState, type ShutterState } from '../lib/protocol/types';
import { V } from './vectors';

const P = V.protocol;
const claimKey = fromHex(V.secrets.claimKeyHex);
const clientKey = fromHex(P.clientKeyHex);
const session = fromHex(P.sessionKeyHex);

describe('protocol MACs (same values as the firmware)', () => {
  it('claim', () => {
    expect(claimProof(claimKey, V.deviceId, P.clientId, P.nonce, P.cnonce)).toBe(P.claimProof);
    expect(toHex(clientKeyFor(claimKey, V.deviceId, P.clientId, P.nonce, P.cnonce))).toBe(P.clientKeyHex);
    expect(claimedProof(clientKey, V.deviceId, P.cnonce)).toBe(P.claimedProof);
  });
  it('session handshake', () => {
    expect(authMac(clientKey, V.deviceId, P.clientId, P.nonce, P.cnonce)).toBe(P.authMac);
    expect(deviceProof(clientKey, V.deviceId, P.clientId, P.cnonce, P.nonce)).toBe(P.deviceProof);
    expect(toHex(sessionKey(clientKey, P.nonce, P.cnonce))).toBe(P.sessionKeyHex);
  });
  it('frames', () => {
    expect(signFrame(session, 'c', P.clientFrameJson)).toBe(P.clientFrame);
    expect(signFrame(session, 's', P.deviceFrameJson)).toBe(P.deviceFrame);
    expect(verifyFrame(session, 's', P.deviceFrame)).toBe(P.deviceFrameJson);
  });
  it('rejects tampered, reflected or malformed frames', () => {
    expect(verifyFrame(session, 's', P.deviceFrame.replace('"seq":1', '"seq":2'))).toBeNull();
    expect(verifyFrame(session, 's', P.clientFrame)).toBeNull(); // app's own frame reflected back
    expect(verifyFrame(session, 's', 'x')).toBeNull();
    expect(verifyFrame(session, 's', `${'0'.repeat(64)}.{}`)).toBeNull();
    expect(verifyFrame(fromHex('00'.repeat(32)), 's', P.deviceFrame)).toBeNull();
  });
  it('macEquals only accepts 64 hex characters', () => {
    expect(macEquals(P.authMac, P.authMac.toUpperCase())).toBe(true);
    expect(macEquals(P.authMac, P.authMac.slice(0, 63))).toBe(false);
    expect(macEquals(P.authMac, 42)).toBe(false);
    expect(macEquals(P.authMac, null)).toBe(false);
  });
});

describe('message validation', () => {
  const info = {
    protocol: 1, deviceId: V.deviceId, deviceType: 'dual_shutter', name: 'Living room', model: 'm', firmwareVersion: '2.0.0',
    channels: 2, capabilities: ['open', 'close', 'stop', 'position', 7], positionEstimated: true, claimed: false, pairing: true,
    provSessionId: V.ezSession.sessionIdHex,
  };
  it('accepts a valid info answer', () => {
    const p = parseInfo(info)!;
    expect(p.deviceId).toBe(V.deviceId);
    expect(p.capabilities).toEqual(['open', 'close', 'stop', 'position']);
    expect(p.provSessionId).toBe(V.ezSession.sessionIdHex);
  });
  it('rejects wrong protocol or ID', () => {
    expect(parseInfo({ ...info, protocol: 2 })).toBeNull();
    expect(parseInfo({ ...info, deviceId: 'C6-cafe' })).toBeNull();
    expect(parseInfo(null)).toBeNull();
    expect(parseInfo([])).toBeNull();
    expect(parseInfo({ ...info, provSessionId: 'nothex' })?.provSessionId).toBeUndefined();
    expect(parseInfo({ ...info, provSessionId: undefined, provSession: '00112233445566778899aabbccddeeff' })?.provSessionId).toBeUndefined();
  });
  it('clamps state values', () => {
    const s = parseState({
      deviceId: V.deviceId, name: 'n', type: 't', fw: '2', uptimeS: 5,
      net: { state: 'READY', ssid: 'home', rssi: 50, ip: '10.0.0.2', mqtt: 'weird', pairing: true },
      channels: [{ ch: 1, name: 'a', state: 'open', motion: 'spinning', position: 140 }, { nope: true }],
    })!;
    expect(s.net.rssi).toBe(0);
    expect(s.net.mqtt).toBe('off');
    expect(s.channels).toHaveLength(1);
    expect(s.channels[0]).toMatchObject({ position: 100, motion: 'idle' });
    expect(parseState({ deviceId: 1 })).toBeNull();
  });
});

describe('position of a shutter', () => {
  const channel = (extra: object) =>
    parseState({ deviceId: 'C6-00000001', channels: [{ ch: 1, name: 'A', state: 'stopped', motion: 'idle', position: 50, ...extra }] })!.channels[0] as ShutterState;
  it('is unknown only when the device says so', () => {
    expect(channel({ positionKnown: false }).positionKnown).toBe(false);
    expect(channel({ positionKnown: true }).positionKnown).toBe(true);
    expect(channel({}).positionKnown).toBe(true); // firmware before 3.3
  });
});

describe('channels: shutters and lights', () => {
  const channels = (list: unknown[]) => parseState({ deviceId: 'C6-00000001', channels: list })!.channels;
  it('stay in the order of the device, whatever their numbers and kinds', () => {
    const list = channels([
      { ch: 1, name: 'Salon', cap: 'cover', state: 'open', motion: 'idle', position: 100 },
      { ch: 3, name: 'Lamp', cap: 'onoff', on: true, source: 'button' },
      { ch: 2, name: 'Kitchen', cap: 'cover', state: 'closed', motion: 'idle', position: 0 },
    ]);
    expect(list.map((c) => [c.ch, c.cap, c.name])).toEqual([[1, 'cover', 'Salon'], [3, 'onoff', 'Lamp'], [2, 'cover', 'Kitchen']]);
    expect(list[1]).toEqual({ cap: 'onoff', ch: 3, name: 'Lamp', on: true }); // no position, no motion
  });
  it('are shutters when the firmware does not say it (before 3.4), and left out when the kind is unknown', () => {
    expect(channels([{ ch: 1, name: 'A', position: 30 }, { ch: 2, cap: 'dimmer' }, { ch: 3, cap: 'onoff' }])).toMatchObject([
      { ch: 1, cap: 'cover', position: 30 },
      { ch: 3, cap: 'onoff', on: false },
    ]);
  });
  it('are at most 32', () => {
    expect(channels([{ ch: 32, cap: 'onoff' }])[0].ch).toBe(32);
    expect(parseInfo({ protocol: 1, deviceId: V.deviceId, channels: 32, capabilities: ['onoff'] })).toMatchObject({ channels: 32, capabilities: ['onoff'] });
  });
  it('say which kinds a device has; its capabilities do until they are known', () => {
    const [shutter, light] = channels([{ ch: 1, cap: 'cover' }, { ch: 2, cap: 'onoff' }]);
    expect(kindsOf(['onoff'], [shutter])).toEqual({ shutters: true, lights: false });
    expect(kindsOf(['position'], [light])).toEqual({ shutters: false, lights: true });
    expect(kindsOf(['open', 'close', 'stop', 'position', 'calibrate', 'onoff'], undefined)).toEqual({ shutters: true, lights: true });
    expect(kindsOf(['onoff'], [])).toEqual({ shutters: false, lights: true });
  });
});
