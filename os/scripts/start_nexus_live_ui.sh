#!/usr/bin/env bash
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
bash "${ROOT_DIR}/os/scripts/setup_core_isolation.sh" rt
sudo "${ROOT_DIR}/build_kv260/nexus_daemon" --hw --pin 2 --port 9110 &
taskset -c 0,1 python3 "${ROOT_DIR}/web/nexus_web_server.py" --no-spawn --port 8095 &
if [[ -x "${ROOT_DIR}/ui/hdmi_mali/nexus_hdmi_viz" ]]; then
    LD_LIBRARY_PATH="${HOME}/mali-test/lib" sudo taskset -c 0,1 "${ROOT_DIR}/ui/hdmi_mali/nexus_hdmi_viz" &
fi
wait
