// The boards: the ones on USB, and the configuration of each one in boards/<device ID>.json.
import { execFile } from 'node:child_process';
import { mkdir, readdir, readFile, rename, writeFile } from 'node:fs/promises';
import path from 'node:path';
import { promisify } from 'node:util';

const run = promisify(execFile);

const ID = /^C6-[0-9A-F]{8}$/;
export const isDeviceId = (id) => typeof id === 'string' && ID.test(id);

// The built-in USB of an ESP32 reports the MAC address of the chip as its serial number, and
// the device ID is its last four bytes. That tells the boards apart whatever port they get.
export function boardOfPort(port) {
  const { vid, serialNumber = '' } = port?.properties ?? {};
  if (port?.protocol !== 'serial' || vid?.toLowerCase() !== '0x303a' || !/^([0-9A-F]{2}:){5}[0-9A-F]{2}$/i.test(serialNumber)) return null;
  return { id: `C6-${serialNumber.split(':').slice(2).join('').toUpperCase()}`, port: port.address };
}

export async function connectedBoards() {
  const { stdout } = await run('arduino-cli', ['board', 'list', '--json'], { timeout: 20000 });
  return (JSON.parse(stdout).detected_ports ?? []).map((p) => boardOfPort(p.port)).filter(Boolean);
}

export class BoardStore {
  constructor(dir) {
    this.dir = dir;
    this.last = Promise.resolve();
  }

  file(id) {
    if (!isDeviceId(id)) throw new Error('מזהה בקר לא תקין');
    return path.join(this.dir, `${id}.json`);
  }

  async ids() {
    const names = await readdir(this.dir).catch(() => []);
    return names.map((n) => n.replace(/\.json$/, '')).filter(isDeviceId);
  }

  // { config, uploaded: { at, version, config } | null }, or null.
  async load(id) {
    try {
      return JSON.parse(await readFile(this.file(id), 'utf8'));
    } catch (e) {
      if (e.code === 'ENOENT') return null;
      throw e;
    }
  }

  // One after the other: the page saves while an upload ends.
  save(id, change) {
    const result = this.last.then(() => this.write(id, change));
    this.last = result.catch(() => {});
    return result;
  }

  async write(id, change) {
    const file = this.file(id);
    const next = { config: null, uploaded: null, ...(await this.load(id)), ...change };
    await mkdir(this.dir, { recursive: true });
    // Never half a file, whatever happens in between.
    await writeFile(`${file}.tmp`, `${JSON.stringify(next, null, 2)}\n`);
    await rename(`${file}.tmp`, file);
    return next;
  }
}
