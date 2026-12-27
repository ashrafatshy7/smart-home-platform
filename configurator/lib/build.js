// Makes the sketch of one board, compiles it and uploads it over USB, with arduino-cli.
import { spawn } from 'node:child_process';
import { EventEmitter } from 'node:events';
import { cp, mkdir, readFile, rm, writeFile } from 'node:fs/promises';
import path from 'node:path';

import { makeFeatures, makeSketch, parts } from '../public/model.js';
import { connectedBoards } from './boards.js';

// As in esp32c6/smart_home_controller/README.md.
export const FQBN = 'esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=custom';
export const SKETCH = 'smart_home_controller';

// Source files of the parts this board does not have. Their headers stay (they are empty
// then), the shared code includes them.
function leftOut(relative, p) {
  if (!relative.endsWith('.cpp')) return false;
  const dir = relative.split(path.sep).slice(0, 2).join('/');
  return (dir === 'src/shutter' && !p.shutters) || (dir === 'src/rf' && !p.remotes) || (dir === 'src/light' && !p.lights);
}

// The project's sketch is only read. Returns the folder of the copy.
export async function prepareSketch(source, target, config) {
  const p = parts(config);
  const ino = makeSketch(await readFile(path.join(source, `${SKETCH}.ino`), 'utf8'), config);
  const features = makeFeatures(await readFile(path.join(source, 'Features.h'), 'utf8'), config);
  await rm(target, { recursive: true, force: true });
  await mkdir(target, { recursive: true });
  // With the old times, so arduino-cli compiles only what changed.
  await cp(path.join(source, 'src'), path.join(target, 'src'), {
    recursive: true,
    preserveTimestamps: true,
    filter: (from) => !leftOut(path.relative(source, from), p),
  });
  await cp(path.join(source, 'partitions.csv'), path.join(target, 'partitions.csv'), { preserveTimestamps: true });
  await writeFile(path.join(target, `${SKETCH}.ino`), ino);
  await writeFile(path.join(target, 'Features.h'), features);
  return target;
}

export const firmwareVersion = async (source) =>
  (await readFile(path.join(source, 'src/core/Version.h'), 'utf8')).match(/kFirmwareVersion = "([^"]+)"/)?.[1] ?? '?';

// What went wrong, for the messages that have a simple cause.
function reasonOf(phase, output) {
  if (/ENOENT/.test(output)) return 'arduino-cli לא מותקן, או שלא נמצא ב-PATH';
  if (/port is busy|Resource busy|could not open port|Could not exclusively lock/i.test(output))
    return 'הפורט תפוס. סגור את ה-Serial Monitor ונסה שוב';
  if (/This chip is|Unexpected chip|wrong --chip/i.test(output)) return 'הבקר המחובר הוא לא ESP32-C6';
  if (/ArduinoJson\.h: No such file/.test(output)) return 'חסרה הספרייה ArduinoJson';
  if (/Platform .* not found|platform not installed/i.test(output)) return 'חסרה תמיכה ב-ESP32 ב-arduino-cli (esp32 core)';
  return phase === 'compile' ? 'הקומפילציה נכשלה. הפירוט ביומן' : 'ההעלאה נכשלה. הפירוט ביומן';
}

// One job at a time. Emits 'event' with { type: 'phase' | 'line' | 'progress' | 'end', ... };
// `events` has those of the last job, for a page that opens later.
export class Builder extends EventEmitter {
  constructor({ source, buildDir, listBoards = connectedBoards, command = 'arduino-cli' }) {
    super();
    Object.assign(this, { source, buildDir, listBoards, command });
    this.busy = false;
    this.events = [];
  }

  tell(event) {
    // Of the percentages only the last one matters.
    if (event.type === 'progress' && this.events.at(-1)?.type === 'progress') this.events.pop();
    this.events.push(event);
    this.emit('event', event);
  }

  // Starts, and resolves when it is over: { ok, reason?, size?, version }.
  async start({ id, config, upload, onUploaded }) {
    if (this.busy) throw new Error('כבר רצה פעולה. חכה שתסתיים');
    this.busy = true;
    this.events = [];
    this.tell({ type: 'start', id, upload, at: Date.now() });
    let result;
    try {
      result = await this.work({ id, config, upload });
      if (result.ok && upload) await onUploaded?.(result);
    } catch (e) {
      result = { ok: false, reason: e.message };
    }
    this.busy = false;
    this.tell({ type: 'end', id, upload, ...result });
    return result;
  }

  async work({ id, config, upload }) {
    const root = path.join(this.buildDir, id);
    const out = path.join(root, 'out');
    if (upload) await this.portOf(id);  // before the long part: is it there at all?
    this.tell({ type: 'phase', phase: 'compile' });
    const version = await firmwareVersion(this.source);
    const sketch = await prepareSketch(this.source, path.join(root, SKETCH), config);
    await rm(out, { recursive: true, force: true });  // never upload an older one
    const compiled = await this.exec(['compile', '--no-color', '--build-path', path.join(root, 'cache'), '--output-dir', out, '--fqbn', FQBN, sketch]);
    if (compiled.code !== 0) return { ok: false, version, reason: reasonOf('compile', compiled.output) };
    const size = Number(compiled.output.match(/Sketch uses (\d+) bytes/)?.[1]) || null;
    if (!upload) return { ok: true, version, size };

    // Asked again: the board could have been replaced by another one on the same port.
    const port = await this.portOf(id);
    this.tell({ type: 'phase', phase: 'upload', port });
    const uploaded = await this.exec(['upload', '--no-color', '-p', port, '--fqbn', FQBN, '--input-dir', out, sketch]);
    if (uploaded.code !== 0) return { ok: false, version, size, reason: reasonOf('upload', uploaded.output) };
    return { ok: true, version, size };
  }

  async portOf(id) {
    const board = (await this.listBoards()).find((b) => b.id === id);
    if (!board) throw new Error(`הבקר ${id} לא מחובר ב-USB`);
    return board.port;
  }

  exec(args) {
    return new Promise((resolve) => {
      let output = '';
      let rest = '';
      const child = spawn(this.command, args, { stdio: ['ignore', 'pipe', 'pipe'] });
      const line = (text) => {
        if (!text.trim()) return;
        const percent = text.match(/(\d+(?:\.\d+)?) ?%/);
        if (percent && /writing/i.test(text)) this.tell({ type: 'progress', percent: Number(percent[1]) });
        else this.tell({ type: 'line', text });
      };
      const read = (chunk) => {
        output += chunk;
        const lines = (rest + chunk).split(/\r\n|\r|\n/);
        rest = lines.pop();
        lines.forEach(line);
      };
      child.stdout.setEncoding('utf8').on('data', read);
      child.stderr.setEncoding('utf8').on('data', read);
      child.on('error', (e) => read(`${e.message}\n`));
      child.on('close', (code) => {
        line(rest);
        resolve({ code, output });
      });
    });
  }
}
