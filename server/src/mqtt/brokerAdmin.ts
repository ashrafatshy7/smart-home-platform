// Manages the broker's accounts (Mosquitto 2, "dynamic security" plugin): every
// device gets its own user, which can only use the topics below devices/<its ID>/.
import { randomUUID } from 'node:crypto';
import mqtt, { type MqttClient } from 'mqtt';

import type { Config } from '../config/config.js';
import { reconnectAtOnce, reconnectOptions } from './reconnect.js';
import { baseTopic } from './topics.js';

const CONTROL = '$CONTROL/dynamic-security/v1';
const UNSUITABLE =
  "The MQTT broker does not let this server manage accounts. It needs Mosquitto's dynamic security plugin, and MQTT_USER must be its administrator";
type Command = { command: string; [k: string]: unknown };
type Reply = { command: string; error?: string; correlationData?: string };

function devicePermissions(deviceId: string) {
  const base = baseTopic(deviceId);
  return [
    { acltype: 'subscribePattern', topic: `${base}/+/set`, allow: true },
    // Existing subscriptions can outlive a change of role.
    { acltype: 'publishClientReceive', topic: `${base}/+/set`, allow: true, priority: 10 },
    { acltype: 'publishClientReceive', topic: '#', allow: false },
    ...['state', 'status', 'ack'].map((name) => ({ acltype: 'publishClientSend', topic: `${base}/${name}`, allow: true })),
  ];
}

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
      queueQoSZero: false,
      ...reconnectOptions,
    });
    this.client.on('error', (e) => console.error('broker admin:', e.message));
    reconnectAtOnce(this.client);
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
      { acltype: 'subscribePattern', topic: 'devices/+/ack', allow: true },
      { acltype: 'publishClientSend', topic: 'devices/+/+/set', allow: true },
      { acltype: 'publishClientSend', topic: 'devices/+/state', allow: true }, // to clear them, see Bus.forget()
      { acltype: 'publishClientSend', topic: 'devices/+/status', allow: true },
      { acltype: 'publishClientSend', topic: 'devices/+/ack', allow: true },
    ]);
  }

  async stop() {
    await this.client?.endAsync();
  }

  // Creates the device's account, or gives the existing one a new password.
  async putDevice(deviceId: string, password: string) {
    // Its client ID is fixed too. The broker ends an older connection with the same
    // ID, so otherwise one device could keep throwing another one out.
    await this.account(deviceId, password, devicePermissions(deviceId), deviceId);
  }

  async restrictDevice(deviceId: string) {
    await this.run({ command: 'modifyRole', rolename: deviceId, acls: devicePermissions(deviceId) }, 'not found');
  }

  // Ends the device's connection and removes its account.
  async removeDevice(deviceId: string) {
    await this.run({ command: 'deleteClient', username: deviceId }, 'not found');
    await this.run({ command: 'deleteRole', rolename: deviceId }, 'not found');
  }

  private async account(username: string, password: string, acls: object[], clientid?: string) {
    const newRole = await this.run({ command: 'createRole', rolename: username, acls }, 'already exists');
    if (!newRole) await this.run({ command: 'modifyRole', rolename: username, acls });
    const created = await this.run({ command: 'createClient', username, password, clientid, roles: [{ rolename: username }] }, 'already exists');
    if (!created) {
      if (clientid) await this.run({ command: 'setClientId', username, clientid });
      await this.run({ command: 'setClientPassword', username, password });
    }
  }

  // True when done, false when it failed with the `tolerated` reason.
  private async run(cmd: Command, tolerated?: string): Promise<boolean> {
    if (!this.client.connected) throw new Error('broker admin disconnected');
    const correlationData = randomUUID();
    let timer: NodeJS.Timeout | undefined;
    try {
      const r = await new Promise<Reply>((resolve, reject) => {
        timer = setTimeout(() => reject(new Error(`${UNSUITABLE} (no answer to ${cmd.command})`)), 5000);
        this.waiting.set(correlationData, resolve);
        // Use the plugin's reply as confirmation. Replaying an old delete on
        // reconnect could otherwise revoke credentials of a later binding.
        void this.client.publishAsync(CONTROL, JSON.stringify({ commands: [{ ...cmd, correlationData }] }), { qos: 0 }).catch(reject);
      });
      if (!r.error) return true;
      if (tolerated && r.error.toLowerCase().includes(tolerated)) return false;
      throw new Error(`broker refused ${cmd.command}: ${r.error}`);
    } finally {
      clearTimeout(timer);
      this.waiting.delete(correlationData);
    }
  }
}
