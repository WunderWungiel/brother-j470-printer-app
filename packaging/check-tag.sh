#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Succeeds only if a release tag matches the version in meson.build.
# Usage: check-tag.sh <tag>
set -euo pipefail

TAG=${1:?usage: check-tag.sh <tag>}
version=$(sed -n "s/^  version: '\([^']*\)',\$/\1/p" "$(dirname "$0")/../meson.build")
if [[ -z $version || $TAG != "v$version" ]]; then
  echo "check-tag.sh: tag '$TAG' does not match version '$version' in meson.build" >&2
  exit 1
fi
