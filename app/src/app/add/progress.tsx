// Pairing Progress: runs the selected flow, then adds the device to the account,
// and shows each stage as the device (or the phone's OS) confirms it. Nothing
// advances on a timer.
import { Ionicons } from '@expo/vector-icons';
import { router } from 'expo-router';
import { useEffect, useRef, useState } from 'react';
import { useTranslation } from 'react-i18next';
import { ActivityIndicator, View } from 'react-native';
import Animated, { FadeIn, ZoomIn } from 'react-native-reanimated';

import { joinErrorText } from '../../components/JoinAccount';
import { Button, Card, Notice, Screen, Text } from '../../components/ui';
import { phoneName } from '../../lib/cloud/account';
import { apSsidFor, derivePairingSecrets } from '../../lib/crypto/pairing';
import { randomHex } from '../../lib/crypto/random';
import { haptic } from '../../lib/haptics';
import { deviceManager } from '../../lib/net/manager';
import { kindsOf } from '../../lib/protocol/types';
import { realDeps } from '../../lib/provisioning/adapters';
import {
  AP_STAGES,
  CLAIM_STAGES,
  EZ_STAGES,
  FlowError,
  type FlowParams,
  type FlowResult,
  nextStep,
  runAp,
  runClaimOnly,
  runEz,
  type Stage,
  type StageEvent,
} from '../../lib/provisioning/flow';
import { cleanName, DEVICE_NAME_BYTES } from '../../lib/text';
import { usePairing } from '../../state/pairing';
import { getClientId, saveDeviceKey } from '../../state/secure';
import { defaultIcon, useApp } from '../../state/store';
import { radius, space, useTheme } from '../../theme';

type StageStatus = 'pending' | 'active' | 'done' | 'failed';

// One pairing at a time: starting a run cancels any run still in flight
// (retry, or the screen mounted twice), so two attempts never overlap.
let current: AbortController | null = null;

