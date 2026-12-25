import { linkOf } from '../lib/net/route';
import { parseState } from '../lib/protocol/types';

describe('connection indicator', () => {
  it('shows Local / Cloud / Offline / Sync pending', () => {
    expect(linkOf({ local: true, remote: false }, 'synced')).toBe('local');
    expect(linkOf({ local: true, remote: false }, 'pending')).toBe('pending');
    expect(linkOf({ local: false, remote: true }, 'pending')).toBe('cloud');
    expect(linkOf({ local: false, remote: false }, undefined)).toBe('offline');
  });
});

describe('device state from firmware 3.x', () => {
  it('parses the cloud sync state', () => {
    const st = parseState({ deviceId: 'C6-A3F2B8CA', channels: [], net: { mqtt: 'connected', cloud: 'pending' } });
    expect(st?.net.cloud).toBe('pending');
    expect(parseState({ deviceId: 'C6-A3F2B8CA', channels: [], net: { cloud: 'bogus' } })?.net.cloud).toBeUndefined();
  });
});
