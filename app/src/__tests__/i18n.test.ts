// Every text the screens ask for exists, in every language.
import ar from '../i18n/ar';
import en from '../i18n/en';
import he from '../i18n/he';
import type { CloudErrorText } from '../lib/cloud/errors';
import type { JoinFailure } from '../lib/cloud/join';

declare const __dirname: string;
const fs = jest.requireActual('fs');

// Keys that are put together at run time: complete, or this does not compile.
const composed: Record<CloudErrorText, string> & Record<JoinFailure, string> = { ...en.cloud.errors, ...en.cloud.join };

const src = `${__dirname}/..`;
const code = (fs.readdirSync(src, { recursive: true }) as string[])
  .filter((f) => /\.tsx?$/.test(f) && !/^(__tests__|i18n)/.test(f))
  .map((f) => fs.readFileSync(`${src}/${f}`, 'utf8'))
  .join('\n');
const has = (texts: object, key: string) => {
  const v = key.split('.').reduce<unknown>((o, k) => (o as Record<string, unknown> | undefined)?.[k], texts);
  return typeof v === 'string' || typeof (texts as any)[key.split('.')[0]]?.[`${key.split('.')[1]}_other`] === 'string';
};
const keys = [...new Set([...code.matchAll(/'([a-zA-Z]+(?:\.[a-zA-Z0-9_]+)+)'/g)].map((m) => m[1]).filter((k) => k.split('.')[0] in en))];

it.each([['en', en], ['he', he], ['ar', ar]])('%s', (_lang, texts) => {
  expect(keys.length).toBeGreaterThan(100);
  expect(Object.values(composed)).not.toContain('');
  expect(keys.filter((k) => !has(texts, k))).toEqual([]);
});

it.each([['en', en], ['he', he], ['ar', ar]])('%s: the app is for a home, not only for shutters', (_lang, texts) => {
  for (const text of [texts.home.noDevicesBody, texts.account.intro, texts.device.remoteBody, texts.device.lights, texts.added.light, texts.added.lightNames])
    expect(text).not.toMatch(/shutter|תריס|ستار|ستائر/i);
  expect(texts.added.light).toContain('{{n}}');
});
