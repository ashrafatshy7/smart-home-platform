#!/bin/sh
# Runs inside the Mosquitto container, as root; the broker itself then drops to
# the user "mosquitto", which must be able to read these files.
set -e
mkdir -p /mosquitto/certs
cp /certs/broker.crt /certs/broker.key /mosquitto/certs/
DB=/mosquitto/data/dynsec.json
[ -f "$DB" ] || mosquitto_ctrl dynsec init "$DB" "$MQTT_ADMIN_USER" "$MQTT_ADMIN_PASSWORD"
chown -R mosquitto:mosquitto /mosquitto/certs /mosquitto/data
chmod 600 /mosquitto/certs/broker.key "$DB"
exec mosquitto -c /mosquitto/config/mosquitto.conf
