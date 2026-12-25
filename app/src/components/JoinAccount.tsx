// For a device that works with this phone at home but is not in the account yet
// (added before there were accounts, or while there was no internet).
import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { View } from 'react-native';

import { JoinError } from '../lib/cloud/join';
import { haptic } from '../lib/haptics';
import { deviceManager } from '../lib/net/manager';
import type { Device } from '../state/store';
import { space, useTheme } from '../theme';
import { Button, Card, Notice, Text } from './ui';

export const joinErrorText = (e: unknown) => `cloud.join.${e instanceof JoinError ? e.code : 'failed'}` as const;

export function JoinAccount({ device }: { device: Device }) {
  const { c } = useTheme();
  const { t } = useTranslation();
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const join = async () => {
    setBusy(true);
    setError(null);
    try {
      await deviceManager.join(device.deviceId); // the card goes away
      haptic.success();
    } catch (e) {
      haptic.error();
      setError(t(joinErrorText(e)));
    } finally {
      setBusy(false);
    }
  };
  return (
    <Card style={{ gap: space.md }}>
      <View style={{ gap: 2 }}>
        <Text variant="bodyStrong">{t('cloud.notInAccount', { name: device.name })}</Text>
        <Text variant="caption" color={c.textMuted}>
          {t('cloud.notInAccountBody')}
        </Text>
      </View>
      {error ? <Notice tone="danger" icon="alert-circle-outline" text={error} /> : null}
      <Button title={t('cloud.addToAccount')} icon="cloud-upload-outline" compact onPress={() => void join()} loading={busy} />
    </Card>
  );
}
