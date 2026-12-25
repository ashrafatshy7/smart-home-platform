// Keeps the layers apart (README.md, "How the code is organised").
import { readdirSync, readFileSync } from 'node:fs';
import { describe, expect, it } from 'vitest';

const files = readdirSync('src', { recursive: true, encoding: 'utf8' })
  .filter((f) => f.endsWith('.ts'))
  .map((f) => ({ path: f.replaceAll('\\', '/'), text: readFileSync(`src/${f}`, 'utf8') }));
const which = (path: RegExp, text: RegExp) => files.filter((f) => path.test(f.path) && text.test(f.text)).map((f) => f.path);

describe('layers', () => {
  it('SQL is only in repositories', () => {
    expect(which(/^(modules|routes|middleware|mqtt)\/(?!.*\.repository\.ts$)/, /\.query[(<]/)).toEqual([]);
  });
  it('Express is only in routes, controllers and middleware', () => {
    expect(which(/\.(service|repository|schema|gateway)\.ts$|^(mqtt|database|shared|config)\//, /from 'express'/)).toEqual([]);
  });
  it('controllers do not reach past their service', () => {
    expect(which(/\.controller\.ts$/, /\.repository\.js'|database\//)).toEqual([]);
  });
  it('a module has only files named after it', () => {
    expect(files.filter((f) => /^modules\//.test(f.path) && !/^modules\/(\w+)\/\1\.\w+\.ts$/.test(f.path)).map((f) => f.path)).toEqual([]);
  });
});
