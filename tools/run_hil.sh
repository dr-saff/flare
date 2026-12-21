#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Safe unattended Crescent FM-1 Hardware-in-the-Loop (HIL) watcher.
# Reuses the same local .venv as tools/run_stress.sh (mido, python-rtmidi, sounddevice, numpy).
#
# Usage:
#   ./tools/run_hil.sh --watch                # poll origin/hil until all tests pass cleanly or 10 jobs run
#   ./tools/run_hil.sh --watch --max-jobs 5   # cap at 5 jobs (0 = unlimited)
#   ./tools/run_hil.sh --watch --keep-watching # keep watching even after a clean pass
#   ./tools/run_hil.sh --once                 # run one pending job and exit
#   ./tools/run_hil.sh --watch --no-audio     # MIDI + CPU/xruns/crash telemetry only
#   ./tools/run_hil.sh --watch --no-flash     # diagnostics only (never flashes)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

VENV="$ROOT/.venv"
PY="$VENV/bin/python"

if [ ! -x "$PY" ]; then
    echo "Creating local Python virtualenv at $VENV ..."
    python3 -m venv "$VENV"
fi

if ! "$PY" -c "import mido, rtmidi, sounddevice, numpy" >/dev/null 2>&1; then
    echo "Installing Python dependencies into $VENV ..."
    "$PY" -m pip install --quiet --upgrade pip
    "$PY" -m pip install --quiet mido python-rtmidi sounddevice numpy
fi

exec "$PY" "$ROOT/tools/fm1_hil_runner.py" "$@"
