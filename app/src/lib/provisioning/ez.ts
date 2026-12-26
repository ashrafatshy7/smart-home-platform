// Whether EZ mode can send from this phone. iOS only lets an app send the
// ESPTouch broadcast with Apple's multicast entitlement, which this build has
// only when app.json sets `multicast: true` for ./plugins/withSmarthome (after
// Apple approved it for the signing team).
import Constants from 'expo-constants';
import { Platform } from 'react-native';

export function ezBlockedOnThisPhone(): boolean {
  if (Platform.OS !== 'ios') return false;
  const plugins = (Constants.expoConfig?.plugins ?? []) as unknown[];
  for (const p of plugins) {
    if (Array.isArray(p) && typeof p[0] === 'string' && p[0].includes('withSmarthome')) {
      return (p[1] as { multicast?: boolean } | undefined)?.multicast !== true;
    }
  }
  return false;
}
