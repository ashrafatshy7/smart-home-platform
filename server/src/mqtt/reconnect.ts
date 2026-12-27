// How both broker connections come back after they were lost.
import type { MqttClient } from 'mqtt';

export const RETRY_MS = 1000;
const STABLE_MS = 5000;

// MQTT.js waits up to 30 s for an answer to one attempt by default. While the
// network is away, that would hold up the attempt that succeeds.
export const reconnectOptions = { reconnectPeriod: RETRY_MS, connectTimeout: 5000 };

// Call it with a connected client. The first attempt starts at once, the next ones
// every RETRY_MS. A connection the broker ends right away waits too, so the two
// cannot keep each other busy without a pause.
export function reconnectAtOnce(client: MqttClient) {
  let since = Date.now();
  client.on('connect', () => { since = Date.now(); });
  // MQTT.js reads the period right after 'offline', and again after each failed attempt.
  client.on('offline', () => { client.options.reconnectPeriod = Date.now() - since >= STABLE_MS ? 1 : RETRY_MS; });
  client.on('reconnect', () => { client.options.reconnectPeriod = RETRY_MS; });
}
