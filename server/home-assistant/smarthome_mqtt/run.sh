#!/bin/sh
set -e
option() { jq -r --arg k "$1" '.[$k] // empty' /data/options.json; }
PASSWORD="$(option password)"
CERT="/ssl/$(option certfile)"
KEY="/ssl/$(option keyfile)"
DB=/data/dynsec.json

if [ "${#PASSWORD}" -lt 16 ]; then
  echo "Write a password of at least 16 characters on the Configuration page, then start again."
  exit 1
fi
if [ ! -r "$CERT" ] || [ ! -r "$KEY" ]; then
  echo "The certificate $CERT or its key $KEY does not exist."
  exit 1
fi

# The broker runs as the user "mosquitto", who cannot read /ssl.
copy_certificate() {
  mkdir -p /mosquitto/certs
  cp "$CERT" /mosquitto/certs/cert.pem
  cp "$KEY" /mosquitto/certs/key.pem
  chown -R mosquitto:mosquitto /mosquitto/certs
  chmod 600 /mosquitto/certs/key.pem
}
copy_certificate

# The administrator always has the password from the Configuration page. The
# accounts of the controllers stay as they are.
rm -f /tmp/new.json
mosquitto_ctrl dynsec init /tmp/new.json admin "$PASSWORD" > /dev/null
if [ -f "$DB" ]; then
  jq --slurpfile new /tmp/new.json '.clients |= map(if .username == "admin" then $new[0].clients[0] else . end)' "$DB" > /tmp/merged.json
  cat /tmp/merged.json > "$DB"
else
  cat /tmp/new.json > "$DB"
fi
rm -f /tmp/new.json /tmp/merged.json
chmod 600 "$DB"
chown mosquitto:mosquitto /data "$DB"
[ ! -f /data/mosquitto.db ] || chown mosquitto:mosquitto /data/mosquitto.db

# Let's Encrypt renews the certificate every few weeks: use the new one without
# ending the connections.
renew() {
  while sleep "${RENEW_CHECK_S:-3600}"; do
    cmp -s "$CERT" /mosquitto/certs/cert.pem && continue
    copy_certificate
    kill -HUP 1 && echo "New certificate loaded"
  done
}
renew &

exec mosquitto -c /mosquitto/config/mosquitto.conf
