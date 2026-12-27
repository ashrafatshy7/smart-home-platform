// One writer per device. Reserve connections for phones by limiting how many
// different devices may write concurrently.
import type { Report } from './bus.js';

type State = Extract<Report, { rev: number }>;
type Waiting = { online?: boolean; state?: State };

export class ReportQueue {
  private readonly waiting = new Map<string, Waiting>();
  private readonly busy = new Map<string, Promise<void>>();
  private idle: (() => void)[] = [];
  private failures = 0;

  constructor(
    private readonly limit: number,
    private readonly handle: (r: Report) => Promise<void>,
  ) {}

  add(r: Report) {
    const w = this.waiting.get(r.deviceId) ?? {};
    this.waiting.set(r.deviceId, w);
    if (r.online !== undefined) w.online = r.online;
    if ('rev' in r && (!w.state || r.rev >= w.state.rev)) w.state = r;
    this.next();
  }

  metrics() {
    return { reportsWaiting: this.waiting.size, reportsBusy: this.busy.size, reportFailures: this.failures };
  }

  // Discard queued reports and let a running write finish before a handover.
  async forget(id: string) {
    this.waiting.delete(id);
    await this.busy.get(id);
  }

  clear() {
    this.waiting.clear();
  }

  async drained() {
    if (this.busy.size || this.waiting.size) await new Promise<void>((r) => this.idle.push(r));
  }

  private next() {
    for (const [deviceId, w] of this.waiting) {
      if (this.busy.size >= this.limit) return;
      if (this.busy.has(deviceId)) continue;
      this.waiting.delete(deviceId);
      // The last connectivity change is independent of the highest revision.
      const report: Report = w.state ? { ...w.state, online: w.online } : { deviceId, online: w.online! };
      const work = this.run(report).then(() => {
        this.busy.delete(deviceId);
        this.next();
      });
      this.busy.set(deviceId, work);
    }
    if (!this.busy.size) for (const done of this.idle.splice(0)) done();
  }

  private async run(report: Report) {
    try {
      await this.handle(report);
    } catch (e) {
      this.failures++;
      console.error('mqtt message:', (e as Error).message);
    }
  }
}
