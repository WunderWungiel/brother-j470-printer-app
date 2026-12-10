# SPDX-License-Identifier: GPL-3.0-or-later
# Dev-only rig: Brother's i386 MFC-J470DW lpd filter, run offline.
# Build (debs come from a named build context, never from this directory):
#   docker build --platform linux/386 \
#     --build-context pkgs=fixtures/private/brother-pkgs \
#     -t brj-rig-print tools/rig/print
FROM --platform=linux/386 debian:bookworm-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends ghostscript file ca-certificates strace \
 && rm -rf /var/lib/apt/lists/*
# setupPrintcapij (lpr postinst) mkdirs /var/spool/lpd/<model> non-recursively.
RUN mkdir -p /var/spool/lpd && touch /etc/printcap
RUN --mount=type=bind,from=pkgs,target=/pkgs \
    dpkg -i /pkgs/mfcj470dwlpr-3.0.0-1.i386.deb \
 && dpkg --unpack /pkgs/mfcj470dwcupswrapper-3.0.0-1.i386.deb \
 && cp /opt/brother/Printers/mfcj470dw/inf/brmfcj470dwrc /opt/brother/brmfcj470dwrc.orig
COPY entry.sh /usr/local/bin/entry.sh
ENTRYPOINT ["/usr/local/bin/entry.sh"]
