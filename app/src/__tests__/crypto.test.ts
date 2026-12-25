import { constantTimeEqualHex, fromHex, hmacHex, isHex, toHex } from '../lib/crypto/hmac';
import {
  apSsidFor,
  base32,
  derivePairingSecrets,
  ezClaimKey,
  ezSessionId,
  formatSetupCode,
  normalizeSetupCode,
} from '../lib/crypto/pairing';
import { claimProof } from '../lib/protocol/auth';
import { V } from './vectors';

describe('HMAC-SHA256', () => {
  it('matches RFC 4231 test case 2', () => {
    expect(hmacHex('Jefe', 'what do ya want for nothing?')).toBe('5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843');
  });
  it('hex helpers round-trip and validate', () => {
    expect(toHex(fromHex('00ff10'))).toBe('00ff10');
    expect(() => fromHex('abc')).toThrow();
    expect(() => fromHex('zz')).toThrow();
    expect(isHex('abcd', 4, 4)).toBe(true);
    expect(isHex('abcg', 4, 4)).toBe(false);
    expect(constantTimeEqualHex('ABcd', 'abCD')).toBe(true);
    expect(constantTimeEqualHex('abcd', 'abce')).toBe(false);
    expect(constantTimeEqualHex('abcd', 'abc')).toBe(false);
  });
});

describe('setup code and identity', () => {
  it('builds the code from random bytes like the firmware', () => {
    expect(base32(fromHex(V.random8), 12)).toBe(V.codeFromRandom);
  });
  it('normalizes and formats codes', () => {
    expect(normalizeSetupCode(V.setupCodeInput)).toBe(V.setupCode);
    expect(formatSetupCode(V.setupCode)).toBe(V.setupCodeFormatted);
    expect(normalizeSetupCode('7KQ2-M9XD-4RTO')).toBe('7KQ2M9XD4RT0'); // O -> 0
    expect(normalizeSetupCode('ikl')).toBeNull();
    expect(normalizeSetupCode('7KQ2M9XD4RT')).toBeNull(); // too short
    expect(normalizeSetupCode('7KQ2M9XD4RTBX')).toBeNull(); // too long
    expect(normalizeSetupCode('7KQ2M9XD4RTU')).toBeNull(); // U is not Crockford
  });
  it('derives the same secrets as the firmware', () => {
    const s = derivePairingSecrets(V.setupCode, V.deviceId);
    expect(s.apPassword).toBe(V.secrets.apPassword);
    expect(s.pop).toBe(V.secrets.pop);
    expect(s.esptouchKey).toBe(V.secrets.esptouchKey);
    expect(s.esptouchKey).toHaveLength(16);
    expect(toHex(s.claimKey)).toBe(V.secrets.claimKeyHex);
  });
  it('secrets depend on both the code and the device', () => {
    const a = derivePairingSecrets(V.setupCode, V.deviceId);
    const b = derivePairingSecrets(V.setupCode, 'C6-00000000');
    const c = derivePairingSecrets('7KQ2M9XD4RTC', V.deviceId);
    expect(b.apPassword).not.toBe(a.apPassword);
    expect(c.apPassword).not.toBe(a.apPassword);
  });
  it('AP name', () => {
    expect(apSsidFor(V.deviceId)).toBe(V.apSsid);
  });
});

describe('EZ mode without a setup code', () => {
  it('derives the same session tag and claim key as the firmware', () => {
    expect(ezSessionId(V.ezSession.sessionHex, V.deviceId)).toBe(V.ezSession.sessionIdHex);
    expect(toHex(ezClaimKey(V.ezSession.sessionHex, V.deviceId))).toBe(V.ezSession.claimKeyHex);
    const proof = claimProof(ezClaimKey(V.ezSession.sessionHex, V.deviceId), V.deviceId, V.protocol.clientId, V.protocol.nonce, V.protocol.cnonce);
    expect(proof).toBe(V.ezSession.claimProof);
  });
  it('another session or device gives other values', () => {
    expect(ezSessionId('ffeeddccbbaa99887766554433221100', V.deviceId)).not.toBe(V.ezSession.sessionIdHex);
    expect(ezSessionId(V.ezSession.sessionHex, 'C6-00000001')).not.toBe(V.ezSession.sessionIdHex);
  });
});
