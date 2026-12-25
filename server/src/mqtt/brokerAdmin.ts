// Manages the broker's accounts (Mosquitto 2, "dynamic security" plugin): every
// device gets its own user, which can only use the topics below devices/<its ID>/.
import { randomUUID } from 'node:crypto';
import mqtt, { type MqttClient } from 'mqtt';

import type { Config } from '../config/config.js';
import { baseTopic } from './topics.js';

const CONTROL = '$CONTROL/dynamic-security/v1';
const UNSUITABLE =
  "The MQTT broker does not let this server manage accounts. It needs Mosquitto's dynamic security plugin, and MQTT_USER must be its administrator";
type Command = { command: string; [k: string]: unknown };
type Reply = { command: string; error?: string; correlationData?: string };

export class BrokerAdmin {
  private client!: MqttClient;
  private waiting = new Map<string, (r: Reply) => void>();

  constructor(private readonly c: Config) {}

  async start() {
    this.client = await mqtt.connectAsync(this.c.MQTT_URL, {
      username: this.c.MQTT_USER,
      password: this.c.MQTT_PASSWORD,
      clientId: `admin-${randomUUID()}`,
      ca: this.c.mqttCa,
      rejectUnauthorized: true,
    });
    this.client.on('error', (e) => console.error('broker admin:', e.message));
    this.client.on('message', (_t, payload) => {
      const { responses = [] } = JSON.parse(payload.toString()) as { responses?: Reply[] };
      for (const r of responses) {
        const done = r.correlationData && this.waiting.get(r.correlationData);
        if (done) done(r);
      }
    });
    await this.client.subscribeAsync(`${CONTROL}/response`, { qos: 1 }).catch(() => {
      throw new Error(UNSUITABLE);
    });

    // What no role allows is denied.
    await this.run({
      command: 'setDefaultACLAccess',
      acls: [
        { acltype: 'publishClientSend', allow: false },
        { acltype: 'publishClientReceive', allow: true }, // only what it was allowed to subscribe to
        { acltype: 'subscribe', allow: false },
        { acltype: 'unsubscribe', allow: true },
      ],
    });
    // This server's own everyday account: reads what devices report, sends
    // commands, and has no power over accounts.
    await this.account(this.c.mqttApi.user, this.c.mqttApi.password, [
      { acltype: 'subscribePattern', topic: 'devices/+/state', allow: true },
      { acltype: 'subscribePattern', topic: 'devices/+/status', allow: true },
      { acltype: 'publishClientSend', topic: 'devices/+/+/set', allow: true },
      { acltype: 'publishClientSend', topic: 'devices/+/state', allow: true }, // to clear them, see Bus.forget()
      { acltype: 'publishClientSend', topic: 'devices/+/status', allow: true },
    ]);
  }

  async stop() {
    await this.client?.endAsync();
  }

  // Creates the device's account, or gives the existing one a new password.
  async putDevice(deviceId: string, password: string) {
    const topic = `${baseTopic(deviceId)}/#`;
    await this.account(deviceId, password, [
      { acltype: 'subscribePattern', topic, allow: true },
      { acltype: 'publishClientSend', topic, allow: true },
    ]);
    // Its client ID is fixed too. The broker ends an older connection with the same
    // ID, so otherwise one device could keep throwing another one out.
    await this.run({ command: 'setClientId', username: deviceId, clientid: deviceId });
  }

  // Ends the device's connection and removes its account.
  async removeDevice(deviceId: string) {
    await this.run({ command: 'deleteClient', username: deviceId }, 'not found');
    await this.run({ command: 'deleteRole', rolename: deviceId }, 'not found');
  }

  private async account(username: string, password: string, acls: object[]) {
    await this.run({ command: 'createRole', rolename: username, acls }, 'already exists');
    await this.run({ command: 'modifyRole', rolename: username, acls });
    const created = await this.run({ command: 'createClient', username, password, roles: [{ rolename: username }] }, 'already exists');
    if (!created) await this.run({ command: 'setClientPassword', username, password });
  }

  // True when done, false when it failed with the `tolerated` reason.
  private async run(cmd: Command, tolerated?: string): Promise<boolean> {
    const correlationData = randomUUID();
    const reply = new Promise<Reply>((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error(`${UNSUITABLE} (no answer to ${cmd.command})`)), 5000);
      this.waiting.set(correlationData, (r) => {
        clearTimeout(timer);
        resolve(r);
      });
    });
    try {
      await this.client.publishAsync(CONTROL, JSON.stringify({ commands: [{ ...cmd, correlationData }] }), { qos: 1 });
      const r = await reply;
      if (!r.error) return true;
      if (tolerated && r.error.toLowerCase().includes(tolerated)) return false;
      throw new Error(`broker refused ${cmd.command}: ${r.error}`);
    } finally {
      this.waiting.delete(correlationData);
    }
  }
}
