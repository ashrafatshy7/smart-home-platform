import { randomUUID } from 'node:crypto';

// A timeout means no result was received. Never retry a physical action here.
const ACK_MS = 10_000;
const COMPLETION_MS = 120_000;
const HISTORY_MS = 300_000;
const MAX_TRACKED_CHANNELS = 8192;

export type Ack = 'acknowledged' | 'completed' | 'failed';
type Status = 'sent' | Ack | 'timeout';
type Channel = { id: string; channel: number; status: Status };
type Batch = { commandId: string; deviceId: string; userId: string; started: number; channels: Channel[] };

export class CommandTracker {
  private readonly batches = new Map<string, Batch>();
  private readonly byChannel = new Map<string, { batch: Batch; part: Channel }>();
  private evictions = 0;

  begin(userId: string, deviceId: string, numbers: number[]) {
    this.prune(numbers.length);
    const channels = numbers.map((channel): Channel => ({ channel, id: randomUUID(), status: 'sent' }));
    const commandId = channels.length === 1 ? channels[0]!.id : randomUUID();
    const batch = { userId, deviceId, commandId, channels, started: Date.now() };
    this.batches.set(commandId, batch);
    for (const part of channels) this.byChannel.set(part.id, { batch, part });
    return { commandId, channels };
  }

  acknowledge(deviceId: string, id: string, status: Ack) {
    const item = this.byChannel.get(id);
    if (!item || item.batch.deviceId !== deviceId) return;
    const { part, batch } = item;
    this.expire(part, Date.now() - batch.started);
    if (part.status === 'sent' || part.status === 'acknowledged') part.status = status;
  }

  result(userId: string, deviceId: string, commandId: string) {
    this.prune();
    const batch = this.batches.get(commandId);
    if (!batch || batch.userId !== userId || batch.deviceId !== deviceId) return;
    const age = Date.now() - batch.started;
    const channels = batch.channels.map((part) => {
      this.expire(part, age);
      return { ...part };
    });
    // Full success requires completion of every channel.
    const order: Status[] = ['failed', 'timeout', 'sent', 'acknowledged', 'completed'];
    const status = order.find((s) => channels.some((c) => c.status === s))!;
    return { commandId, status, channels };
  }

  metrics() {
    this.prune();
    const counts = { sent: 0, acknowledged: 0, completed: 0, failed: 0, timeout: 0 };
    const now = Date.now();
    for (const { batch, part } of this.byChannel.values()) {
      this.expire(part, now - batch.started);
      counts[part.status]++;
    }
    return { trackedCommands: this.batches.size, evictedCommands: this.evictions, channelResults: counts };
  }

  forget(deviceId: string) {
    for (const batch of this.batches.values()) if (batch.deviceId === deviceId) this.remove(batch.commandId);
  }

  remove(commandId: string) {
    const batch = this.batches.get(commandId);
    if (!batch) return;
    this.batches.delete(commandId);
    for (const channel of batch.channels) this.byChannel.delete(channel.id);
  }

  private expire(part: Channel, age: number) {
    if ((part.status === 'sent' && age >= ACK_MS) || (part.status === 'acknowledged' && age >= COMPLETION_MS)) {
      part.status = 'timeout';
    }
  }

  private prune(incoming = 0) {
    const now = Date.now();
    for (const batch of this.batches.values()) {
      if (now - batch.started < HISTORY_MS) {
        if (this.byChannel.size + incoming <= MAX_TRACKED_CHANNELS) break;
        this.evictions++;
      }
      this.remove(batch.commandId);
    }
  }
}
