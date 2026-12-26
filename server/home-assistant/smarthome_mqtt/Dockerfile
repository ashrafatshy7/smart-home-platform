FROM eclipse-mosquitto:2.0
# Nothing is downloaded here: the build has no internet access on some systems.
COPY mosquitto.conf /mosquitto/config/mosquitto.conf
COPY run.sh /run.sh
# The broker reads its settings again, as its own user, for a renewed certificate.
RUN chmod 644 /mosquitto/config/mosquitto.conf
ENTRYPOINT ["/bin/sh", "/run.sh"]
