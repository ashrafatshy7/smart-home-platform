import { MaterialCommunityIcons } from '@expo/vector-icons';
import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Switch, View } from 'react-native';

import { deviceManager } from '../lib/net/manager';
import type { LightState } from '../lib/protocol/types';
import { haptic } from '../lib/haptics';
import { radius, space, useTheme } from '../theme';
import { Card, Text } from './ui';

const REPORT_TIMEOUT_MS = 5000;

// The whole card is the switch. The switch moves at once; the bulb and the text show
// what the device reports.
export function LightCard({ deviceId, channel, online }: { deviceId: string; channel: LightState; online: boolean }) {
  const { c } = useTheme();
  const { t } = useTranslation();
  // What was asked for, until the device reports it.
  const [wanted, setWanted] = useState<boolean | null>(null);
  if (wanted === channel.on) setWanted(null);
  useEffect(() => {
    if (wanted === null) return;
    const timer = setTimeout(() => setWanted(null), REPORT_TIMEOUT_MS); // nothing came of it
    return () => clearTimeout(timer);
  }, [wanted]);
  const toggle = () => {
    if (!online) return haptic.warning();
    if (wanted !== null) return;
    setWanted(!channel.on);
    deviceManager.light(deviceId, channel.ch, !channel.on).catch(() => {
      haptic.error();
      setWanted(null);
    });
  };
  return (
    <Card
      onPress={toggle}
      accessibility={{ accessibilityRole: 'switch', accessibilityLabel: channel.name, accessibilityState: { checked: channel.on, disabled: !online, busy: wanted !== null } }}
      style={{ opacity: online ? 1 : 0.55 }}>
      <View style={{ flexDirection: 'row', alignItems: 'center', gap: space.md }}>
        <View style={{ width: 54, height: 54, borderRadius: radius.md, backgroundColor: channel.on ? c.accentSoft : c.surfaceAlt, alignItems: 'center', justifyContent: 'center' }}>
          <MaterialCommunityIcons name={channel.on ? 'lightbulb-on' : 'lightbulb-outline'} size={28} color={channel.on ? c.accent : c.textMuted} />
        </View>
        <View style={{ flex: 1, gap: 2 }}>
          <Text variant="bodyStrong" numberOfLines={1}>
            {channel.name}
          </Text>
          <Text variant="caption" color={online && channel.on ? c.accent : c.textMuted}>
            {!online ? t('common.offline') : channel.on ? t('device.on') : t('device.off')}
          </Text>
        </View>
        <View pointerEvents="none" aria-hidden>
          <Switch value={wanted ?? channel.on} trackColor={{ true: c.accent, false: c.surfaceAlt }} />
        </View>
      </View>
    </Card>
  );
}
