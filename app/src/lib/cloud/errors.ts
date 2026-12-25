// Which text (i18n `cloud.errors.*`) explains why the server said no.
import { CloudError } from './client';

const KNOWN = ['email_taken', 'wrong_credentials', 'too_many_requests', 'device_offline', 'too_many_rooms'] as const;
export type CloudErrorText = (typeof KNOWN)[number] | 'network' | 'failed';

export function cloudErrorText(e: unknown): CloudErrorText {
  const code = e instanceof CloudError ? e.code : '';
  if (code === 'network' || code === 'timeout') return 'network';
  return KNOWN.find((k) => k === code) ?? 'failed';
}

export const PASSWORD_MIN = 10; // as on the server
export const looksLikeEmail = (s: string) => /^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(s.trim());
