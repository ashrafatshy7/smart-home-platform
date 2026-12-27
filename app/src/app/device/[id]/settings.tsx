// Device Settings: room and icon (from anywhere), and at home names, travel times, calibration, status light, paired
// phones, pairing window, Wi-Fi change, restart and removal. Values come from
// the device (get_settings) and are validated by it again on save.
import { router, useLocalSearchParams } from 'expo-router';
import { useCallback, useEffect, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Alert, View } from 'react-native';

import { DevicePlace, type Place } from '../../../components/DevicePlace';
import { Button, Field, Group, ListRow, Notice, Screen, Section, Segmented, Text } from '../../../components/ui';
import { saveDevice } from '../../../lib/cloud/account';
import { cloudErrorText } from '../../../lib/cloud/errors';
import { haptic } from '../../../lib/haptics';
import { deviceManager } from '../../../lib/net/manager';
import { RequestError } from '../../../lib/protocol/connection';
import { changedNames, type ChannelEdit, type DeviceSettingsData, editsFrom, inOrder, renameRequests, settingsPatches, type ShutterEdit } from '../../../lib/settings';
import { cleanName, DEVICE_NAME_BYTES } from '../../../lib/text';
import { useApp } from '../../../state/store';
import { space, useTheme } from '../../../theme';

type ClientInfo = { clientId: string; name: string; self: boolean };

const LED_LEVELS = { off: 0, low: 40, mid: 120, high: 255 } as const;
type LedLevel = keyof typeof LED_LEVELS;
function nearestLevel(b: number): LedLevel {
  let best: LedLevel = 'mid';
  for (const k of Object.keys(LED_LEVELS) as LedLevel[]) if (Math.abs(LED_LEVELS[k] - b) < Math.abs(LED_LEVELS[best] - b)) best = k;
  return best;
}

