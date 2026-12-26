#!/bin/sh
set -e
option() { sed -n 's/.*"'"$1"'"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' /data/options.json | head -n 1; }
PASSWORD="$(option password)"
CERT="/ssl/$(option certfile)"
KEY="/ssl/$(option keyfile)"
DB=/data/dynsec.json        # the broker's accounts
USED=/data/admin_password   # the administrator's password in $DB

case "$PASSWORD" in
  *[!A-Za-z0-9._-]*) echo "The password may only have letters, digits and . _ -"; exit 1 ;;
esac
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

remember_password() { (umask 077; printf '%s' "$PASSWORD" > "$USED"); }
own_data() {
  chown mosquitto:mosquitto /data "$DB"
  chmod 600 "$DB"
  [ ! -f /data/mosquitto.db ] || chown mosquitto:mosquitto /data/mosquitto.db
}

# The password on the Configuration page was changed: change it in the broker too,
# through a connection that only exists inside this container.
change_password() {
  printf 'listener 1884 127.0.0.1\nallow_anonymous false\nplugin /usr/lib/mosquitto_dynamic_security.so\nplugin_opt_config_file %s\n' "$DB" > /tmp/local.conf
  mosquitto -c /tmp/local.conf > /dev/null 2>&1 &
  LOCAL=$!
  OLD="$(cat "$USED")"
  n=0
  until mosquitto_ctrl -h 127.0.0.1 -p 1884 -u admin -P "$PASSWORD" dynsec getClient admin > /dev/null 2>&1; do
    n=$((n + 1))
    [ "$n" -le 10 ] || { echo "The password could not be changed. Write the previous one again."; exit 1; }
    sleep 1
    mosquitto_ctrl -h 127.0.0.1 -p 1884 -u admin -P "$OLD" dynsec setClientPassword admin "$PASSWORD" > /dev/null 2>&1 || true
  done
  kill "$LOCAL"
  wait "$LOCAL" || true
  echo "Password changed"
}

if [ ! -f "$DB" ]; then
  remember_password
  mosquitto_ctrl dynsec init "$DB" admin "$PASSWORD" > /dev/null
  own_data
else
  own_data
  if [ "$PASSWORD" != "$(cat "$USED")" ]; then
    change_password
    remember_password
  fi
fi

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
