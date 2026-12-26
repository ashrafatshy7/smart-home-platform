// What the connection indicator shows, from how the device is reached. Pure.
// Reachability is what the connections report, never the Wi-Fi name the phone is on.
export type Reach = {
  local: boolean; // authenticated local session online
  remote: boolean; // the server is connected and reports the device online
};

export type Link = 'local' | 'cloud' | 'offline' | 'pending';

// "Sync pending": controlled locally, but the server does not have the
// device's latest state yet (the device reports this itself).
export function linkOf(r: Reach, cloud: string | undefined): Link {
  if (r.local) return cloud === 'pending' ? 'pending' : 'local';
  if (r.remote) return 'cloud';
  return 'offline';
}
