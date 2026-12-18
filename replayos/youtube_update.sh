#!/usr/bin/env bash
# YouTube for ReplayOS - install the latest release (run from Extra, or as root over SSH).
set -uo pipefail
cd /
curl -fsSL https://raw.githubusercontent.com/Viledisgorgement/ReplayOSYoutube/main/install.sh | bash -s -- "$@"
