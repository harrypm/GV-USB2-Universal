#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Kept for existing instructions. The installer is scripts/setup-linux.sh;
# this runs it without installing packages (the old behaviour).
#
#   sudo bash scripts/install-driver.sh            install / update
#   sudo bash scripts/install-driver.sh uninstall  remove
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ "${1:-}" = uninstall ]; then
    exec bash "$HERE/setup-linux.sh" --uninstall
fi
exec bash "$HERE/setup-linux.sh" --no-deps "$@"
