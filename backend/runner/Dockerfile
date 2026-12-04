FROM debian:bookworm-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends g++ coreutils bash \
    && rm -rf /var/lib/apt/lists/*

COPY runner.sh /runner.sh
RUN chmod 0555 /runner.sh

USER 65534:65534
ENTRYPOINT ["/runner.sh"]
