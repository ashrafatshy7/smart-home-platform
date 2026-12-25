#!/bin/bash
# Prepares this computer for development: random passwords in .env.development
# and a certificate for the local MQTT broker. Safe to run again, for example
# when the computer's address in the home network has changed.
#   npm run setup                  finds the address by itself
#   npm run setup -- 192.168.1.50  uses this one
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077

IP="${1:-$(ipconfig getifaddr en0 2>/dev/null || ipconfig getifaddr en1 2>/dev/null || hostname -I 2>/dev/null | cut -d' ' -f1 || true)}"
[[ "$IP" =~ ^[0-9]+(\.[0-9]+){3}$ ]] || { echo "Could not find this computer's address. Run: npm run setup -- <address>"; exit 1; }

mkdir -p certs/broker
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT

# The private certificate authority of this computer. The controllers' development
# firmware trusts certs/ca.crt; ca.key never leaves this folder.
if [ ! -f certs/ca.key ]; then
  openssl ecparam -name prime256v1 -genkey -noout -out certs/ca.key
  printf '[req]\ndistinguished_name=dn\nprompt=no\nx509_extensions=ext\n[dn]\nCN=Smart Home development CA\n[ext]\nbasicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n' > "$T/ca.cnf"
  openssl req -x509 -new -sha256 -days 3650 -key certs/ca.key -config "$T/ca.cnf" -out certs/ca.crt
fi

# The certificate of this computer, for the broker and for https. Kept as long as
# it is valid for the address.
if ! { [ -f certs/broker/broker.crt ] && openssl x509 -in certs/broker/broker.crt -noout -text | grep -qF "IP Address:$IP"; }; then
  openssl ecparam -name prime256v1 -genkey -noout -out certs/broker/broker.key
  printf '[req]\ndistinguished_name=dn\nprompt=no\n[dn]\nCN=smarthome-dev-broker\n' > "$T/broker.cnf"
  printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\nsubjectAltName=DNS:localhost,IP:127.0.0.1,IP:%s\n' "$IP" > "$T/broker.ext"
  openssl req -new -sha256 -key certs/broker/broker.key -config "$T/broker.cnf" -out "$T/broker.csr"
  openssl x509 -req -sha256 -days 825 -in "$T/broker.csr" -CA certs/ca.crt -CAkey certs/ca.key -set_serial "0x$(openssl rand -hex 8)" -extfile "$T/broker.ext" -out certs/broker/broker.crt 2>/dev/null
  echo "New certificate for $IP. If the services are running: npm run services:stop && npm run services"
fi

if [ -f .env.development ]; then
  # Keep the passwords, only the address may be new.
  sed -E "s#^PUBLIC_URL=http://.*#PUBLIC_URL=http://$IP:3000#; s#^MQTT_PUBLIC_URL=.*#MQTT_PUBLIC_URL=mqtts://$IP:8883#" .env.development > "$T/env"
  cat "$T/env" > .env.development
  # Added later than the file.
  grep -q '^TLS_CERT_FILE=' .env.development || printf 'TLS_CERT_FILE=certs/broker/broker.crt\nTLS_KEY_FILE=certs/broker/broker.key\n' >> .env.development
else
  DB="$(openssl rand -hex 24)"
  cat > .env.development <<ENV
APP_ENV=development
PORT=3000
PUBLIC_URL=http://$IP:3000
POSTGRES_PASSWORD=$DB
DATABASE_URL=postgres://smarthome:$DB@localhost:5433/smarthome
MQTT_URL=mqtts://localhost:8883
MQTT_PUBLIC_URL=mqtts://$IP:8883
MQTT_CA_FILE=certs/ca.crt
MQTT_ADMIN_USER=admin
MQTT_ADMIN_PASSWORD=$(openssl rand -hex 24)
MQTT_API_USER=api
MQTT_API_PASSWORD=$(openssl rand -hex 24)
JWT_SECRET=$(openssl rand -hex 32)
ALLOW_UNREGISTERED_DEVICES=true
TLS_CERT_FILE=certs/broker/broker.crt
TLS_KEY_FILE=certs/broker/broker.key
ENV
fi

# What the development firmware needs to find this computer and to recognise it.
FW=../esp32c6/shutter_controller/src/cloud
if [ -d "$FW" ]; then
  {
    echo '// Written by server/scripts/setup-dev.sh for this computer. Not in git.'
    echo '#pragma once'
    echo 'namespace sc {'
    echo "constexpr const char* kApiUrl = \"https://$IP:3443\";"
    echo 'constexpr const char* kServerCa = R"PEM('"$(cat certs/ca.crt)"
    echo ')PEM";'
    echo '}  // namespace sc'
  } > "$FW/DevServer.h"
  chmod 644 "$FW/DevServer.h"
  echo "Development firmware: will connect to https://$IP:3443"
fi
echo "Ready: this computer is $IP"
