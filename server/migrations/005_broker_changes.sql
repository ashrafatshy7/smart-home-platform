-- The operation identifier is committed before changing Mosquitto. When it
-- survives a restart the broker account and retained reports must be cleared.
ALTER TABLE devices ADD COLUMN mqtt_pending uuid;
CREATE INDEX devices_mqtt_pending ON devices (mqtt_pending) WHERE mqtt_pending IS NOT NULL;

-- Existing roles were allowed to send and receive every topic of their device.
-- A one-time role update keeps the current passwords and client IDs intact.
ALTER TABLE devices ADD COLUMN mqtt_acl_version smallint NOT NULL DEFAULT 1;
UPDATE devices SET mqtt_acl_version = 0 WHERE owner_id IS NOT NULL;
