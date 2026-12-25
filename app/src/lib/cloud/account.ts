// Signing in and out, and changes that belong to the account rather than to one
// phone. Changes go to the server first: what the screen shows is what is saved.
import { Platform } from 'react-native';

import { deviceManager } from '../net/manager';
import { CLIENT_NAME_BYTES, cleanName } from '../text';
import { deleteDeviceKey } from '../../state/secure';
import { useSession } from '../../state/session';
import { type Device, type DeviceIcon, useApp } from '../../state/store';
import { roomFrom } from '../../state/sync';
import { cloud, whenSignedOut } from './index';

export const phoneName = () => cleanName(useApp.getState().settings.clientName || (Platform.OS === 'ios' ? 'iPhone' : 'Android'), CLIENT_NAME_BYTES);

// At start-up. Needs no internet: at home the shutters also work without it.
export async function restoreSession() {
  whenSignedOut(() => {
    deviceManager.stop();
    useSession.setState({ status: 'out', ended: true });
  });
  const s = await cloud.restore();
  if (s) await enter(s.email);
  else useSession.setState({ status: 'out' });
}

export async function signIn(kind: 'login' | 'register', email: string, password: string) {
  await cloud[kind](email, password, phoneName());
  await enter(email.trim().toLowerCase());
}

async function enter(email: string) {
  // Another account's devices do not stay on this phone.
  const { owner } = useApp.getState();
  if (owner && owner !== email) await clearPhone();
  useApp.getState().setOwner(email);
  useSession.setState({ status: 'in', email, ended: false });
  deviceManager.start();
}

// The devices stay on this phone for when the same account signs in again.
export async function signOut() {
  deviceManager.stop();
  useSession.setState({ status: 'out', ended: false });
  await cloud.logout();
}

export async function deleteAccount(password: string) {
  await cloud.deleteAccount(password);
  await deviceManager.unpairAll();
  deviceManager.stop();
  await clearPhone();
  useSession.setState({ status: 'out', ended: false });
}

async function clearPhone() {
  for (const id of Object.keys(useApp.getState().devices)) await deleteDeviceKey(id);
  useApp.getState().clearHome();
}

// The device's name also has to be told to the device itself (op `rename`, at home).
export async function saveDevice(id: string, patch: Partial<Pick<Device, 'name' | 'roomId' | 'icon' | 'favorite'>>) {
  if (useApp.getState().devices[id]?.account) await cloud.updateDevice(id, patch);
  useApp.getState().updateDevice(id, patch);
}

// room: null = a new one. Resolves with its ID.
export async function saveRoom(room: string | null, name: string, icon: DeviceIcon): Promise<string> {
  if (room) await cloud.updateRoom(room, { name, icon });
  const saved = room ? { id: room, name, icon } : roomFrom(await cloud.createRoom(name, icon));
  useApp.getState().putRoom(saved);
  return saved.id;
}

export async function removeRoom(id: string) {
  await cloud.removeRoom(id);
  useApp.getState().removeRoom(id);
}
