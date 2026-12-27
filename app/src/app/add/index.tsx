// Add Device, first screen: EZ mode is the default. The user types only the
// Wi-Fi name and password, then holds the pairing buttons of the device (usually two
// STOP buttons); the app finds the device and pairs with it by itself (no device ID, no
// setup code).
import { useLocalSearchParams } from 'expo-router';
import { useEffect } from 'react';

import { usePairing } from '../../state/pairing';
import WifiConfig from './wifi';

export default function AddDevice() {
  const params = useLocalSearchParams<{ fresh?: string }>();

  useEffect(() => {
    // A finished or abandoned session never leaks into a new one.
    const s = usePairing.getState();
    if (params.fresh || s.result) s.reset();
  }, [params.fresh]);

  // Leaving the add-device screens drops the Wi-Fi password from memory.
  useEffect(() => () => usePairing.setState({ network: null }), []);

  return <WifiConfig start />;
}
