import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { KeyboardAvoidingView, Modal, Pressable, View } from 'react-native';

import { saveRoom } from '../lib/cloud/account';
import { cloudErrorText } from '../lib/cloud/errors';
import { haptic } from '../lib/haptics';
import type { DeviceIcon, Room } from '../state/store';
import { radius, space, useTheme } from '../theme';
import { Button, Field, IconPicker, Notice, Text } from './ui';

export function RoomEditor({ room, visible, onClose, onSaved }: { room: Room | null; visible: boolean; onClose: () => void; onSaved?: (id: string) => void }) {
  const { c } = useTheme();
  const { t } = useTranslation();
  const [name, setName] = useState(room?.name ?? '');
  const [icon, setIcon] = useState<DeviceIcon>(room?.icon ?? 'home');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const save = async () => {
    const n = name.trim().slice(0, 40);
    if (!n || busy) return;
    setBusy(true);
    setError(null);
    try {
      const id = await saveRoom(room?.id ?? null, n, icon);
      if (!room) onSaved?.(id);
      onClose();
    } catch (e) {
      haptic.error();
      setError(t(`cloud.errors.${cloudErrorText(e)}`));
    } finally {
      setBusy(false);
    }
  };
  return (
    <Modal visible={visible} transparent animationType="fade" onRequestClose={onClose} onShow={() => { setName(room?.name ?? ''); setIcon(room?.icon ?? 'home'); setError(null); }}>
      <KeyboardAvoidingView behavior="padding" style={{ flex: 1, backgroundColor: c.overlay }}>
        <Pressable style={{ flex: 1, justifyContent: 'center', padding: space.xl }} onPress={onClose}>
          <Pressable style={{ backgroundColor: c.surface, borderRadius: radius.xl, padding: space.xl, gap: space.lg }} onPress={() => undefined}>
            <Text variant="heading">{room ? t('rooms.rename') : t('rooms.newRoom')}</Text>
            <Field label={t('common.name')} value={name} onChangeText={setName} autoFocus maxLength={40} returnKeyType="done" onSubmitEditing={() => void save()} />
            <IconPicker value={icon} onChange={setIcon} />
            {error ? <Notice tone="danger" icon="alert-circle-outline" text={error} /> : null}
            <View style={{ flexDirection: 'row', gap: space.sm }}>
              <Button title={t('common.cancel')} kind="secondary" onPress={onClose} style={{ flex: 1 }} />
              <Button title={t('common.save')} onPress={() => void save()} loading={busy} disabled={!name.trim()} style={{ flex: 1 }} />
            </View>
          </Pressable>
        </Pressable>
      </KeyboardAvoidingView>
    </Modal>
  );
}
