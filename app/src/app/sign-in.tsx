// The first screen: sign in to the account, or create one. Every phone of the same
// account shows the same devices and rooms.
import { MaterialCommunityIcons } from '@expo/vector-icons';
import { useState } from 'react';
import { useTranslation } from 'react-i18next';
import { KeyboardAvoidingView, Platform, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';

import { Button, Field, Notice, Screen, Segmented, Text } from '../components/ui';
import { signIn } from '../lib/cloud/account';
import { apiConfigured } from '../lib/cloud/config';
import { cloudErrorText, looksLikeEmail, PASSWORD_MIN } from '../lib/cloud/errors';
import { haptic } from '../lib/haptics';
import { useSession } from '../state/session';
import { radius, space, useTheme } from '../theme';

type Kind = 'login' | 'register';

export default function SignIn() {
  const { c } = useTheme();
  const { t } = useTranslation();
  const insets = useSafeAreaInsets();
  const ended = useSession((s) => s.ended);
  const [kind, setKind] = useState<Kind>('login');
  const [email, setEmail] = useState(useSession.getState().email);
  const [password, setPassword] = useState('');
  const [busy, setBusy] = useState(false);
  const [emailError, setEmailError] = useState<string | null>(null);
  const [passwordError, setPasswordError] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const isNew = kind === 'register';

  const submit = async () => {
    const badEmail = !looksLikeEmail(email);
    const badPassword = isNew ? password.length < PASSWORD_MIN : !password;
    setEmailError(badEmail ? t('account.badEmail') : null);
    setPasswordError(badPassword ? t(isNew ? 'account.shortPassword' : 'account.noPassword', { n: PASSWORD_MIN }) : null);
    setError(null);
    if (badEmail || badPassword || busy) return;
    setBusy(true);
    try {
      await signIn(kind, email, password);
      haptic.success();
    } catch (e) {
      haptic.error();
      setError(t(`cloud.errors.${cloudErrorText(e)}`));
      setBusy(false);
    }
  };

  return (
    <KeyboardAvoidingView style={{ flex: 1 }} behavior={Platform.OS === 'ios' ? 'padding' : undefined}>
      <Screen>
        <View style={{ paddingTop: insets.top + space.xxl, alignItems: 'center', gap: space.md }}>
          <View style={{ width: 84, height: 84, borderRadius: radius.xl, backgroundColor: c.accentSoft, alignItems: 'center', justifyContent: 'center' }}>
            <MaterialCommunityIcons name="blinds" size={44} color={c.accent} />
          </View>
          <Text variant="title" center>
            {t(isNew ? 'account.createTitle' : 'account.signInTitle')}
          </Text>
          <Text variant="body" color={c.textMuted} center style={{ maxWidth: 320 }}>
            {t('account.intro')}
          </Text>
        </View>
        <View style={{ marginTop: space.xl, gap: space.lg }}>
          <Segmented<Kind>
            value={kind}
            onChange={(k) => {
              setKind(k);
              setError(null);
              setPasswordError(null);
            }}
            options={[
              { value: 'login', label: t('account.signIn') },
              { value: 'register', label: t('account.create') },
            ]}
          />
          {!apiConfigured() ? <Notice tone="danger" icon="alert-circle-outline" text={t('account.noServer')} /> : null}
          {ended && !error ? <Notice tone="warning" text={t('account.ended')} /> : null}
          <Field
            label={t('account.email')}
            error={emailError}
            value={email}
            onChangeText={setEmail}
            autoCapitalize="none"
            autoCorrect={false}
            keyboardType="email-address"
            autoComplete="email"
            textContentType="username"
          />
          <Field
            label={t('account.password')}
            hint={isNew ? t('account.passwordHint', { n: PASSWORD_MIN }) : undefined}
            error={passwordError}
            value={password}
            onChangeText={setPassword}
            secure
            autoCapitalize="none"
            autoCorrect={false}
            autoComplete={isNew ? 'new-password' : 'current-password'}
            textContentType={isNew ? 'newPassword' : 'password'}
            returnKeyType="go"
            onSubmitEditing={() => void submit()}
          />
          {error ? <Notice tone="danger" icon="alert-circle-outline" text={error} /> : null}
          <Button title={t(isNew ? 'account.create' : 'account.signIn')} onPress={() => void submit()} loading={busy} disabled={!apiConfigured()} />
          <Notice icon="lock-closed-outline" text={t('account.privacy')} />
        </View>
      </Screen>
    </KeyboardAvoidingView>
  );
}