export default function Progress() {
  const { c } = useTheme();
  const { t } = useTranslation();
  const method = usePairing((s) => s.method);
  const info = usePairing((s) => s.info);
  const network = usePairing((s) => s.network);
  const host = usePairing((s) => s.host);
  const setMethod = usePairing((s) => s.setMethod);
  const fallbackPref = useApp((s) => s.settings.ezFallbackToAp);
  const stages: Stage[] = [...(method === 'ap' ? AP_STAGES : method === 'claim' ? CLAIM_STAGES : EZ_STAGES), 'account'];
  const [status, setStatus] = useState<Partial<Record<Stage, StageStatus>>>({});
  const [failure, setFailure] = useState<FlowError | null>(null);
  // Paired, but not in the account: only that last step is tried again.
  const [paired, setPaired] = useState<FlowResult | null>(null);
  const [joinError, setJoinError] = useState<string | null>(null);
  const [run, setRun] = useState(0);
  const [activeSince, setActiveSince] = useState<number>(Date.now());
  const [now, setNow] = useState(Date.now());
  const abort = useRef<AbortController | null>(null);

  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 1000);
    return () => clearInterval(timer);
  }, []);

  const emit = (e: StageEvent) => {
    setStatus((s) => ({ ...s, [e.stage]: e.status }));
    if (e.status === 'active') setActiveSince(Date.now());
    if (e.status === 'done') haptic.tap();
  };

  const finish = (result: FlowResult) => {
    usePairing.getState().finish(result);
    router.replace('/add/done');
  };

  const join = async (result: FlowResult, signal?: AbortSignal) => {
    setPaired(result);
    setJoinError(null);
    emit({ stage: 'account', status: 'active' });
    try {
      await deviceManager.join(result.info.deviceId);
      if (signal?.aborted) return;
      emit({ stage: 'account', status: 'done' });
      haptic.success();
      finish(result);
    } catch (e) {
      if (signal?.aborted) return;
      haptic.error();
      emit({ stage: 'account', status: 'failed' });
      setJoinError(t(joinErrorText(e)) + (__DEV__ ? ` (${String((e as Error)?.message ?? e)})` : ''));
    }
  };

  useEffect(() => {
    // EZ mode needs no device ID or setup code; AP mode and "already on my
    // Wi-Fi" use the typed ones.
    if (!method || (method !== 'ez' && !info) || (method !== 'claim' && !network)) {
      router.back();
      return;
    }
    current?.abort();
    const ac = new AbortController();
    current = ac;
    abort.current = ac;
    setFailure(null);
    setStatus({});
    const onStage = (e: StageEvent) => {
      if (!ac.signal.aborted) emit(e);
    };
    (async () => {
      const app = useApp.getState();
      const params: FlowParams = {
        deviceId: method === 'ez' ? null : info!.deviceId,
        secrets: method === 'ez' || !info ? null : derivePairingSecrets(info.setupCode, info.deviceId),
        apSsid: info ? apSsidFor(info.deviceId) : '',
        network: network ?? { ssid: '', password: '' },
        clientId: await getClientId(),
        clientName: phoneName(),
        sessionHex: randomHex(16),
      };
      const knownHost = info ? app.devices[info.deviceId]?.host : undefined;
      const hints = host ? [host] : knownHost ? [knownHost] : [];
      const result: FlowResult =
        method === 'ap'
          ? await runAp(params, realDeps, onStage, ac.signal)
          : method === 'claim'
            ? await runClaimOnly(params, realDeps, onStage, ac.signal, hints)
            : await runEz(params, realDeps, onStage, ac.signal);
      const deviceId = result.info.deviceId; // EZ mode: learned from the device itself
      await saveDeviceKey(deviceId, result.clientKey);
      const prev = useApp.getState().devices[deviceId];
      app.upsertDevice({
        deviceId,
        paired: true,
        account: prev?.account ?? false,
        name: cleanName(result.state?.name || result.info.name || deviceId, DEVICE_NAME_BYTES),
        type: result.info.deviceType,
        model: result.info.model,
        firmware: result.info.firmwareVersion,
        capabilities: result.info.capabilities,
        channels: result.info.channels,
        positionEstimated: result.info.positionEstimated,
        host: result.host,
        roomId: prev?.roomId ?? null,
        icon: prev?.icon ?? defaultIcon(kindsOf(result.info.capabilities, result.state?.channels)),
        favorite: prev?.favorite ?? true,
        addedAt: prev?.addedAt ?? Date.now(),
      });
      if (result.state) app.setLive(deviceId, result.state);
      await join(result, ac.signal);
    })()
      .catch((e) => {
        if (ac.signal.aborted) return;
        haptic.error();
        setFailure(e instanceof FlowError ? e : new FlowError('claim_failed', 'claim', String(e)));
      })
      .finally(() => {
        if (current === ac) current = null;
      });
    return () => {
      ac.abort();
    };
    // `run` restarts the flow (retry).
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [run]);

  const cancel = () => {
    abort.current?.abort();
    usePairing.getState().reset();
    router.dismissAll();
  };

  const step = failure ? nextStep(failure.code, method === 'ap' ? 'ap' : 'ez') : 'none';

  return (
    <Screen
      footer={
        joinError && paired ? (
          <>
            <Button title={t('common.retry')} icon="refresh" onPress={() => void join(paired)} />
            <Button title={t('cloud.skip')} kind="ghost" onPress={() => finish(paired)} />
          </>
        ) : failure ? (
          <>
            {step === 'fallbackToAp' && method === 'ez' ? (
              <Button
                title={t('progress.tryAp')}
                icon="swap-horizontal"
                kind={fallbackPref ? 'primary' : 'secondary'}
                onPress={() => {
                  // AP mode is protected by the setup code: ask for it first.
                  setMethod('ap');
                  router.replace(info ? '/add/ap' : { pathname: '/add/code', params: { next: 'ap' } });
                }}
              />
            ) : null}
            {step === 'retryPassword' ? (
              <Button title={t('progress.changePassword')} icon="key-outline" onPress={() => router.replace({ pathname: '/add/wifi', params: { next: method === 'ap' ? 'ap' : 'ez' } })} />
            ) : null}
            {step === 'checkCode' ? (
              <Button
                title={t('progress.rescan')}
                icon="keypad-outline"
                onPress={() => {
                  usePairing.setState({ info: null });
                  router.replace({ pathname: '/add/code', params: method === 'ap' ? { next: 'ap' } : {} });
                }}
              />
            ) : null}
            <Button
              title={step === 'repeatGesture' ? t('progress.repeatGesture') : t('common.retry')}
              kind={step === 'retry' || step === 'repeatGesture' || step === 'joinManually' ? 'primary' : 'secondary'}
              icon="refresh"
              onPress={() => setRun((r) => r + 1)}
            />
            <Button title={t('progress.cancel')} kind="ghost" onPress={cancel} />
          </>
        ) : (
          <Button title={t('progress.cancel')} kind="ghost" onPress={cancel} />
        )
      }>
      <Text variant="title">{failure || joinError ? t('progress.failed') : t('progress.title')}</Text>
      <Card style={{ marginTop: space.xl, gap: space.lg }}>
        {stages.map((s) => {
          const st: StageStatus = status[s] ?? 'pending';
          return (
            <View key={s} style={{ flexDirection: 'row', alignItems: 'center', gap: space.md }}>
              <View style={{ width: 28, height: 28, alignItems: 'center', justifyContent: 'center' }}>
                {st === 'active' ? (
                  <ActivityIndicator color={c.accent} />
                ) : st === 'done' ? (
                  <Animated.View entering={ZoomIn.springify()} style={{ width: 24, height: 24, borderRadius: 12, backgroundColor: c.success, alignItems: 'center', justifyContent: 'center' }}>
                    <Ionicons name="checkmark" size={16} color="#fff" />
                  </Animated.View>
                ) : st === 'failed' ? (
                  <Animated.View entering={ZoomIn.springify()} style={{ width: 24, height: 24, borderRadius: 12, backgroundColor: c.danger, alignItems: 'center', justifyContent: 'center' }}>
                    <Ionicons name="close" size={16} color="#fff" />
                  </Animated.View>
                ) : (
                  <View style={{ width: 20, height: 20, borderRadius: 10, borderWidth: 2, borderColor: c.border }} />
                )}
              </View>
              <Text variant={st === 'active' ? 'bodyStrong' : 'body'} color={st === 'pending' ? c.textFaint : c.text} style={{ flex: 1 }}>
                {t(`progress.stages.${s}`)}
              </Text>
              {st === 'active' ? (
                <Text variant="caption" color={c.textMuted}>
                  {Math.max(0, Math.floor((now - activeSince) / 1000))} s
                </Text>
              ) : null}
            </View>
          );
        })}
      </Card>
      {joinError ? (
        <Animated.View entering={FadeIn} style={{ marginTop: space.lg, gap: space.sm }}>
          <Notice tone="danger" icon="alert-circle-outline" text={joinError} />
          <Notice text={t('cloud.skipBody')} />
        </Animated.View>
      ) : null}
      {failure ? (
        <Animated.View entering={FadeIn} style={{ marginTop: space.lg, gap: space.sm }}>
          <Notice tone="danger" icon="alert-circle-outline" text={t(`progress.errors.${failure.code}`)} />
          {/* Debug builds: what exactly went wrong. */}
          {__DEV__ ? (
            <Text variant="caption" color={c.textFaint} selectable>
              {failure.message}
            </Text>
          ) : null}
          {step === 'fallbackToAp' && method === 'ez' ? <Notice text={t('progress.tryApBody')} /> : null}
          {step === 'joinManually' && info ? (
            <Card style={{ gap: space.sm }}>
              <Text variant="body">{t('progress.manualJoin')}</Text>
              <Text variant="caption" color={c.textMuted}>{t('progress.manualNetwork')}</Text>
              <Text variant="bodyStrong" selectable>{apSsidFor(info.deviceId)}</Text>
              <Text variant="caption" color={c.textMuted}>{t('progress.manualPassword')}</Text>
              <Text variant="bodyStrong" selectable style={{ fontVariant: ['tabular-nums'], letterSpacing: 1 }}>
                {derivePairingSecrets(info.setupCode, info.deviceId).apPassword}
              </Text>
            </Card>
          ) : null}
        </Animated.View>
      ) : null}
      <View style={{ height: space.lg, borderRadius: radius.md }} />
    </Screen>
  );
}
