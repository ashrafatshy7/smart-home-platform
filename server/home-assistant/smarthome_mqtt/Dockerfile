FROM eclipse-mosquitto:2.0
RUN apk add --no-cache jq
COPY mosquitto.conf /mosquitto/config/mosquitto.conf
COPY run.sh /run.sh
# The broker reads its settings again, as its own user, for a renewed certificate.
RUN chmod 644 /mosquitto/config/mosquitto.conf
ENTRYPOINT ["/bin/sh", "/run.sh"]
