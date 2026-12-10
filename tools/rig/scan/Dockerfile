# SPDX-License-Identifier: GPL-3.0-or-later
# Dev-only rig: Brother's brscan4 SANE backend + tcpdump, for capturing the
# TCP 54921 scan protocol. Never shipped.
# netbase: brscan4 dereferences getprotobyname("tcp") unchecked; slim images lack /etc/protocols.
# Build (debs come from a named build context, never from this directory):
#   docker build --build-context pkgs=fixtures/private/brother-pkgs \
#     -t brj-rig-scan tools/rig/scan
FROM --platform=linux/amd64 debian:bookworm-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends sane-utils tcpdump ca-certificates procps netbase \
 && rm -rf /var/lib/apt/lists/*
RUN --mount=type=bind,from=pkgs,target=/pkgs \
    dpkg -i /pkgs/brscan4-0.4.11-1.amd64.deb
COPY entry.sh /usr/local/bin/entry.sh
ENTRYPOINT ["/usr/local/bin/entry.sh"]
