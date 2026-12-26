// Room, icon and favorite of a device. The same on every phone of the account.
import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Pressable, View } from 'react-native';

import { haptic } from '../lib/haptics';
import { type Device, useApp } from '../state/store';
import { radius, space, useTheme } from '../theme';
import { RoomEditor } from './RoomEditor';
import { Group, IconPicker, Section, SwitchRow, Text } from './ui';

export type Place = Pick<Device, 'roomId' | 'icon' | 'favorite'>;

export function DevicePlace({ value, onChange }: { value: Place; onChange: (p: Place) => void }) {
  const { c } = useTheme();
  const { t } = useTranslation();
  const rooms = useApp((s) => s.rooms);
  const [roomOpen, setRoomOpen] = useState(false);
  return (
    <>
      <Section title={t('common.room')}>
        <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: space.sm }}>
          {[{ id: null as string | null, name: t('common.noRoom') }, ...rooms].map((r) => {
            const on = r.id === value.roomId;
            return (
              <Pressable
                key={r.id ?? 'none'}
                accessibilityRole="button"
                accessibilityState={{ selected: on }}
                onPress={() => {
                  haptic.tap();
                  onChange({ ...value, roomId: r.id });
                }}
                style={{ paddingHorizontal: 14, paddingVertical: 9, borderRadius: radius.pill, backgroundColor: on ? c.accent : c.surfaceAlt }}>
                <Text variant="caption" color={on ? c.onAccent : c.text}>
                  {r.name}
                </Text>
              </Pressable>
            );
          })}
          <Pressable accessibilityRole="button" onPress={() => setRoomOpen(true)} style={{ paddingHorizontal: 14, paddingVertical: 9, borderRadius: radius.pill, borderWidth: 1, borderColor: c.border }}>
            <Text variant="caption" color={c.accent}>
              {t('added.newRoom')}
            </Text>
          </Pressable>
        </View>
      </Section>
      <Section title={t('added.icon')}>
        <IconPicker value={value.icon} onChange={(icon) => onChange({ ...value, icon })} />
      </Section>
      <Section>
        <Group>
          <SwitchRow title={t('added.favorite')} value={value.favorite} onChange={(favorite) => onChange({ ...value, favorite })} />
        </Group>
      </Section>
      <RoomEditor room={null} visible={roomOpen} onClose={() => setRoomOpen(false)} onSaved={(roomId) => onChange({ ...value, roomId })} />
    </>
  );
}
