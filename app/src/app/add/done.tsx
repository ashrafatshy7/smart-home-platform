// Device Added: name, room, icon, names of the shutters and lights, and favorite. Names are sent to
// the device too, so its web page and the other phones show them.
import { Ionicons } from '@expo/vector-icons';
import { router } from 'expo-router';
import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { View } from 'react-native';
import Animated, { ZoomIn } from 'react-native-reanimated';

import { byKind } from '../../components/channel';
import { DevicePlace, type Place } from '../../components/DevicePlace';
import { Button, Field, Notice, Screen, Section, Text } from '../../components/ui';
import { saveDevice } from '../../lib/cloud/account';
import { haptic } from '../../lib/haptics';
import { deviceManager } from '../../lib/net/manager';
import { kindsOf } from '../../lib/protocol/types';
import { renameRequests } from '../../lib/settings';
import { CHANNEL_NAME_BYTES, cleanName, DEVICE_NAME_BYTES } from '../../lib/text';
import { usePairing } from '../../state/pairing';
import { useApp } from '../../state/store';
import { space, useTheme } from '../../theme';

export default function DeviceAdded() {
  const { c } = useTheme();
  const { t } = useTranslation();
  const result = usePairing((s) => s.result);
  const id = result?.info.deviceId ?? '';
  const device = useApp((s) => s.devices[id]);
  const channels = result?.state?.channels ?? [];
  const [name, setName] = useState(device?.name ?? '');
  const [place, setPlace] = useState<Place>({ roomId: device?.roomId ?? null, icon: device?.icon ?? 'blinds', favorite: device?.favorite ?? true });
  const [names, setNames] = useState<string[]>(channels.map((ch) => ch.name));
  const [saving, setSaving] = useState(false);
  const [warn, setWarn] = useState<string | null>(null);

  if (!result || !device) return null;

  const finish = async () => {
    setSaving(true);
    const devName = cleanName(name, DEVICE_NAME_BYTES) || device.name;
    const chans = channels
      .map((ch, i) => ({ ch: ch.ch, name: cleanName(names[i] ?? '', CHANNEL_NAME_BYTES) }))
      .filter((x, i) => x.name && x.name !== channels[i].name);
    // A second press after a failure finishes anyway.
    if (!warn) {
      try {
        await saveDevice(id, { name: devName, ...place });
        const renames = renameRequests(devName === result.state?.name ? undefined : devName, chans);
        if (renames.length > 0 && !(await deviceManager.waitOnline(id, 10000))) throw new Error('offline');
        for (const r of renames) await deviceManager.request(id, 'rename', r);
      } catch {
        setSaving(false);
        setWarn(t('added.notSaved'));
        haptic.warning();
        return;
      }
    }
    haptic.success();
    usePairing.getState().reset();
    router.dismissAll();
    router.push(`/device/${id}`);
  };

  return (
    <Screen footer={<Button title={t('added.finish')} onPress={() => void finish()} loading={saving} />}>
      <View style={{ alignItems: 'center', gap: space.md, marginTop: space.md }}>
        <Animated.View entering={ZoomIn.springify().damping(12)} style={{ width: 84, height: 84, borderRadius: 42, backgroundColor: c.success, alignItems: 'center', justifyContent: 'center' }}>
          <Ionicons name="checkmark" size={46} color="#fff" />
        </Animated.View>
        <Text variant="title" center>
          {t('added.title')}
        </Text>
        <Text variant="body" color={c.textMuted} center>
          {t('added.body')}
        </Text>
      </View>
      <Section>
        <Field label={t('added.deviceName')} value={name} onChangeText={setName} />
      </Section>
      {channels.length > 0 ? (
        <Section title={byKind(kindsOf([], channels), { shutters: t('added.shutterNames'), lights: t('added.lightNames'), both: t('added.channelNames') })}>
          {channels.map((ch, i) => (
            <Field
              key={ch.ch}
              label={t(ch.cap === 'onoff' ? 'added.light' : 'added.shutter', { n: ch.ch })}
              value={names[i] ?? ''}
              onChangeText={(v) => setNames((prev) => prev.map((p, k) => (k === i ? v : p)))}
            />
          ))}
        </Section>
      ) : null}
      <DevicePlace value={place} onChange={setPlace} />
      {warn ? <View style={{ marginTop: space.md }}><Notice tone="warning" text={warn} /></View> : null}
    </Screen>
  );
}
