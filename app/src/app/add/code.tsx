// Setup code screen: only for AP mode (the backup when EZ mode cannot be used)
// and for a device that is already on this Wi-Fi. EZ mode needs no code.
import { MaterialCommunityIcons } from '@expo/vector-icons';
import { router, useLocalSearchParams } from 'expo-router';
import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { StyleSheet, View } from 'react-native';
import Animated, { FadeInDown } from 'react-native-reanimated';

import { Button, Card, Chevron, Field, Notice, Screen, Section, Text } from '../../components/ui';
import { DEVICE_ID_RE, formatSetupCode, normalizeSetupCode } from '../../lib/crypto/pairing';
import { haptic } from '../../lib/haptics';
import { usePairing } from '../../state/pairing';
import { useApp } from '../../state/store';
import { radius, space, useTheme } from '../../theme';

export default function SetupCode() {
  const { c } = useTheme();
  const { t } = useTranslation();
  // next=ap: coming from the Wi-Fi screen or an EZ failure, AP mode follows.
  const params = useLocalSearchParams<{ id?: string; host?: string; next?: string }>();
  const info = usePairing((s) => s.info);
  const setInfo = usePairing((s) => s.setInfo);
  const setMethod = usePairing((s) => s.setMethod);
  const known = useApp((s) => (info ? s.devices[info.deviceId]?.paired : false));
  const [deviceId, setDeviceId] = useState(params.id ?? '');
  const [code, setCode] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [chosen, setChosen] = useState(false);
  const apNext = params.next === 'ap';

  const goAp = () => {
    if (usePairing.getState().network) router.push('/add/ap');
    else router.push({ pathname: '/add/wifi', params: { next: 'ap' } });
  };

  const submit = () => {
    const id = deviceId.trim().toUpperCase();
    const norm = normalizeSetupCode(code);
    if (!DEVICE_ID_RE.test(id)) return setError(t('add.invalidId'));
    if (!norm) return setError(t('add.invalidCode'));
    setError(null);
    haptic.success();
    setInfo({ deviceId: id, setupCode: norm, type: 'dual_shutter' });
    setChosen(true);
    if (apNext) goAp();
  };

  if (chosen && info && !apNext) {
    const discoveredHost = params.host && params.id === info.deviceId ? params.host : null;
    const claim = () => {
      setMethod('claim', discoveredHost);
      router.push('/add/progress');
    };
    return (
      <Screen>
        <Animated.View entering={FadeInDown.springify()}>
          <Card style={{ flexDirection: 'row', alignItems: 'center', gap: space.md }}>
            <View style={[styles.badge, { backgroundColor: c.accentSoft }]}>
              <MaterialCommunityIcons name="blinds" size={26} color={c.accent} />
            </View>
            <View style={{ flex: 1 }}>
              <Text variant="bodyStrong">{t('add.found', { id: info.deviceId })}</Text>
              <Text variant="caption" color={c.textMuted}>
                {formatSetupCode(info.setupCode).replace(/[A-Z0-9]/g, '•')}
              </Text>
            </View>
            <Button title={t('common.edit')} kind="ghost" compact onPress={() => setChosen(false)} />
          </Card>
        </Animated.View>
        {known ? <View style={{ marginTop: space.md }}><Notice text={t('discovery.alreadyYours')} /></View> : null}
        <Section title={t('add.chooseMethod')}>
          {discoveredHost ? <MethodCard icon="lan-connect" title={t('add.onNetworkTitle')} body={t('add.onNetworkBody')} onPress={claim} highlight /> : null}
          <MethodCard icon="access-point-network" title={t('add.apTitle')} body={t('add.apBody')} onPress={goAp} highlight={!discoveredHost} />
          {!discoveredHost ? <MethodCard icon="lan-connect" title={t('add.onNetworkTitle')} body={t('add.onNetworkBody')} onPress={claim} /> : null}
        </Section>
      </Screen>
    );
  }

  return (
    <Screen>
      <Text variant="title">{t('add.codeTitle')}</Text>
      <Text variant="body" color={c.textMuted} style={{ marginTop: space.xs }}>
        {apNext ? t('add.codeBodyAp') : t('add.codeBody')}
      </Text>
      <View style={{ gap: space.md, marginTop: space.xl }}>
        <Field label={t('add.deviceId')} hint={t('add.deviceIdHint')} value={deviceId} onChangeText={setDeviceId} autoCapitalize="characters" autoCorrect={false} placeholder="C6-" />
        <Field label={t('add.setupCode')} hint={t('add.setupCodeHint')} value={code} onChangeText={setCode} autoCapitalize="characters" autoCorrect={false} secure />
        <Button title={t('common.next')} onPress={submit} />
      </View>
      {error ? <View style={{ marginTop: space.md }}><Notice tone="danger" icon="alert-circle-outline" text={error} /></View> : null}
    </Screen>
  );
}

function MethodCard({ icon, title, body, onPress, highlight }: { icon: React.ComponentProps<typeof MaterialCommunityIcons>['name']; title: string; body: string; onPress: () => void; highlight?: boolean }) {
  const { c } = useTheme();
  return (
    <Card onPress={onPress} style={highlight ? { borderColor: c.accent, borderWidth: 1.5 } : undefined}>
      <View style={{ flexDirection: 'row', alignItems: 'center', gap: space.md }}>
        <View style={[styles.badge, { backgroundColor: highlight ? c.accent : c.surfaceAlt }]}>
          <MaterialCommunityIcons name={icon} size={24} color={highlight ? c.onAccent : c.text} />
        </View>
        <View style={{ flex: 1, gap: 2 }}>
          <Text variant="bodyStrong">{title}</Text>
          <Text variant="caption" color={c.textMuted}>
            {body}
          </Text>
        </View>
        <Chevron />
      </View>
    </Card>
  );
}

const styles = StyleSheet.create({
  badge: { width: 48, height: 48, borderRadius: radius.md, alignItems: 'center', justifyContent: 'center' },
});
