#!/bin/bash
# Keep the existing release command working with the DMG-only workflow.
set -euo pipefail
exec /bin/bash "$(dirname "${BASH_SOURCE[0]}")/package_dmg.sh" "$@"
