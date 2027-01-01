# wb-runner — the deterministic run as a Kubernetes Job workload.
#
# Build from the repository root:
#   docker build -f deploy/k8s/Dockerfile -t wb-runner:dev .
#
# x86_64 Linux only: the userspace tracer is the x86_64 lane (arm64 determinism is the
# kernel route in kernel/arm64). Built with FTLC only, like the rest of the repo.
FROM --platform=linux/amd64 ubuntu:24.04 AS build
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates curl make \
 && rm -rf /var/lib/apt/lists/*

# FTLC: same pinned release + checksum check as .github/workflows/world-balance.yml
RUN set -eu; \
    VER=$(curl -fsSL --retry 5 --retry-delay 3 https://rysana.com/ftlc/latest.txt | tr -d '\r\n'); \
    echo "ftlc $VER"; \
    curl -fsSL --retry 5 --retry-delay 3 -o /tmp/checksums.txt \
      "https://rysana.com/ftlc/releases/$VER/checksums.txt"; \
    WANT=$(awk '$2 == "ftlc-x64-linux" {print $1}' /tmp/checksums.txt); \
    test -n "$WANT"; \
    curl -fsSL --retry 5 --retry-delay 3 -o /usr/local/bin/ftlc \
      "https://rysana.com/ftlc/releases/$VER/ftlc-x64-linux"; \
    echo "$WANT  /usr/local/bin/ftlc" | sha256sum -c -; \
    chmod +x /usr/local/bin/ftlc

COPY . /src
WORKDIR /src
RUN make all FTLC=/usr/local/bin/ftlc

FROM --platform=linux/amd64 ubuntu:24.04
COPY --from=build /src/wb /opt/wb/wb
COPY --from=build /src/harness/bin /opt/wb/harness/bin
COPY --from=build /src/oracle/bin /opt/wb/oracle/bin
COPY --from=build /src/covloop/bin /opt/wb/covloop/bin
COPY deploy/k8s/entrypoint.sh /usr/local/bin/wb-entrypoint
RUN chmod +x /usr/local/bin/wb-entrypoint
ENV PATH="/opt/wb:${PATH}"
WORKDIR /work
ENTRYPOINT ["/usr/local/bin/wb-entrypoint"]
