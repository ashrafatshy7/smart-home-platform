// What a device controls: shutters and lights, mixed, in the order the device reports them.
import { router } from 'expo-router';

import type { ChannelState, kindsOf } from '../lib/protocol/types';
import { LightCard } from './light';
import { ShutterCard } from './shutter';

export function ChannelCard({ deviceId, channel, online, showPosition }: { deviceId: string; channel: ChannelState; online: boolean; showPosition: boolean }) {
  if (channel.cap === 'onoff') return <LightCard deviceId={deviceId} channel={channel} online={online} />;
  return <ShutterCard deviceId={deviceId} channel={channel} online={online} showPosition={showPosition} onPress={() => router.push(`/device/${deviceId}/shutter/${channel.ch}`)} />;
}

// Picks the wording for a list of channels.
export function byKind<T>(has: ReturnType<typeof kindsOf>, o: { shutters: T; lights: T; both: T }): T {
  return !has.lights ? o.shutters : has.shutters ? o.both : o.lights;
}
