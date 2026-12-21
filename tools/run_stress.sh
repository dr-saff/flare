#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# One-command Crescent FM-1 hardware performance test + stereo USB audio capture + crash check.
# Bootstraps a local Python .venv automatically on first run.
#
# Usage:
#   ./tools/run_stress.sh                       # 24 worst-case heavy combos + USB audio -> stress_runs/<timestamp>
#                                               # (bundles only diagnostic-relevant WAVs under 18 MB by default!)
#   ./tools/run_stress.sh --max-zip-mb 15       # tighter ZIP budget (e.g. 15 MB)
#   ./tools/run_stress.sh --repack DIR          # repack stress_bundle.zip from an existing run under 18 MB
#   ./tools/run_stress.sh --zip-all             # bundle EVERY scenario WAV into stress_bundle.zip
#   ./tools/run_stress.sh --suite all           # all 30 osc + 14 fx + 24 heavy combos
#   ./tools/run_stress.sh --baseline-dir DIR    # compare against a prior stress_runs/<...>
#   ./tools/run_stress.sh --no-audio            # skip USB audio recording (MIDI + CPU/crash telemetry only)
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

HAS_SUITE=0
HAS_OUT=0
IS_REPACK=0
OUT_DIR=""
for arg in "$@"; do
    case "$arg" in
        --suite|--suite=*) HAS_SUITE=1 ;;
        --out-dir|--out-dir=*|--analyze-only|--analyze-only=*) HAS_OUT=1 ;;
        --repack|--repack=*) HAS_SUITE=1; HAS_OUT=1; IS_REPACK=1 ;;
    esac
done

EXTRA=()
if [ "$HAS_SUITE" -eq 0 ]; then
    EXTRA+=(--suite heavy)
fi
if [ "$HAS_OUT" -eq 0 ]; then
    OUT_DIR="stress_runs/$(date +%Y%m%d_%H%M%S)"
    EXTRA+=(--out-dir "$OUT_DIR")
fi

echo "Running Crescent FM-1 performance & USB audio stress test..."
"$PY" tools/fm1_stress_test.py "${EXTRA[@]}" "$@"

if [ "$IS_REPACK" -eq 0 ]; then
    echo ""
    echo "Checking FM-1 flash crash log..."
    "$PY" tools/fm1_remote.py crashes
fi

if [ -n "$OUT_DIR" ] && [ -f "$OUT_DIR/summary.txt" ]; then
    echo ""
    echo "================ SUMMARY ================"
    cat "$OUT_DIR/summary.txt"
    echo "========================================="
    echo "Send me: $OUT_DIR/stress_bundle.zip (or $OUT_DIR/report.json + any .wav files)"
fi
