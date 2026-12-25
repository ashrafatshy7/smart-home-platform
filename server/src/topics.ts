// MQTT topics. Everything of a device is below its own base topic, which is what
// the broker's permissions are tied to. The names below it are the firmware's
// (esp32c6/shutter_controller/README.md, "MQTT topics").
export const DEVICE_ID = /^C6-[0-9A-F]{8}$/;
export const baseTopic = (deviceId: string) => `devices/${deviceId}`;
export const setTopic = (deviceId: string, channel: number) => `${baseTopic(deviceId)}/shutter${channel}/set`;
export function parseTopic(topic: string): { deviceId: string; what: 'state' | 'status' } | null {
  const m = /^devices\/(C6-[0-9A-F]{8})\/(state|status)$/.exec(topic);
  return m ? { deviceId: m[1]!, what: m[2] as 'state' | 'status' } : null;
}
