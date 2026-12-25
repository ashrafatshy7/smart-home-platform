// What the connection indicator shows, from how the device is reached. Pure.
// `local` is the authenticated session on the home network, `remote` the user's
// Home Assistant (which reaches the device through the MQTT broker). Reachability
// is what the connections report, never the Wi-Fi name the phone is on.
export type Reach = {
  local: boolean; // authenticated local session online
  remote: boolean; // Home Assistant attached and reporting the device available
};

export type Link = 'local' | 'cloud' | 'offline' | 'pending';

// "Sync pending": controlled locally, but the cloud (MQTT broker) does not have
// the device's latest state yet (the device reports this itself).
export function linkOf(r: Reach, cloud: string | undefined): Link {
  if (r.local) return cloud === 'pending' ? 'pending' : 'local';
  if (r.remote) return 'cloud';
  return 'offline';
}
