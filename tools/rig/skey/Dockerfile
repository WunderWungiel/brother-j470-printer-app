# SPDX-License-Identifier: GPL-3.0-or-later
# Dev-only rig: Brother's brscan-skey button daemon (+ brscan4, whose device
# list it reads) and tcpdump, for capturing the scan-button protocol. Never shipped.
# Build (debs come from a named build context, never from this directory):
#   docker build --build-context pkgs=fixtures/private/brother-pkgs \
#     -t brj-rig-skey tools/rig/skey
FROM --platform=linux/amd64 debian:bookworm-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends sane-utils tcpdump ca-certificates procps netbase curl \
 && rm -rf /var/lib/apt/lists/*
RUN --mount=type=bind,from=pkgs,target=/pkgs \
    dpkg -i /pkgs/brscan4-0.4.11-1.amd64.deb /pkgs/brscan-skey-0.3.6-0.amd64.deb
COPY entry.sh /usr/local/bin/entry.sh
ENTRYPOINT ["/usr/local/bin/entry.sh"]
