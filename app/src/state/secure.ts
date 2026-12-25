// Secrets live only in the OS key store (iOS Keychain / Android Keystore):
//  * this app's client ID (not secret, but stable per install)
//  * one key per device, given by the device when it was paired
//  * the account's tokens
// The Wi-Fi password and the setup code are never stored (memory only, pairing store).
import * as SecureStore from 'expo-secure-store';

import type { Session, SessionStore } from '../lib/cloud/client';
import { fromHex, toHex } from '../lib/crypto/hmac';
import { randomHex } from '../lib/crypto/random';

const OPTS: SecureStore.SecureStoreOptions = { keychainAccessible: SecureStore.AFTER_FIRST_UNLOCK_THIS_DEVICE_ONLY };
const CLIENT_ID = 'client_id';
const keyName = (deviceId: string) => `devkey_${deviceId.replace(/[^A-Za-z0-9._-]/g, '_')}`;

let clientIdCache: string | null = null;

export async function getClientId(): Promise<string> {
  if (clientIdCache) return clientIdCache;
  let id = await SecureStore.getItemAsync(CLIENT_ID, OPTS);
  if (!id || !/^[0-9a-f]{32}$/.test(id)) {
    id = randomHex(16);
    await SecureStore.setItemAsync(CLIENT_ID, id, OPTS);
  }
  clientIdCache = id;
  return id;
}

export async function saveDeviceKey(deviceId: string, key: Uint8Array): Promise<void> {
  await SecureStore.setItemAsync(keyName(deviceId), toHex(key), OPTS);
}

export async function loadDeviceKey(deviceId: string): Promise<Uint8Array | null> {
  const hex = await SecureStore.getItemAsync(keyName(deviceId), OPTS);
  if (!hex || !/^[0-9a-f]{64}$/.test(hex)) return null;
  return fromHex(hex);
}

export async function deleteDeviceKey(deviceId: string): Promise<void> {
  await SecureStore.deleteItemAsync(keyName(deviceId), OPTS);
}

// The signed-in account: e-mail and tokens, never the password.
const SESSION = 'cloud_session';

export const sessionStore: SessionStore = {
  async load() {
    try {
      const s = JSON.parse((await SecureStore.getItemAsync(SESSION, OPTS)) ?? 'null') as Session | null;
      return s && typeof s.accessToken === 'string' && typeof s.refreshToken === 'string' ? s : null;
    } catch {
      return null; // unreadable (for example after a restore to a new phone): sign in again
    }
  },
  save: (s) => SecureStore.setItemAsync(SESSION, JSON.stringify(s), OPTS),
  clear: () => SecureStore.deleteItemAsync(SESSION, OPTS),
};

// The Home Assistant token that earlier versions of the app could keep.
export async function deleteOldSecrets(): Promise<void> {
  await SecureStore.deleteItemAsync('ha_token', OPTS);
}