export default function DeviceSettings() {
  const { c } = useTheme();
  const { t } = useTranslation();
  const { id } = useLocalSearchParams<{ id: string }>();
  const device = useApp((s) => s.devices[id]);
  const remote = useApp((s) => s.via[id] === 'remote');
  // Settings are read and written over the local session only.
  const online = useApp((s) => s.status[id] === 'online') && !remote;
  const [data, setData] = useState<DeviceSettingsData | null>(null);
  const [name, setName] = useState('');
  const [edits, setEdits] = useState<ChannelEdit[]>([]);
  // In the order the device reports, which can arrive after the settings.
  const reported = useApp((s) => s.live[id]?.channels);
  const channels = inOrder(edits, reported ?? []);
  const shutters = channels.filter((e): e is ShutterEdit => e.cap === 'cover');
  const [led, setLed] = useState<LedLevel>('mid');
  const [clients, setClients] = useState<ClientInfo[]>([]);
  const [saving, setSaving] = useState(false);
  const [message, setMessage] = useState<{ tone: 'default' | 'danger'; text: string } | null>(null);

  const load = useCallback(async () => {
    try {
      const r = await deviceManager.request(id, 'get_settings');
      const s = r.settings as DeviceSettingsData;
      setData(s);
      setName(s.device?.name ?? '');
      setEdits(editsFrom(s));
      setLed(nearestLevel(s.led?.brightness ?? 120));
      const cl = await deviceManager.request(id, 'clients');
      setClients((cl.clients as ClientInfo[]) ?? []);
    } catch {
      // offline: the screen shows the notice and retries when the device is back
    }
  }, [id]);

  useEffect(() => {
    if (online) void load();
  }, [online, load]);

  if (!device) return null;

  const fail = (e: unknown) => {
    haptic.error();
    const detail = e instanceof RequestError ? e.detail || e.code : String(e);
    setMessage({ tone: 'danger', text: t('deviceSettings.rejected', { detail }) });
  };

  const save = async () => {
    if (!data) return;
    setSaving(true);
    setMessage(null);
    try {
      const devName = cleanName(name, DEVICE_NAME_BYTES);
      const brightness = led === nearestLevel(data.led?.brightness ?? 120) ? undefined : LED_LEVELS[led];
      for (const r of renameRequests(devName === data.device?.name ? undefined : devName, changedNames(data, edits))) await deviceManager.request(id, 'rename', r);
      for (const patch of settingsPatches(data, brightness, edits)) await deviceManager.request(id, 'set_settings', { patch });
      deviceManager.renamed(id, devName);
      haptic.success();
      setMessage({ tone: 'default', text: t('common.saved') });
      await load();
    } catch (e) {
      fail(e);
      // A part may have been saved. The next save compares with what the device has now.
      await deviceManager.request(id, 'get_settings').then((r) => setData(r.settings as DeviceSettingsData), () => undefined);
    } finally {
      setSaving(false);
    }
  };

  const savePlace = (place: Place) => {
    setMessage(null);
    saveDevice(id, place).catch((e) => {
      haptic.error();
      setMessage({ tone: 'danger', text: t(`cloud.errors.${cloudErrorText(e)}`) });
    });
  };

  const remove = async () => {
    try {
      await deviceManager.forget(id);
      router.dismissAll();
    } catch (e) {
      haptic.error();
      Alert.alert(t('deviceSettings.remove'), t(`cloud.errors.${cloudErrorText(e)}`));
    }
  };

  const confirm = (title: string, body: string, action: () => void, destructive = true) =>
    Alert.alert(title, body, [
      { text: t('common.cancel'), style: 'cancel' },
      { text: t('common.ok'), style: destructive ? 'destructive' : 'default', onPress: action },
    ]);

  const removeClient = async (cl: ClientInfo) => {
    try {
      await deviceManager.request(id, 'client_remove', { clientId: cl.clientId });
      setClients((prev) => prev.filter((x) => x.clientId !== cl.clientId));
      haptic.success();
    } catch (e) {
      fail(e);
    }
  };

  const label = (e: ChannelEdit) => t(e.cap === 'onoff' ? 'added.light' : 'added.shutter', { n: e.ch });
  const edit = (e: ChannelEdit, change: Partial<Omit<ShutterEdit, 'cap' | 'ch'>>) => setEdits((p) => p.map((x) => (x.ch === e.ch && x.cap === e.cap ? { ...x, ...change } : x)));

  return (
    <Screen footer={online && data ? <Button title={t('common.save')} onPress={() => void save()} loading={saving} /> : undefined}>
      {!online ? <Notice text={!device.paired ? t('deviceSettings.notPaired') : remote ? t('deviceSettings.remoteOnly') : t('device.offlineBody')} /> : null}
      {message ? <Notice tone={message.tone} text={message.text} /> : null}

      <DevicePlace value={{ roomId: device.roomId, icon: device.icon, favorite: device.favorite }} onChange={savePlace} />

      {online && data ? (
        <>
          <Section title={t('deviceSettings.general')}>
            <Field label={t('added.deviceName')} value={name} onChangeText={setName} />
            {channels.map((e) => (
              <Field key={e.ch} label={label(e)} value={e.name} onChangeText={(name) => edit(e, { name })} />
            ))}
          </Section>

          {shutters.length > 0 ? (
            <Section title={t('deviceSettings.travel')}>
              {shutters.map((s) => (
                <View key={s.ch} style={{ gap: space.xs }}>
                  <Text variant="caption" color={c.textMuted}>
                    {s.name || label(s)}
                  </Text>
                  <View style={{ flexDirection: 'row', gap: space.md }}>
                    <View style={{ flex: 1 }}>
                      <Field label={t('deviceSettings.travelUp')} value={s.up} keyboardType="decimal-pad" onChangeText={(up) => edit(s, { up })} />
                    </View>
                    <View style={{ flex: 1 }}>
                      <Field label={t('deviceSettings.travelDown')} value={s.down} keyboardType="decimal-pad" onChangeText={(down) => edit(s, { down })} />
                    </View>
                  </View>
                </View>
              ))}
              <Text variant="caption" color={c.textFaint}>
                {t('deviceSettings.travelHint')}
              </Text>
            </Section>
          ) : null}

          <Section title={t('deviceSettings.led')}>
            <Segmented<LedLevel>
              value={led}
              onChange={setLed}
              options={[
                { value: 'off', label: '0' },
                { value: 'low', label: '•' },
                { value: 'mid', label: '••' },
                { value: 'high', label: '•••' },
              ]}
            />
          </Section>

          {shutters.length > 0 ? (
            <Section title={t('deviceSettings.calibrate')}>
              <Group>
                {shutters.flatMap((s) => [
                  <ListRow
                    key={`o${s.ch}`}
                    title={`${s.name || label(s)}: ${t('deviceSettings.calibrateOpen')}`}
                    onPress={() => deviceManager.request(id, 'calibrate', { ch: s.ch, position: 100 }).then(() => haptic.success(), fail)}
                  />,
                  <ListRow
                    key={`c${s.ch}`}
                    title={`${s.name || label(s)}: ${t('deviceSettings.calibrateClosed')}`}
                    onPress={() => deviceManager.request(id, 'calibrate', { ch: s.ch, position: 0 }).then(() => haptic.success(), fail)}
                  />,
                ])}
              </Group>
              <Text variant="caption" color={c.textFaint}>
                {t('deviceSettings.calibrateHint')}
              </Text>
            </Section>
          ) : null}

          <Section title={t('deviceSettings.apps')}>
            <Group>
              {clients.map((cl) => (
                <ListRow
                  key={cl.clientId}
                  title={cl.name || cl.clientId.slice(0, 8)}
                  subtitle={cl.self ? t('deviceSettings.thisPhone') : undefined}
                  right={cl.self ? undefined : <Button title={t('deviceSettings.removeApp')} kind="danger" compact onPress={() => confirm(t('deviceSettings.removeApp'), cl.name, () => void removeClient(cl))} />}
                />
              ))}
              <ListRow
                title={t('deviceSettings.allowAnother')}
                onPress={() =>
                  deviceManager.request(id, 'pairing_open').then((r) => {
                    haptic.success();
                    setMessage({ tone: 'default', text: t('deviceSettings.allowAnotherBody', { s: Number(r.pairingWindowS ?? 0) }) });
                  }, fail)
                }
              />
            </Group>
          </Section>
        </>
      ) : null}

      {online ? (
        <Section title={t('deviceSettings.wifi')}>
          <Group>
            <ListRow
              title={t('deviceSettings.changeWifi')}
              subtitle={t('deviceSettings.changeWifiBody')}
              onPress={() =>
                confirm(t('deviceSettings.changeWifi'), t('deviceSettings.changeWifiBody'), () =>
                  deviceManager.request(id, 'provision', { mode: 'softap' }).then(() => {
                    haptic.success();
                    // The device is in AP mode now; AP mode is protected by its setup code.
                    router.push({ pathname: '/add/code', params: { id, next: 'ap' } });
                  }, fail),
                )
              }
            />
            <ListRow
              title={t('deviceSettings.restart')}
              onPress={() => confirm(t('deviceSettings.restart'), device.name, () => deviceManager.request(id, 'restart').then(() => haptic.success(), fail))}
            />
          </Group>
        </Section>
      ) : null}

      <Section>
        <Group>
          <ListRow
            danger
            title={t('deviceSettings.remove')}
            onPress={() =>
              confirm(t('deviceSettings.remove'), t(device.account ? 'deviceSettings.removeConfirm' : 'deviceSettings.removeLocalConfirm', { name: device.name }), () => void remove())
            }
          />
        </Group>
      </Section>
    </Screen>
  );
}
