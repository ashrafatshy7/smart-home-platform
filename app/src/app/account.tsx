// The signed-in account: connection to the server, password, signing out and
// deleting the account.
import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { Alert, View } from 'react-native';

import { Button, Field, Group, ListRow, Notice, Screen, Section } from '../components/ui';
import { cloud } from '../lib/cloud';
import { deleteAccount, signOut } from '../lib/cloud/account';
import { cloudErrorText, PASSWORD_MIN } from '../lib/cloud/errors';
import { haptic } from '../lib/haptics';
import { useSession } from '../state/session';
import { space } from '../theme';

type Message = { tone: 'default' | 'danger'; text: string } | null;

export default function Account() {
  const { t } = useTranslation();
  const { email, server } = useSession();
  const [password, setPassword] = useState('');
  const [next, setNext] = useState('');
  const [busy, setBusy] = useState<'password' | 'delete' | null>(null);
  const [message, setMessage] = useState<Message>(null);
  const [deleting, setDeleting] = useState(false);
  const [confirmation, setConfirmation] = useState('');
  const [deleteMessage, setDeleteMessage] = useState<Message>(null);

  const reason = (e: unknown): Message => {
    haptic.error();
    const why = cloudErrorText(e);
    return { tone: 'danger', text: t(why === 'wrong_credentials' ? 'account.wrongPassword' : `cloud.errors.${why}`) };
  };

  const change = async () => {
    if (next.length < PASSWORD_MIN) return setMessage({ tone: 'danger', text: t('account.shortPassword', { n: PASSWORD_MIN }) });
    setBusy('password');
    setMessage(null);
    try {
      await cloud.changePassword(password, next);
      setPassword('');
      setNext('');
      haptic.success();
      setMessage({ tone: 'default', text: t('account.changed') });
    } catch (e) {
      setMessage(reason(e));
    } finally {
      setBusy(null);
    }
  };

  const remove = async () => {
    setBusy('delete');
    setDeleteMessage(null);
    try {
      await deleteAccount(confirmation); // the sign-in screen follows
    } catch (e) {
      setDeleteMessage(reason(e));
      setBusy(null);
    }
  };

  const confirm = (title: string, body: string, ok: string, action: () => void) =>
    Alert.alert(title, body, [
      { text: t('common.cancel'), style: 'cancel' },
      { text: ok, style: 'destructive', onPress: action },
    ]);

  return (
    <Screen>
      <Section>
        <Group>
          <ListRow title={t('account.email')} value={email} />
          <ListRow
            title={t('account.server')}
            value={server === 'online' ? t('common.online') : server === 'connecting' ? t('common.connecting') : t('common.offline')}
          />
        </Group>
      </Section>
      <Section title={t('account.changePassword')}>
        <View style={{ gap: space.md }}>
          <Field label={t('account.currentPassword')} value={password} onChangeText={setPassword} secure autoCapitalize="none" autoCorrect={false} textContentType="password" />
          <Field
            label={t('account.newPassword')}
            hint={t('account.passwordHint', { n: PASSWORD_MIN })}
            value={next}
            onChangeText={setNext}
            secure
            autoCapitalize="none"
            autoCorrect={false}
            textContentType="newPassword"
          />
          {message ? <Notice tone={message.tone} text={message.text} /> : null}
          <Button title={t('account.changePassword')} kind="secondary" onPress={() => void change()} loading={busy === 'password'} disabled={!password || !next} />
        </View>
      </Section>
      <Section>
        <Button title={t('account.signOut')} kind="secondary" onPress={() => confirm(t('account.signOut'), t('account.signOutBody'), t('account.signOut'), () => void signOut())} />
        {deleting ? (
          <View style={{ gap: space.md, marginTop: space.md }}>
            <Notice tone="danger" icon="warning-outline" text={t('account.deleteBody')} />
            <Field label={t('account.currentPassword')} value={confirmation} onChangeText={setConfirmation} secure autoCapitalize="none" autoCorrect={false} textContentType="password" />
            {deleteMessage ? <Notice tone={deleteMessage.tone} text={deleteMessage.text} /> : null}
            <Button
              title={t('account.delete')}
              kind="danger"
              loading={busy === 'delete'}
              disabled={!confirmation}
              onPress={() => confirm(t('account.delete'), t('account.deleteBody'), t('account.delete'), () => void remove())}
            />
          </View>
        ) : (
          <Button title={t('account.delete')} kind="danger" onPress={() => setDeleting(true)} />
        )}
      </Section>
    </Screen>
  );
}
