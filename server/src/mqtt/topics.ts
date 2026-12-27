// MQTT topics. Everything of a device is below its own base topic, which is what
// the broker's permissions are tied to. The names below it are the firmware's
// (esp32c6/smart_home_controller/README.md, "MQTT topics").
export const baseTopic = (deviceId: string) => `devices/${deviceId}`;
export type Kind = 'shutter' | 'light';
export const setTopic = (deviceId: string, kind: Kind, channel: number) => `${baseTopic(deviceId)}/${kind}${channel}/set`;
type Topic = 'state' | 'status' | 'ack';
export function parseTopic(topic: string): { deviceId: string; what: Topic } | null {
  const m = /^devices\/(C6-[0-9A-F]{8})\/(state|status|ack)$/.exec(topic);
  return m ? { deviceId: m[1]!, what: m[2] as Topic } : null;
}
