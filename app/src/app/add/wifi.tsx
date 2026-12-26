// Wi-Fi Config: the network the device joins. The name is read from the
// phone's current Wi-Fi (location permission is required by the OS for that);
// the password is kept in memory for this setup only.
// As the first Add Device screen (`start`), it begins EZ mode, which needs no
// device ID or setup code; AP mode (with the setup code) is the backup.
import NetInfo, { type NetInfoWifiState } from '@react-native-community/netinfo';
import * as Location from 'expo-location';
import { router, useLocalSearchParams } from 'expo-router';
import { useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { View } from 'react-native';

import { Button, Field, Notice, Screen, Text } from '../../components/ui';
import { ezBlockedOnThisPhone } from '../../lib/provisioning/ez';
import { utf8Length } from '../../lib/text';
import { usePairing } from '../../state/pairing';
import { space, useTheme } from '../../theme';

export default function WifiConfig({ start = false }: { start?: boolean } = {}) {
  const { c } = useTheme();
  const { t } = useTranslation();
  const params = useLocalSearchParams<{ next?: 'ez' | 'ap' }>();
  const next = start ? 'ez' : params.next;
  const ezBlocked = start && ezBlockedOnThisPhone();
  const existing = usePairing((s) => s.network);
  const setNetwork = usePairing((s) => s.setNetwork);
  const [ssid, setSsid] = useState(existing?.ssid ?? '');
  const [bssid, setBssid] = useState<string | undefined>(existing?.bssid);
  const [password, setPassword] = useState(existing?.password ?? '');
  const [perm, setPerm] = useState<boolean | null>(null);
  const [onWifi, setOnWifi] = useState(true);
  const [band5, setBand5] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const readWifi = async () => {
    const state = await NetInfo.fetch('wifi');
    setOnWifi(state.type === 'wifi');
    if (state.type !== 'wifi') return;
    const d = (state as NetInfoWifiState).details;
    if (d.ssid && d.ssid !== '<unknown ssid>') {
      setSsid((cur) => cur || d.ssid!);
      setBssid(d.bssid ?? undefined);
    }
    setBand5(typeof d.frequency === 'number' && d.frequency > 4900);
  };

  useEffect(() => {
    void Location.getForegroundPermissionsAsync().then((p) => {
      setPerm(p.granted);
      void readWifi();
    });
  }, []);

  const askLocation = async () => {
    const p = await Location.requestForegroundPermissionsAsync();
    setPerm(p.granted);
    if (p.granted) await readWifi();
  };

  const save = (): boolean => {
    const s = ssid; // SSIDs may contain leading or trailing spaces: kept exactly as typed
    if (!s || utf8Length(s) > 32) return setError(t('wifi.ssidRequired')), false;
    if (password.length > 0 && (password.length < 8 || utf8Length(password) > 64)) return setError(t('wifi.passwordShort')), false;
    setError(null);
    setNetwork({ ssid: s, bssid, password });
    return true;
  };

  // AP mode needs the setup code first (unless it was typed already).
  const toAp = () => (usePairing.getState().info ? router.push('/add/ap') : router.push({ pathname: '/add/code', params: { next: 'ap' } }));

  const submit = () => {
    if (!save()) return;
    if (next === 'ap') toAp();
    else router.push('/add/ez');
  };

  return (
    <Screen footer={<Button title={t('common.next')} onPress={submit} disabled={!ssid} />}>
      <Text variant="title">{t('wifi.title')}</Text>
      <Text variant="body" color={c.textMuted} style={{ marginTop: space.xs }}>
        {start ? t('wifi.bodyEz') : t('wifi.body')}
      </Text>
      <View style={{ gap: space.md, marginTop: space.xl }}>
        {ezBlocked ? <Notice tone="warning" icon="warning-outline" text={t('wifi.ezBlocked')} /> : null}
        {!onWifi ? <Notice tone="warning" icon="wifi-outline" text={t('wifi.notWifi')} /> : null}
        {band5 ? <Notice tone="warning" icon="warning-outline" text={t('wifi.band5')} /> : null}
        {perm === false && !ssid ? (
          <View style={{ gap: space.sm }}>
            <Notice text={t('wifi.locationWhy')} icon="location-outline" />
            <Button title={t('wifi.allowLocation')} kind="secondary" icon="location-outline" onPress={() => void askLocation()} />
          </View>
        ) : null}
        <Field label={t('wifi.ssid')} value={ssid} onChangeText={(v) => { setSsid(v); setBssid(undefined); }} autoCapitalize="none" autoCorrect={false} />
        <Field label={t('wifi.password')} value={password} onChangeText={setPassword} secure autoCapitalize="none" autoCorrect={false} textContentType="password" error={error} hint={t('wifi.passwordNote')} />
      </View>
      {start ? (
        <View style={{ gap: space.xs, marginTop: space.lg }}>
          <Button title={t('wifi.useAp')} kind="ghost" icon="key-outline" onPress={() => save() && toAp()} disabled={!ssid} />
          <Button title={t('add.discover')} kind="ghost" icon="search-outline" onPress={() => router.push('/add/discover')} />
        </View>
      ) : null}
    </Screen>
  );
}
