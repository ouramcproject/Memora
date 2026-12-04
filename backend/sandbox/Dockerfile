FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends clang g++ coreutils bash && rm -rf /var/lib/apt/lists/*
RUN useradd --uid 65534 --no-create-home --shell /usr/sbin/nologin runner
USER 65534:65534
WORKDIR /work
