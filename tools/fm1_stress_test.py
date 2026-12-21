#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 the Crescent project
"""Automated hardware performance/stress test, MIDI sweep, and USB audio capture tool for Crescent on FM-1.

Drives a connected M-VAVE FM-1 over USB MIDI using Crescent's full MIDI CC API (crescent/docs/MIDI.md) and
remote SysEx protocol (tools/fm1_remote.py + Crescent CAP telemetry), exercises all 30 oscillator engines
(24 Plaity, Sampler, Ringy, Riftia, Rains, Dryads, Tryads), all 14 active Master FX modes (including Tape
Delay, Ring Mod, Ringy, Dryads, Tryads, and SAP), and worst-case CPU combinations across dual FX, LFO,
Drone, Raintree, Marbly, Turing, Costeria, and live 30 FPS visualizers.

Records every scenario's stereo 44.1 kHz audio directly over the FM-1's USB audio input ("CRESCENT FM-1",
enabled via usb_audio_in = true) to per-scenario WAV files, analyzes BOTH L and R channels for silence,
clipping, saturation, DC offset, buffer dropouts (xruns), hard clicks, and fine crackles, reads per-scenario
peak Audio CPU % (`perf_cmax` via SysEx) and TIMER5 gap/late/lock high-water marks (`LG`), checks flash crash
history (`LH`) and debug stats (`LS`), writes report.json + summary.txt, and packages a ready-to-share
stress_bundle.zip (report + summary + flagged/high-CPU WAVs, or all WAVs with --zip-all).

Requirements:
  pip install mido python-rtmidi sounddevice numpy
  (Or run ./tools/run_stress.sh which bootstraps .venv automatically.)

Examples:
  # Run the default worst-case performance suite with USB audio capture & bundle zip (~75 s)
  ./tools/run_stress.sh

  # Run every oscillator, FX, modulator, and heavy combo
  ./tools/run_stress.sh --suite all

  # Bundle EVERY scenario's WAV into stress_bundle.zip (not just flagged/high-CPU ones)
  ./tools/run_stress.sh --zip-all

  # Compare against a prior run
  ./tools/run_stress.sh --baseline-dir stress_runs/<previous>
"""
import argparse
import contextlib
import json
import math
import os
import re
import struct
import subprocess
import sys
import time
import wave
import zipfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import fm1ports
import fm1_remote

# All 30 selectable oscillators (index == OSC_* enum in crescent/state.h; enum 28 is legacy OSC_PHYSICS_RAIN alias)
OSC_LIST = [
    (0, "virt_an"), (1, "wavshp"), (2, "fm"), (3, "grain"), (4, "wavtbl"),
    (5, "string"), (6, "swarm"), (7, "modal"), (8, "additive"), (9, "chord"),
    (10, "noise"), (11, "particle"), (12, "bass_drum"), (13, "snare_drum"), (14, "hi_hat"),
    (15, "speech"), (16, "va_vcf"), (17, "phase_dist"), (18, "wave_terrain"), (19, "string_machine"),
    (20, "chiptune"), (21, "six_op_1"), (22, "six_op_2"), (23, "six_op_3"), (24, "sampler"),
    (25, "ringy"), (26, "riftia"), (27, "rains"), (29, "dryads"), (30, "tryads"),
]

# All 14 active FX engines (index == FX_* enum in crescent/state.h; enum 8 is FX_NONE bypass)
FX_LIST = [
    (0, "distort"), (1, "cloudy_granular"), (2, "cloudy_stretch"), (3, "cloudy_loop"),
    (4, "cloudy_spectral"), (5, "beady"), (6, "ping_pong"), (7, "reverb"),
    (9, "tape_delay"), (10, "ring_mod"), (11, "ringy"), (12, "dryads"),
    (13, "tryads"), (14, "sap"),
]

# Crescent MIDI CC numbers (crescent/docs/MIDI.md & crescent/app.c midi_cc())
CC_LFO_DEPTH = 1
CC_PORTA = 5
CC_OSC_ALGO = 20
CC_OSC_K1, CC_OSC_K2, CC_OSC_K3, CC_OSC_K4 = 21, 22, 23, 24
CC_SAMPLER_INST = 25          # OSC_SAMPLER instrument / OSC_RINGS model (0=MODAL, 1=SYMPATH, 2=STRING, 3=FM)
CC_HOLD = 64
CC_LEGATO = 68
CC_ENV_S, CC_FLT_RESO, CC_ENV_R, CC_ENV_A, CC_FLT_CUTOFF, CC_ENV_D = 70, 71, 72, 73, 74, 75
CC_FLT_DRIVE, CC_FLT_ENV, CC_FLT_KEY, CC_FLT_TYPE, CC_ENV_SHAPE = 76, 77, 78, 79, 80
CC_LFO_SHAPE, CC_LFO_DEST, CC_LFO_K1, CC_LFO_K2, CC_LFO_K3, CC_LFO_EXTRA = 81, 82, 83, 84, 85, 86
CC_FX_ALGO, CC_FX_MIX, CC_FX_K1, CC_FX_K2, CC_REV_MIX, CC_FX_K3, CC_FX_K4 = 87, 88, 89, 90, 91, 92, 93
CC_FX_ALGO_PARAM, CC_FX_FREEZE = 94, 95
CC_REV_DECAY, CC_REV_LO, CC_REV_HI, CC_REV_WIDTH = 96, 97, 98, 99
CC_FX2_ALGO, CC_FX2_ALGO_PARAM, CC_FX2_FREEZE = 100, 101, 113
CC_ARP_MODE, CC_ARP_K1, CC_ARP_K2, CC_ARP_K3, CC_ARP_K4, CC_ARP_SEL = 102, 103, 104, 105, 106, 107
CC_SEQ_MODE, CC_SEQ_LEN, CC_SEQ_RATE, CC_TEMPO, CC_VOICE_MODE = 108, 109, 110, 111, 112
CC_ENV_MODE, CC_FX_ROUTE, CC_DRONE_BIAS = 114, 115, 116
CC_ALL_SOUND_OFF, CC_ALL_NOTES_OFF = 120, 123

# LFODEST_* enum values (crescent/state.h)
LFODEST_NONE = 0
LFODEST_CUTOFF = 1
LFODEST_OSCK1, LFODEST_OSCK2, LFODEST_OSCK3, LFODEST_OSCK4 = 2, 3, 4, 5
LFODEST_FXK1, LFODEST_FXK2, LFODEST_FXK3, LFODEST_FXK4 = 8, 9, 10, 11
LFODEST_FLT_RESO = 14
LFODEST_REV_DCY = 24

# Crescent SysEx header (crescent/preset.h & crescent/perf_cap.h)
CR_SX = [0x7D, 0x43, 0x52]
GLO_PERF_INDEX = 7  # GLO_ABOUT..GLO_LARGE_UI..GLO_PERF..GLO_VOICES


def sx_unpack7(src):
    out = bytearray()
    i, n = 0, len(src)
    while i < n:
        hi = src[i]
        i += 1
        chunk = min(7, n - i)
        for k in range(chunk):
            b = src[i + k] & 0x7F
            if hi & (1 << k):
                b |= 0x80
            out.append(b)
        i += chunk
    return bytes(out)


def parse_lg_timing(log_lines):
    """Parse `gap HHHHHHHH late HHHHHHHH tick HHHHHHHH` and `lock HHHHHHHH from HHHHHHHH` from LG output."""
    out = {}
    for ln in log_lines:
        m = re.match(r"gap\s+([0-9A-Fa-f]+)\s+late\s+([0-9A-Fa-f]+)\s+tick\s+([0-9A-Fa-f]+)", ln)
        if m:
            out["t5_gap_max_us"] = int(m.group(1), 16)
            out["t5_late"] = int(m.group(2), 16)
            out["t5_tick_max_us"] = int(m.group(3), 16)
        m2 = re.match(r"lock\s+([0-9A-Fa-f]+)\s+from\s+([0-9A-Fa-f]+)", ln)
        if m2:
            out["lock_max_us"] = int(m2.group(1), 16)
            out["lock_from"] = f"0x{int(m2.group(2), 16):08X}"
    return out


class AudioRecorder:
    """Stereo 44.1 kHz WAV recorder using sounddevice (preferred) or Linux arecord fallback."""

    def __init__(self, device=None, samplerate=44100, channels=2):
        self.device = device
        self.samplerate = samplerate
        self.channels = channels
        self.sd = None
        self.np = None
        self.stream_warnings = 0
        try:
            import sounddevice as sd
            import numpy as np
            self.sd = sd
            self.np = np
        except ImportError:
            pass

    def input_devices(self):
        return [(i, d) for i, d in enumerate(self.sd.query_devices()) if d["max_input_channels"] > 0]

    def describe_inputs(self):
        lines = [f"  {i}: {d['name']} ({d['max_input_channels']} in, {int(d['default_samplerate'])} Hz)"
                 for i, d in self.input_devices()]
        return "\n".join(lines) if lines else "  (none)"

    def resolve(self, required=True):
        """Pick and validate the FM-1 USB audio input device before the run starts."""
        if self.sd is None:
            if sys.platform.startswith("linux"):
                return self.device or "default"
            raise SystemExit("Recording needs sounddevice + numpy: .venv/bin/pip install sounddevice numpy")
        devs = self.sd.query_devices()
        dev = self.device
        if dev is None:
            for i, d in self.input_devices():
                if re.search(r"crescent|fm-?1", d["name"], re.I):
                    dev = i
                    break
            else:
                if required:
                    raise SystemExit(
                        "No Crescent / FM-1 USB audio input found.\n"
                        f"Available audio input devices:\n{self.describe_inputs()}\n"
                        "Check that the FM-1 is connected over USB (Crescent exposes 'CRESCENT FM-1' 44.1 kHz stereo),\n"
                        "pass --audio-device <index|substring> to pick another input, or pass --no-audio to skip capture."
                    )
                return None
        elif str(dev).isdigit():
            dev = int(dev)
            if dev >= len(devs):
                raise SystemExit(f"Audio device {dev} does not exist. Input devices:\n{self.describe_inputs()}")
        else:
            matches = [i for i, d in self.input_devices() if str(dev).lower() in d["name"].lower()]
            if not matches:
                raise SystemExit(f"No audio input device matches '{dev}'. Input devices:\n{self.describe_inputs()}")
            dev = matches[0]
        info = devs[dev]
        if info["max_input_channels"] < 1:
            raise SystemExit(f"Audio device {dev} ('{info['name']}') has no input channels. Input devices:\n"
                             f"{self.describe_inputs()}")
        self.channels = min(self.channels, info["max_input_channels"])
        try:
            self.sd.check_input_settings(device=dev, channels=self.channels, dtype="int16",
                                         samplerate=self.samplerate)
        except Exception:
            self.samplerate = int(info["default_samplerate"])
        self.device = dev
        return f"{dev}: {info['name']} ({self.channels} ch, {self.samplerate} Hz)"

    def __enter__(self):
        self._frames = None
        self._stream = None
        self.stream_warnings = 0
        if self.sd is not None:
            def cb(indata, _frames, _time_info, status):
                if status:
                    self.stream_warnings += 1
                    print(f"  [usb-audio] {status}", file=sys.stderr)
                buf = self._frames
                if buf is not None:
                    buf.append(indata.copy())

            self._stream = self.sd.InputStream(device=self.device, samplerate=self.samplerate,
                                               channels=self.channels, dtype="int16",
                                               blocksize=1024, callback=cb)
            self._stream.start()
            time.sleep(0.20)  # let USB audio stream settle and speaker mute latch before scenario 1
        return self

    def __exit__(self, exc_type, exc, tb):
        self._frames = None
        stream = self._stream
        self._stream = None
        if stream is not None:
            import threading

            def _close():
                try:
                    stream.abort()
                except Exception:
                    pass
                try:
                    stream.close()
                except Exception:
                    pass

            t = threading.Thread(target=_close, daemon=True)
            t.start()
            t.join(timeout=2.0)
            if t.is_alive():
                print("  [usb-audio] stream close timed out (2s) — continuing", file=sys.stderr, flush=True)

    def record_during(self, wav_path, fn):
        if self.sd is not None:
            if self._stream is not None:
                frames = []
                self._frames = frames
                try:
                    fn()
                finally:
                    self._frames = None
            else:
                frames = []

                def cb(indata, _frames, _time_info, status):
                    if status:
                        self.stream_warnings += 1
                        print(f"  [usb-audio] {status}", file=sys.stderr)
                    frames.append(indata.copy())

                with self.sd.InputStream(device=self.device, samplerate=self.samplerate,
                                         channels=self.channels, dtype="int16",
                                         blocksize=1024, callback=cb):
                    fn()
            data = self.np.concatenate(frames, axis=0) if frames else self.np.zeros((0, self.channels), dtype="int16")
            with wave.open(wav_path, "wb") as wf:
                wf.setnchannels(self.channels)
                wf.setsampwidth(2)
                wf.setframerate(self.samplerate)
                wf.writeframes(data.tobytes())
            return True

        cmd = ["arecord", "-q", "-f", "S16_LE", "-r", str(self.samplerate), "-c", str(self.channels)]
        if self.device:
            cmd += ["-D", str(self.device)]
        cmd.append(wav_path)
        proc = subprocess.Popen(cmd)
        try:
            fn()
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
        return os.path.exists(wav_path)


def _analyze_channel(samples_f, sr):
    """Analyze one normalized float channel (-1..+1) for RMS, peak, saturation, dropouts, clicks, and crackles."""
    n = len(samples_f)
    if n < 256:
        return None
    try:
        import numpy as np
        arr = samples_f if isinstance(samples_f, np.ndarray) else np.asarray(samples_f, dtype=np.float32)
        abs_a = np.abs(arr)
        rms = float(np.sqrt(np.mean(arr * arr)))
        peak = float(np.max(abs_a))
        dc = float(np.mean(arr))
        clip_samples = int(np.sum(abs_a >= (32760.0 / 32768.0)))
        near_clip_pct = round(100.0 * float(np.mean(abs_a >= (29500.0 / 32768.0))), 2)

        win = 256
        n_blk = n // win
        blocks = arr[:n_blk * win].reshape(n_blk, win)
        blk_rms = np.sqrt(np.mean(blocks * blocks, axis=1))
        diffs = np.abs(np.diff(blocks, axis=1))
        avg_d = np.mean(diffs, axis=1) + 1e-5
        max_d = np.max(diffs, axis=1)
        max_step_jump = round(float(np.max(max_d)), 4) if len(max_d) else 0.0

        # Hard clicks (xrun buffer tears / big step discontinuities)
        click_mask = (blk_rms > 0.015) & (max_d > 0.38) & (max_d > avg_d * 10.5)
        click_idx = np.nonzero(click_mask)[0]
        click_events = [round(1000.0 * int(i) * win / sr, 1) for i in click_idx]

        # Finer crackles (high-crest impulses in active audio that aren't necessarily full-scale)
        crackle_mask = (blk_rms > 0.015) & (max_d > 0.18) & (max_d > avg_d * 9.0) & (~click_mask)
        crackle_blocks = int(np.sum(crackle_mask))

        # Mid-audio near-zero dropouts (>= 48 samples <= 2 LSB after 50 ms once audio is active)
        near_zero = abs_a <= (2.5 / 32768.0)
        dropout_events = []
        active_seen = False
        zero_run = 0
        zero_start = 0
        nz_list = near_zero.tolist()
        for bi in range(n_blk):
            brms = float(blk_rms[bi])
            if brms > 0.01:
                active_seen = True
            base = bi * win
            for j in range(win):
                if nz_list[base + j]:
                    if zero_run == 0:
                        zero_start = base + j
                    zero_run += 1
                else:
                    if active_seen and zero_run >= 48 and zero_start > sr // 20 and brms > 0.008:
                        dropout_events.append({
                            "at_ms": round(1000.0 * zero_start / sr, 1),
                            "len_ms": round(1000.0 * zero_run / sr, 1),
                        })
                    zero_run = 0

        n_slices = 8
        sl_len = max(1, n // n_slices)
        rms_env_db = []
        for k in range(n_slices):
            seg = arr[k * sl_len:(k + 1) * sl_len]
            if len(seg):
                sv = float(np.sqrt(np.mean(seg * seg)))
                rms_env_db.append(round(20.0 * math.log10(max(sv, 1e-7)), 1))
    except ImportError:
        sq_sum = 0.0
        peak = 0.0
        dc_sum = 0.0
        clip_samples = 0
        near_clip = 0
        for fs in samples_f:
            a = abs(fs)
            if a > peak:
                peak = a
            if a >= (32760.0 / 32768.0):
                clip_samples += 1
            if a >= (29500.0 / 32768.0):
                near_clip += 1
            sq_sum += fs * fs
            dc_sum += fs
        rms = math.sqrt(sq_sum / n)
        dc = dc_sum / n
        near_clip_pct = round(100.0 * near_clip / n, 2)
        dropout_events, click_events, crackle_blocks = [], [], 0
        zero_run, zero_start, active_seen = 0, 0, False
        max_step_jump = 0.0
        win = 256
        for i in range(0, n - win, win):
            blk = samples_f[i:i + win]
            brms = math.sqrt(sum(x * x for x in blk) / win)
            if brms > 0.01:
                active_seen = True
            diffs = [abs(blk[j] - blk[j - 1]) for j in range(1, win)]
            avg_d = sum(diffs) / len(diffs) + 1e-5
            max_d = max(diffs)
            if max_d > max_step_jump:
                max_step_jump = round(max_d, 4)
            if brms > 0.015 and max_d > 0.38 and max_d > avg_d * 10.5:
                click_events.append(round(1000.0 * i / sr, 1))
            elif brms > 0.015 and max_d > 0.18 and max_d > avg_d * 9.0:
                crackle_blocks += 1
            for j, x in enumerate(blk):
                if abs(x) <= (2.5 / 32768.0):
                    if zero_run == 0:
                        zero_start = i + j
                    zero_run += 1
                else:
                    if active_seen and zero_run >= 48 and zero_start > sr // 20 and brms > 0.008:
                        dropout_events.append({
                            "at_ms": round(1000.0 * zero_start / sr, 1),
                            "len_ms": round(1000.0 * zero_run / sr, 1),
                        })
                    zero_run = 0
        n_slices = 8
        sl_len = max(1, n // n_slices)
        rms_env_db = []
        for k in range(n_slices):
            seg = samples_f[k * sl_len:(k + 1) * sl_len]
            if seg:
                sv = math.sqrt(sum(x * x for x in seg) / len(seg))
                rms_env_db.append(round(20.0 * math.log10(max(sv, 1e-7)), 1))

    return {
        "rms_db": round(20.0 * math.log10(max(rms, 1e-7)), 2),
        "peak_db": round(20.0 * math.log10(max(peak, 1e-7)), 2),
        "dc_offset": round(dc, 4),
        "clip_samples": clip_samples,
        "near_clip_pct": near_clip_pct,
        "dropouts": len(dropout_events),
        "clicks": len(click_events),
        "crackles": crackle_blocks,
        "max_step_jump": max_step_jump,
        "rms_env_db": rms_env_db,
        "dropout_events": dropout_events[:10],
        "click_events_ms": click_events[:10],
    }


def analyze_wav(wav_path):
    """Analyze a 16-bit PCM WAV (mono or stereo) across both L and R channels."""
    with wave.open(wav_path, "rb") as wf:
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        sr = wf.getframerate()
        nframes = wf.getnframes()
        raw = wf.readframes(nframes)
    if sw != 2 or nframes < 256:
        return {"error": f"unsupported or too short WAV ({sw}B, {nframes} frames)"}

    try:
        import numpy as np
        data = np.frombuffer(raw, dtype="<i2").reshape(nframes, ch).astype(np.float32) * (1.0 / 32768.0)
        left = data[:, 0]
        right = data[:, 1] if ch >= 2 else None
    except ImportError:
        samples = struct.unpack(f"<{nframes * ch}h", raw)
        scale = 1.0 / 32768.0
        left = [s * scale for s in samples[0::ch]]
        right = [s * scale for s in samples[1::ch]] if ch >= 2 else None

    ml = _analyze_channel(left, sr)
    mr = _analyze_channel(right, sr) if right is not None else ml

    rms_db = round(max(ml["rms_db"], mr["rms_db"]), 2)
    peak_db = round(max(ml["peak_db"], mr["peak_db"]), 2)
    clip_samples = ml["clip_samples"] + (mr["clip_samples"] if right is not None else 0)
    near_clip_pct = max(ml["near_clip_pct"], mr["near_clip_pct"])
    dropouts = max(ml["dropouts"], mr["dropouts"])
    clicks = max(ml["clicks"], mr["clicks"])
    crackles = max(ml["crackles"], mr["crackles"])
    max_step_jump = max(ml["max_step_jump"], mr["max_step_jump"])
    dc_offset = ml["dc_offset"] if abs(ml["dc_offset"]) >= abs(mr["dc_offset"]) else mr["dc_offset"]

    warnings = []
    if rms_db < -55.0:
        warnings.append("near-silent")
    if right is not None and rms_db > -40.0 and abs(ml["rms_db"] - mr["rms_db"]) > 18.0:
        warnings.append(f"lr-imbalance({ml['rms_db']:.0f}/{mr['rms_db']:.0f}dB)")
    if clip_samples > max(64, nframes // 200):
        warnings.append(f"clipping({clip_samples})")
    elif near_clip_pct > 5.0:
        warnings.append(f"hot-sat({near_clip_pct:.1f}%)")
    if dropouts > 0:
        warnings.append(f"dropouts({dropouts})")
    if clicks > 3:
        warnings.append(f"clicks({clicks})")
    if crackles > 12:
        warnings.append(f"crackles({crackles})")
    if abs(dc_offset) > 0.05:
        warnings.append(f"dc({dc_offset:+.3f})")

    out = {
        "duration_s": round(nframes / sr, 2),
        "channels": ch,
        "samplerate": sr,
        "rms_db": rms_db,
        "rms_l_db": ml["rms_db"],
        "rms_r_db": mr["rms_db"],
        "peak_db": peak_db,
        "clip_samples": clip_samples,
        "near_clip_pct": near_clip_pct,
        "dropouts": dropouts,
        "clicks": clicks,
        "crackles": crackles,
        "max_step_jump": max_step_jump,
        "dc_offset": dc_offset,
        "rms_env_db": ml["rms_env_db"],
        "warnings": warnings,
    }
    if ml["dropout_events"] or mr["dropout_events"]:
        out["dropout_events"] = (ml["dropout_events"] or mr["dropout_events"])[:10]
    if ml["click_events_ms"] or mr["click_events_ms"]:
        out["click_events_ms"] = (ml["click_events_ms"] or mr["click_events_ms"])[:10]
    return out


def compare_reports(cur, base):
    """Compare two scenario metric dicts and report notable audio/CPU regressions."""
    diffs = []
    for name, m in cur.items():
        if name not in base or "error" in m or "error" in base[name]:
            continue
        b = base[name]
        flags = []
        if "rms_db" in m and "rms_db" in b and abs(m["rms_db"] - b["rms_db"]) > 3.0:
            flags.append(f"RMS {m['rms_db'] - b['rms_db']:+.1f} dB")
        if m.get("dropouts", 0) > b.get("dropouts", 0):
            flags.append(f"+{m['dropouts'] - b['dropouts']} dropouts")
        if m.get("clicks", 0) - b.get("clicks", 0) > 2:
            flags.append(f"+{m['clicks'] - b['clicks']} clicks")
        if m.get("crackles", 0) - b.get("crackles", 0) > 6:
            flags.append(f"+{m['crackles'] - b['crackles']} crackles")
        if m.get("peak_cpu_pct") is not None and b.get("peak_cpu_pct") is not None:
            d_cpu = m["peak_cpu_pct"] - b["peak_cpu_pct"]
            if d_cpu >= 5:
                flags.append(f"CPU {d_cpu:+d}% ({b['peak_cpu_pct']}->{m['peak_cpu_pct']}%)")
        if flags:
            diffs.append((name, ", ".join(flags)))
    return diffs


class CrescentDriver:
    def __init__(self, port=None, channel=0):
        import mido
        self.mido = mido
        self.inp, self.out, self.name = fm1ports.connect(port, mido=mido)
        self.ch = channel
        self._sx_seq = 1
        self._btn = 0
        self.build_hex = None
        self.perf_reset_ready = False

    def cc(self, num, val):
        self.out.send(self.mido.Message("control_change", channel=self.ch,
                                        control=int(num), value=max(0, min(127, int(val)))))

    def pc(self, prog):
        self.out.send(self.mido.Message("program_change", channel=self.ch,
                                        program=max(0, min(127, int(prog)))))

    def note_on(self, note, vel=100):
        self.out.send(self.mido.Message("note_on", channel=self.ch, note=int(note), velocity=int(vel)))

    def note_off(self, note):
        self.out.send(self.mido.Message("note_off", channel=self.ch, note=int(note), velocity=0))

    def panic(self):
        self.cc(CC_ALL_SOUND_OFF, 0)
        time.sleep(0.06)

    def tap_btn(self, name):
        bit = 1 << fm1_remote.BTN.index(name.upper())
        self._btn |= bit
        self.out.send(self.mido.Message("sysex", data=fm1_remote.LC + [1, self._btn & 0x7F, (self._btn >> 7) & 0x7F]))
        time.sleep(0.06)
        self._btn &= ~bit
        self.out.send(self.mido.Message("sysex", data=fm1_remote.LC + [1, self._btn & 0x7F, (self._btn >> 7) & 0x7F]))
        time.sleep(0.03)

    def turn_enc(self, name, clicks):
        idx = fm1_remote.ENC.index(name.upper())
        n = int(clicks)
        while n:
            step = max(-63, min(63, n))
            self.out.send(self.mido.Message("sysex", data=fm1_remote.LC + [3, idx, 64 + step]))
            n -= step
        time.sleep(0.04)

    def query_crescent_sysex(self, cmd, body=b"", secs=0.8):
        seq = self._sx_seq & 0x7F
        self._sx_seq = (self._sx_seq + 1) & 0x7F
        # Drain pending messages first
        for _ in self.inp.iter_pending():
            pass
        # Pack body if non-empty
        packed = []
        i = 0
        while i < len(body):
            chunk = body[i:i + 7]
            hi = 0
            for k, b in enumerate(chunk):
                if b & 0x80:
                    hi |= 1 << k
            packed.append(hi)
            packed.extend(b & 0x7F for b in chunk)
            i += 7
        self.out.send(self.mido.Message("sysex", data=CR_SX + [cmd & 0x7F, seq] + packed))
        want_cmd = (cmd | 0x40) & 0x7F
        t0 = time.time()
        while time.time() - t0 < secs:
            for m in self.inp.iter_pending():
                if (m.type == "sysex" and len(m.data) >= 5 and
                        list(m.data[:3]) == CR_SX and m.data[3] == want_cmd and m.data[4] == seq):
                    return sx_unpack7(bytes(m.data[5:]))
            time.sleep(0.005)
        return None

    def read_perf_telemetry(self):
        """Read FM1B_BUILD, peak Audio CPU %, per-core C1/C2 peaks, and audio xruns via CAP_STOP (0x0B)."""
        rep = self.query_crescent_sysex(0x0B)
        if rep and len(rep) >= 17:
            build = struct.unpack_from("<I", rep, 12)[0]
            self.build_hex = f"{build:08X}"
            out = {"build": self.build_hex, "peak_cpu_pct": int(rep[16])}
            if len(rep) >= 21:
                out["c1_cpu_pct"] = int(rep[17])
                out["c2_cpu_pct"] = int(rep[18])
                out["xruns"] = int(struct.unpack_from("<H", rep, 19)[0])
            return out
        return {}

    def init_perf_monitor(self):
        """Navigate GLO cursor to GLO_PERF once so reset_peak_cpu() works cleanly before every scenario."""
        rep = self.query_crescent_sysex(0x0A)  # CAP_START -> reads exact screen & glo_item
        self.query_crescent_sysex(0x0B)        # CAP_STOP immediately so live capture doesn't stream
        if not rep or len(rep) < 8:
            return False
        build = struct.unpack_from("<I", rep, 1)[0]
        self.build_hex = f"{build:08X}"
        glo_item = int(rep[7])
        self.tap_btn("GLO")
        delta = GLO_PERF_INDEX - glo_item
        if delta != 0:
            self.turn_enc("PRESET", delta)
        # Verify we landed on GLO_PERF (6)
        rep2 = self.query_crescent_sysex(0x0A)
        self.query_crescent_sysex(0x0B)
        if rep2 and len(rep2) >= 8 and int(rep2[7]) == GLO_PERF_INDEX:
            self.perf_reset_ready = True
            return True
        return False

    def reset_peak_cpu(self, active_screen="GLO"):
        """Reset `perf_cmax` via GLO->PERF SELECT turn, then switch to active_screen for realistic UI load."""
        if self.perf_reset_ready:
            self.tap_btn("GLO")
            self.turn_enc("SELECT", 1)  # GLO_PERF: perf_cmax = 0
            if active_screen and active_screen.upper() != "GLO":
                self.tap_btn(active_screen)
        elif active_screen:
            self.tap_btn(active_screen)

    def reset_baseline_patch(self):
        """Put Crescent into a known clean starting state via MIDI CC."""
        self.panic()
        self.cc(CC_SEQ_MODE, 0)       # KEYS
        self.cc(CC_ARP_MODE, 0)       # ARP OFF
        self.cc(CC_VOICE_MODE, 0)     # POLY x4
        self.cc(CC_TEMPO, 40)         # 120 BPM
        self.cc(CC_HOLD, 0)
        self.cc(CC_LEGATO, 0)
        self.cc(CC_PORTA, 0)
        self.cc(CC_ENV_MODE, 0)       # ADSR
        self.cc(CC_FX_ROUTE, 0)       # SERIES
        self.cc(CC_FLT_TYPE, 0)       # LP 12
        self.cc(CC_FLT_CUTOFF, 127)   # 18 kHz open
        self.cc(CC_FLT_RESO, 0)
        self.cc(CC_FLT_DRIVE, 0)
        self.cc(CC_FLT_ENV, 64)       # bipolar center = 0% (NOT 0 = -100%!)
        self.cc(CC_FLT_KEY, 0)
        self.cc(CC_ENV_A, 10)         # short attack
        self.cc(CC_ENV_D, 70)
        self.cc(CC_ENV_S, 100)        # high sustain for stress tests
        self.cc(CC_ENV_R, 50)
        self.cc(CC_ENV_SHAPE, 64)     # linear
        self.cc(CC_LFO_SHAPE, 0)      # Triangle
        self.cc(CC_LFO_DEST, 0)       # LFO OFF
        self.cc(CC_LFO_DEPTH, 0)
        self.cc(CC_FX_ALGO, 8)        # FX1 NONE (bypass)
        self.cc(CC_FX_MIX, 0)
        self.cc(CC_FX_FREEZE, 0)
        self.cc(CC_FX2_ALGO, 8)       # FX2 NONE (bypass)
        self.cc(CC_FX2_FREEZE, 0)
        self.cc(CC_REV_MIX, 0)
        self.cc(CC_OSC_K1, 64)
        self.cc(CC_OSC_K2, 64)
        self.cc(CC_OSC_K3, 48)
        self.cc(CC_OSC_K4, 48)
        time.sleep(0.06)

    def play_chord_sweep(self, notes, duration_s, mod_cc_list=(), restrike_s=0.0):
        """Hold a chord (optionally re-striking percussive/modal engines) while sweeping CCs."""
        for n in notes:
            self.note_on(n, 105)
        steps = max(1, int(duration_s * 20))
        t0 = time.time()
        last_strike = t0
        for i in range(steps):
            now = time.time()
            if restrike_s > 0.0 and (now - last_strike) >= restrike_s:
                for n in notes:
                    self.note_off(n)
                time.sleep(0.02)
                for n in notes:
                    self.note_on(n, 105)
                last_strike = time.time()
            phase = i / max(1, steps - 1)
            tri = 1.0 - abs(2.0 * phase - 1.0)
            for idx, cc_num in enumerate(mod_cc_list):
                v = int((0.15 + 0.75 * (tri if idx % 2 == 0 else (1.0 - tri))) * 127)
                self.cc(cc_num, v)
            target = t0 + (i + 1) * (duration_s / steps)
            dt = target - time.time()
            if dt > 0:
                time.sleep(dt)
        for n in notes:
            self.note_off(n)
        time.sleep(0.18)

    def query_sysex(self, head, secs=1.2, until=None):
        for _ in self.inp.iter_pending():
            pass
        self.out.send(self.mido.Message("sysex", data=head))
        got, t = [], time.time()
        while time.time() - t < secs:
            for m in self.inp.iter_pending():
                if m.type == "sysex" and list(m.data[:3]) == head[:3]:
                    got.append(bytes(m.data[3:]))
                    if until and until(got[-1]):
                        return got
            time.sleep(0.008)
        return got

    def read_crashes_and_stats(self):
        c_frames = self.query_sysex(fm1_remote.LH, 1.5, until=lambda b: b.startswith(b"end "))
        crashes, c_end = fm1_remote.parse_crash_frames(c_frames)
        s_frames = self.query_sysex(fm1_remote.LS, 1.5, until=lambda b: b.startswith(b"end "))
        stats, s_end = fm1_remote.parse_stats_frames(s_frames)
        return (crashes, c_end), (stats, s_end)

    def read_log(self):
        frames = self.query_sysex(fm1_remote.LG, 0.8, until=lambda b: b == b"end")
        return [b.decode("latin1").strip() for b in frames if b and b != b"end"]


def _set_fx1(drv, algo, mix=95, k=(64, 76, 88, 72), algo_param=None, freeze=0):
    drv.cc(CC_FX_ALGO, algo)
    drv.cc(CC_FX_MIX, mix)
    drv.cc(CC_FX_K1, k[0])
    drv.cc(CC_FX_K2, k[1])
    drv.cc(CC_FX_K3, k[2])
    drv.cc(CC_FX_K4, k[3])
    if algo_param is not None:
        drv.cc(CC_FX_ALGO_PARAM, algo_param)
    drv.cc(CC_FX_FREEZE, 127 if freeze else 0)


def _set_fx2(drv, algo, mix=85, k=(96, 56, 64, 100), algo_param=None, freeze=0):
    drv.cc(CC_FX2_ALGO, algo)
    drv.cc(CC_REV_MIX, mix)
    drv.cc(CC_REV_DECAY, k[0])
    drv.cc(CC_REV_LO, k[1])
    drv.cc(CC_REV_HI, k[2])
    drv.cc(CC_REV_WIDTH, k[3])
    if algo_param is not None:
        drv.cc(CC_FX2_ALGO_PARAM, algo_param)
    drv.cc(CC_FX2_FREEZE, 127 if freeze else 0)


def _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=95, k2=0, k3=64, depth=85):
    drv.cc(CC_LFO_SHAPE, shape)
    drv.cc(CC_LFO_DEST, dest)
    drv.cc(CC_LFO_K1, k1)
    drv.cc(CC_LFO_K2, k2)
    drv.cc(CC_LFO_K3, k3)
    drv.cc(CC_LFO_DEPTH, depth)


def _set_drone(drv, dest=LFODEST_OSCK1, div=0, dejavu=40, bias=64, depth=85, length=16):
    drv.cc(CC_ARP_MODE, 5)          # ARP_DRONE
    drv.cc(CC_ARP_K3, dest)         # DRONE DEST
    drv.cc(CC_ARP_K1, div)          # 16th note rate
    drv.cc(CC_ARP_K2, dejavu)
    drv.cc(CC_DRONE_BIAS, bias)
    drv.cc(CC_ARP_K4, depth)
    drv.cc(CC_ARP_SEL, length)


def build_scenarios(suite):
    """Return a list of (name, active_screen, setup(drv), play(drv)) test scenarios.

    active_screen is shown during playback so real 30 FPS LCD visualizers + SPI DMA run concurrently
    with audio rendering (matching real-world hardware load).
    """
    chord4 = [60, 64, 67, 71]
    chord4_low = [48, 55, 60, 64]
    scenarios = []

    if suite in ("all", "osc"):
        for idx, oname in OSC_LIST:
            def make_osc(i=idx, nm=oname):
                def setup(drv):
                    drv.reset_baseline_patch()
                    drv.pc(i)
                    time.sleep(0.08)
                    if i == 25:  # Ringy -> Sympath (heaviest)
                        drv.cc(CC_SAMPLER_INST, 1)
                        time.sleep(0.06)
                    elif i == 27:  # Rains -> high FLOW
                        drv.cc(CC_OSC_K4, 115)
                    elif i in (29, 30):  # Dryads / Tryads -> hot coupled feedback
                        drv.cc(CC_OSC_K1, 88)
                        drv.cc(CC_OSC_K2, 92)
                        drv.cc(CC_OSC_K3, 72)
                        drv.cc(CC_OSC_K4, 70)

                def play(drv):
                    restrike = 0.55 if i in (7, 12, 13, 14, 25) else 0.0
                    drv.play_chord_sweep(chord4, 1.6, (CC_OSC_K1, CC_OSC_K2, CC_OSC_K3, CC_OSC_K4),
                                         restrike_s=restrike)
                return setup, play
            s, p = make_osc()
            scenarios.append((f"osc_{idx:02d}_{oname}", "SEL", s, p))

    if suite in ("all", "fx"):
        for idx, fname in FX_LIST:
            def make_fx(i=idx):
                def setup(drv):
                    drv.reset_baseline_patch()
                    drv.pc(6)  # Plaity Swarm (rich harmonic source)
                    time.sleep(0.08)
                    ap = 1 if i == 11 else (4 if i == 14 else (4 if i == 0 else (1 if i == 10 else 76)))
                    _set_fx1(drv, i, mix=95, k=(72, 78, 86, 70), algo_param=ap)
                    _set_fx2(drv, 7, mix=50, k=(85, 50, 56, 96))  # Reverb tail
                    time.sleep(0.05)

                def play(drv):
                    drv.play_chord_sweep(chord4, 2.2, (CC_FX_K1, CC_FX_K2, CC_FX_K3, CC_FX_K4))
                return setup, play
            s, p = make_fx()
            scenarios.append((f"fx_{idx:02d}_{fname}", "FX", s, p))

    if suite in ("all", "heavy", "mod"):
        # 1. Exact user repro: Raintree + Plaity Modal + Ringy Sympath FX + Reverb
        def s01(drv):
            drv.reset_baseline_patch()
            drv.pc(7)  # Plaity Modal (3v cap)
            time.sleep(0.08)
            drv.cc(CC_FLT_TYPE, 1)  # LP24
            drv.cc(CC_FLT_CUTOFF, 92)
            drv.cc(CC_FLT_RESO, 68)
            drv.cc(CC_FLT_DRIVE, 55)
            drv.cc(CC_FLT_ENV, 96)
            _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=90, depth=80)
            drv.cc(CC_ARP_MODE, 3)  # Raintree
            drv.cc(CC_ARP_SEL, 4)   # Lightning Coral
            time.sleep(0.10)
            drv.cc(CC_ARP_K1, 118)
            drv.cc(CC_ARP_K2, 64)
            drv.cc(CC_ARP_K3, 105)
            drv.cc(CC_ARP_K4, 75)
            _set_fx1(drv, 11, mix=95, k=(76, 80, 88, 70), algo_param=1)  # Ringy Sympath
            _set_fx2(drv, 7, mix=85, k=(100, 52, 60, 108))               # Reverb
            time.sleep(0.05)

        def p01(drv):
            for n in chord4:
                drv.note_on(n, 105)
            time.sleep(3.2)
            for n in chord4:
                drv.note_off(n)
            time.sleep(0.20)
        scenarios.append(("heavy_01_modal_raintree_ringy_sympath_rev", "ARP", s01, p01))

        # 2. Six-Op 1 + LP24 + LFO + Drone + Cloudy Spectral + Reverb
        def s02(drv):
            drv.reset_baseline_patch()
            drv.pc(21)  # Six-Op 1
            time.sleep(0.08)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 88)
            drv.cc(CC_FLT_RESO, 72)
            drv.cc(CC_FLT_DRIVE, 60)
            drv.cc(CC_FLT_ENV, 100)
            drv.cc(CC_FLT_KEY, 64)
            _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=95, depth=90)
            _set_drone(drv, dest=LFODEST_OSCK1, div=0, depth=85)
            _set_fx1(drv, 4, mix=100, k=(64, 80, 96, 80), algo_param=76)  # Cloudy Spectral +12st
            _set_fx2(drv, 7, mix=90, k=(102, 56, 62, 112))
            time.sleep(0.05)
        scenarios.append(("heavy_02_sixop1_lp24_lfo_drone_spectral_rev", "SEL", s02,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K1, CC_FLT_CUTOFF, CC_FX_K1, CC_REV_DECAY))))

        # 3. Swarm (4v) + Comb (-reso) + Vactrol Gate + LFO + Drone + Cloudy Granular + Reverb
        def s03(drv):
            drv.reset_baseline_patch()
            drv.pc(6)  # Swarm
            time.sleep(0.08)
            drv.cc(CC_ENV_MODE, 1)   # GATE (vactrol)
            drv.cc(CC_ENV_A, 12)     # rise
            drv.cc(CC_ENV_D, 85)     # fall
            drv.cc(CC_ENV_S, 60)     # hold
            drv.cc(CC_ENV_R, 100)    # ring
            drv.cc(CC_FLT_TYPE, 5)   # COMB
            drv.cc(CC_FLT_CUTOFF, 80)
            drv.cc(CC_FLT_RESO, 12)  # strong negative comb reso
            drv.cc(CC_FLT_DRIVE, 65)
            drv.cc(CC_FLT_ENV, 105)
            _set_lfo(drv, shape=3, dest=LFODEST_CUTOFF, k1=0, k2=40, depth=85)  # Warbly LFO
            _set_drone(drv, dest=LFODEST_FLT_RESO, div=0, depth=75)
            _set_fx1(drv, 1, mix=100, k=(64, 84, 96, 82), algo_param=76)  # Cloudy Granular
            _set_fx2(drv, 7, mix=90, k=(100, 52, 60, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_03_swarm_comb_gate_granular_rev", "EDIT", s03,
                          lambda d: d.play_chord_sweep(chord4, 2.6, (CC_OSC_K2, CC_FLT_CUTOFF, CC_FX_K1, CC_FX_K3),
                                                       restrike_s=0.65)))

        # 4. Chord (4v) + LP24 + Cloudy Stretch + SAP (BURL)
        def s04(drv):
            drv.reset_baseline_patch()
            drv.pc(9)  # Chord
            time.sleep(0.08)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 90)
            drv.cc(CC_FLT_RESO, 65)
            drv.cc(CC_FLT_DRIVE, 50)
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK2, k1=88, depth=85)
            _set_fx1(drv, 2, mix=100, k=(64, 82, 92, 78), algo_param=76)  # Cloudy Stretch
            _set_fx2(drv, 14, mix=90, k=(84, 92, 86, 78), algo_param=4)   # SAP BURL
            time.sleep(0.05)
        scenarios.append(("heavy_04_chord_lp24_stretch_sap_burl", "FX", s04,
                          lambda d: d.play_chord_sweep(chord4, 2.6, (CC_OSC_K1, CC_FX_K1, CC_REV_DECAY, CC_REV_WIDTH))))

        # 5. String (3v) + LP24 + Beady + Tape Delay
        def s05(drv):
            drv.reset_baseline_patch()
            drv.pc(5)  # Plaity String
            time.sleep(0.08)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 94)
            drv.cc(CC_FLT_RESO, 60)
            drv.cc(CC_FLT_DRIVE, 50)
            _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=85, depth=80)
            _set_fx1(drv, 5, mix=95, k=(56, 78, 92, 82), algo_param=76)  # Beady
            _set_fx2(drv, 9, mix=85, k=(64, 95, 88, 72), algo_param=90)  # Tape Delay
            time.sleep(0.05)
        scenarios.append(("heavy_05_string_3v_beady_tapedelay", "HOME", s05,
                          lambda d: d.play_chord_sweep(chord4, 2.6, (CC_OSC_K1, CC_FX_K2, CC_REV_DECAY), restrike_s=0.6)))

        # 6. Sampler (4v) + LP24 + Cloudy Spectral + Reverb
        def s06(drv):
            drv.reset_baseline_patch()
            drv.pc(24)  # Sampler
            time.sleep(0.08)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 90)
            drv.cc(CC_FLT_RESO, 65)
            drv.cc(CC_FLT_DRIVE, 55)
            _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=92, depth=85)
            _set_fx1(drv, 4, mix=95, k=(64, 82, 96, 80), algo_param=76)  # Cloudy Spectral
            _set_fx2(drv, 7, mix=90, k=(100, 54, 62, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_06_sampler_4v_spectral_rev", "SEL", s06,
                          lambda d: d.play_chord_sweep(chord4, 2.6, (CC_FLT_CUTOFF, CC_FX_K1, CC_FX_K2))))

        # 7. Ringy Sympath OSC (3v) + LP24 + Cloudy Spectral + Reverb
        def s07(drv):
            drv.reset_baseline_patch()
            drv.pc(25)  # OSC_RINGS
            time.sleep(0.08)
            drv.cc(CC_SAMPLER_INST, 1)  # SYMPATH
            time.sleep(0.06)
            drv.cc(CC_OSC_K1, 74)
            drv.cc(CC_OSC_K2, 82)
            drv.cc(CC_OSC_K3, 24)  # low damp = long ring
            drv.cc(CC_OSC_K4, 64)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 96)
            drv.cc(CC_FLT_RESO, 60)
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK1, k1=84, depth=75)
            _set_fx1(drv, 4, mix=95, k=(64, 80, 94, 78), algo_param=76)  # Cloudy Spectral
            _set_fx2(drv, 7, mix=88, k=(100, 52, 60, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_07_ringy_sympath_osc_spectral_rev", "SEL", s07,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K1, CC_OSC_K2, CC_FX_K1), restrike_s=0.65)))

        # 8. Ringy String OSC (3v) + Ringy Sympath FX + Reverb + Drone
        def s08(drv):
            drv.reset_baseline_patch()
            drv.pc(25)
            time.sleep(0.08)
            drv.cc(CC_SAMPLER_INST, 2)  # STRING
            time.sleep(0.06)
            drv.cc(CC_OSC_K1, 70)
            drv.cc(CC_OSC_K2, 80)
            drv.cc(CC_OSC_K3, 25)
            _set_drone(drv, dest=LFODEST_FXK1, div=0, depth=80)
            _set_fx1(drv, 11, mix=95, k=(76, 82, 88, 72), algo_param=1)  # FX_RINGS SYMPATH
            _set_fx2(drv, 7, mix=85, k=(98, 52, 60, 108))
            time.sleep(0.05)
        scenarios.append(("heavy_08_ringy_string_osc_ringy_fx_rev", "FX", s08,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K2, CC_FX_K2, CC_FX_K3), restrike_s=0.6)))

        # 9. Rains (FLOW 100%, 4v chord) + SEL 3D viz + SAP (BURL) + Reverb
        def s09(drv):
            drv.reset_baseline_patch()
            drv.pc(27)  # OSC_RAINS
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 88)   # TONE bright
            drv.cc(CC_OSC_K2, 84)   # PITCH spread
            drv.cc(CC_OSC_K3, 90)   # SCATR
            drv.cc(CC_OSC_K4, 127)  # FLOW 100% (max drop rate!)
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK1, k1=80, depth=75)
            _set_fx1(drv, 14, mix=90, k=(82, 92, 84, 76), algo_param=4)  # SAP BURL
            _set_fx2(drv, 7, mix=85, k=(96, 52, 60, 106))
            time.sleep(0.05)
        scenarios.append(("heavy_09_rains_maxflow_sap_burl_rev", "SEL", s09,
                          lambda d: d.play_chord_sweep(chord4, 3.0, (CC_OSC_K1, CC_OSC_K2, CC_FX_K1))))

        # 10. Rains (FLOW 100%) + Raintree (fast) + FX Dryads + Reverb
        def s10(drv):
            drv.reset_baseline_patch()
            drv.pc(27)  # OSC_RAINS
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 78)
            drv.cc(CC_OSC_K2, 76)
            drv.cc(CC_OSC_K3, 85)
            drv.cc(CC_OSC_K4, 124)  # FLOW ~98%
            drv.cc(CC_ARP_MODE, 3)  # Raintree
            drv.cc(CC_ARP_SEL, 4)
            time.sleep(0.10)
            drv.cc(CC_ARP_K1, 118)
            drv.cc(CC_ARP_K3, 100)
            _set_fx1(drv, 12, mix=88, k=(82, 88, 72, 70), algo_param=64)  # FX_DRYAD
            _set_fx2(drv, 7, mix=85, k=(96, 52, 60, 106))
            time.sleep(0.05)

        def p10(drv):
            for n in chord4:
                drv.note_on(n, 105)
            time.sleep(3.2)
            for n in chord4:
                drv.note_off(n)
            time.sleep(0.20)
        scenarios.append(("heavy_10_rains_maxflow_raintree_dryads_rev", "SEL", s10, p10))

        # 11. Riftia (4v) + LFO + Drone + Cloudy Spectral + Reverb
        def s11(drv):
            drv.reset_baseline_patch()
            drv.pc(26)  # OSC_RIFTIA
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 72)
            drv.cc(CC_OSC_K2, 88)
            drv.cc(CC_OSC_K3, 76)
            drv.cc(CC_OSC_K4, 96)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 92)
            drv.cc(CC_FLT_RESO, 68)
            drv.cc(CC_FLT_DRIVE, 60)
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK3, k1=90, depth=80)
            _set_drone(drv, dest=LFODEST_CUTOFF, div=0, depth=75)
            _set_fx1(drv, 4, mix=95, k=(64, 80, 96, 80), algo_param=76)  # Cloudy Spectral
            _set_fx2(drv, 7, mix=88, k=(100, 54, 62, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_11_riftia_4v_lfo_drone_spectral_rev", "SEL", s11,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K1, CC_OSC_K2, CC_OSC_K4, CC_FLT_CUTOFF))))

        # 12. Riftia (4v) + Parallel FX (Ringy Sympath + SAP SLICE)
        def s12(drv):
            drv.reset_baseline_patch()
            drv.pc(26)
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 68)
            drv.cc(CC_OSC_K2, 92)
            drv.cc(CC_OSC_K4, 88)
            drv.cc(CC_FX_ROUTE, 1)  # PARALLEL
            _set_fx1(drv, 11, mix=95, k=(76, 82, 88, 72), algo_param=1)  # Ringy Sympath
            _set_fx2(drv, 14, mix=95, k=(86, 94, 82, 74), algo_param=3)  # SAP SLICE
            time.sleep(0.05)
        scenarios.append(("heavy_12_riftia_4v_parallel_ringy_sap_slice", "FX", s12,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K2, CC_FX_K1, CC_REV_DECAY))))

        # 13. Dryads OSC (3v, hot coupled feedback) + SEL 3D viz + Dryads FX + Reverb
        def s13(drv):
            drv.reset_baseline_patch()
            drv.pc(29)  # OSC_DRYAD
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 96)   # COUPLE high
            drv.cc(CC_OSC_K2, 102)  # DRIVE high
            drv.cc(CC_OSC_K3, 74)   # RATIO
            drv.cc(CC_OSC_K4, 72)   # FILTER
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK1, k1=86, depth=60)
            _set_fx1(drv, 12, mix=90, k=(86, 94, 74, 72), algo_param=80)  # FX_DRYAD
            _set_fx2(drv, 7, mix=85, k=(98, 52, 60, 108))
            time.sleep(0.05)
        scenarios.append(("heavy_13_dryads_osc_dryads_fx_rev", "SEL", s13,
                          lambda d: d.play_chord_sweep(chord4_low, 3.0, (CC_OSC_K1, CC_OSC_K2, CC_FX_K1, CC_FX_K2))))

        # 14. Tryads OSC (3v, hot 3-resonator coupling) + SEL 3D viz + Tryads FX + Reverb
        def s14(drv):
            drv.reset_baseline_patch()
            drv.pc(30)  # OSC_TRYAD
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 96)   # COUPLE
            drv.cc(CC_OSC_K2, 102)  # DRIVE
            drv.cc(CC_OSC_K3, 76)   # RATIO
            drv.cc(CC_OSC_K4, 72)   # FILTER
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK2, k1=88, depth=65)
            _set_fx1(drv, 13, mix=90, k=(86, 94, 76, 72), algo_param=96)  # FX_TRYAD
            _set_fx2(drv, 7, mix=85, k=(98, 52, 60, 108))
            time.sleep(0.05)
        scenarios.append(("heavy_14_tryads_osc_tryads_fx_rev", "SEL", s14,
                          lambda d: d.play_chord_sweep(chord4_low, 3.0, (CC_OSC_K1, CC_OSC_K2, CC_FX_K1, CC_FX_K2))))

        # 15. Tryads OSC (3v) + LFO + Drone + Cloudy Spectral + Reverb
        def s15(drv):
            drv.reset_baseline_patch()
            drv.pc(30)
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 92)
            drv.cc(CC_OSC_K2, 96)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 92)
            drv.cc(CC_FLT_RESO, 68)
            drv.cc(CC_FLT_DRIVE, 55)
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK1, k1=90, depth=70)
            _set_drone(drv, dest=LFODEST_CUTOFF, div=0, depth=75)
            _set_fx1(drv, 4, mix=95, k=(64, 80, 96, 80), algo_param=76)  # Cloudy Spectral
            _set_fx2(drv, 7, mix=88, k=(100, 52, 60, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_15_tryads_osc_lfo_drone_spectral_rev", "SEL", s15,
                          lambda d: d.play_chord_sweep(chord4_low, 2.8, (CC_OSC_K1, CC_FLT_CUTOFF, CC_FX_K1))))

        # 16. Costeria (4 poly colonies growing fast, dual XY mod!) + SEQ CA viz + Six-Op 1 + Spectral + Reverb
        def s16(drv):
            drv.reset_baseline_patch()
            drv.pc(21)  # Six-Op 1
            time.sleep(0.08)
            drv.cc(CC_SEQ_MODE, 3)      # SEQ_COSTERIA
            drv.cc(CC_ARP_K1, 118)      # RATE fast
            drv.cc(CC_ARP_K2, 118)      # GROW high (active dendritic expansion!)
            drv.cc(CC_ARP_K3, LFODEST_OSCK1)  # X TGT
            drv.cc(CC_ARP_SEL, LFODEST_CUTOFF)  # Y TGT
            drv.cc(CC_ARP_K4, 100)      # DEPTH
            drv.cc(CC_DRONE_BIAS, 24)   # SLEW quick
            _set_lfo(drv, shape=0, dest=LFODEST_OSCK2, k1=90, depth=80)
            _set_fx1(drv, 4, mix=95, k=(64, 80, 96, 80), algo_param=76)  # Cloudy Spectral
            _set_fx2(drv, 7, mix=88, k=(100, 52, 60, 110))
            time.sleep(0.06)

        def p16(drv):
            for n in chord4:
                drv.note_on(n, 105)
                time.sleep(0.12)
            time.sleep(3.0)
            for n in chord4:
                drv.note_off(n)
            time.sleep(0.18)
        scenarios.append(("heavy_16_costeria_4poly_sixop1_spectral_rev", "SEQ", s16, p16))

        # 17. Costeria (4 poly colonies!) + Tryads OSC + SAP (BURL) + Reverb
        def s17(drv):
            drv.reset_baseline_patch()
            drv.pc(30)  # Tryads
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 90)
            drv.cc(CC_OSC_K2, 95)
            drv.cc(CC_SEQ_MODE, 3)      # SEQ_COSTERIA
            drv.cc(CC_ARP_K1, 116)
            drv.cc(CC_ARP_K2, 115)
            drv.cc(CC_ARP_K3, LFODEST_OSCK1)
            drv.cc(CC_ARP_SEL, LFODEST_OSCK2)
            drv.cc(CC_ARP_K4, 95)
            drv.cc(CC_DRONE_BIAS, 20)
            _set_fx1(drv, 14, mix=92, k=(86, 94, 86, 78), algo_param=4)  # SAP BURL
            _set_fx2(drv, 7, mix=88, k=(98, 52, 60, 108))
            time.sleep(0.06)
        scenarios.append(("heavy_17_costeria_4poly_tryads_sap_burl_rev", "SEQ", s17, p16))

        # 18. Costeria (4 poly colonies!) + Rains (FLOW 95%) + Ringy Sympath FX + Reverb
        def s18(drv):
            drv.reset_baseline_patch()
            drv.pc(27)  # Rains
            time.sleep(0.08)
            drv.cc(CC_OSC_K1, 82)
            drv.cc(CC_OSC_K2, 78)
            drv.cc(CC_OSC_K3, 85)
            drv.cc(CC_OSC_K4, 120)      # FLOW ~95%
            drv.cc(CC_SEQ_MODE, 3)      # SEQ_COSTERIA
            drv.cc(CC_ARP_K1, 114)
            drv.cc(CC_ARP_K2, 116)
            drv.cc(CC_ARP_K3, LFODEST_OSCK1)
            drv.cc(CC_ARP_SEL, LFODEST_FXK1)
            drv.cc(CC_ARP_K4, 96)
            _set_fx1(drv, 11, mix=92, k=(76, 82, 88, 72), algo_param=1)  # Ringy Sympath
            _set_fx2(drv, 7, mix=88, k=(98, 52, 60, 108))
            time.sleep(0.06)
        scenarios.append(("heavy_18_costeria_4poly_rains_ringy_sympath_rev", "SEQ", s18, p16))

        # 19. Marbly (64 steps, fast) + Warbly LFO + Swarm + Cloudy Spectral + Reverb
        def s19(drv):
            drv.reset_baseline_patch()
            drv.pc(6)  # Swarm
            time.sleep(0.08)
            drv.cc(CC_TEMPO, 70)        # 180 BPM
            drv.cc(CC_ARP_MODE, 4)      # Marbly
            drv.cc(CC_ARP_K1, 115)      # high gate density
            drv.cc(CC_ARP_K2, 48)
            drv.cc(CC_ARP_K3, 64)
            drv.cc(CC_ARP_K4, 100)
            drv.cc(CC_ARP_SEL, 64)      # 64 steps
            _set_lfo(drv, shape=3, dest=LFODEST_CUTOFF, k1=0, k2=40, depth=85)
            _set_fx1(drv, 4, mix=95, k=(64, 82, 96, 80), algo_param=76)
            _set_fx2(drv, 7, mix=88, k=(100, 52, 60, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_19_marbly64_lfo_swarm_spectral_rev", "ARP", s19, p01))

        # 20. Turing (64 steps, fast, accent+legato) + Riftia + FX Tryads + Tape Delay
        def s20(drv):
            drv.reset_baseline_patch()
            drv.pc(26)  # Riftia
            time.sleep(0.08)
            drv.cc(CC_TEMPO, 75)        # 190 BPM
            drv.cc(CC_ARP_MODE, 2)      # Turing
            drv.cc(CC_ARP_K1, 64)       # active bit flips
            drv.cc(CC_ARP_K2, 96)       # accent
            drv.cc(CC_ARP_K3, 80)       # legato
            drv.cc(CC_ARP_K4, 4)        # 4 octaves
            drv.cc(CC_ARP_SEL, 64)      # 64 steps
            _set_fx1(drv, 13, mix=90, k=(84, 92, 76, 72), algo_param=64)  # FX_TRYAD
            _set_fx2(drv, 9, mix=85, k=(62, 95, 88, 72), algo_param=85)   # Tape Delay
            time.sleep(0.05)
        scenarios.append(("heavy_20_turing64_riftia_tryads_fx_tapedelay", "ARP", s20, p01))

        # 21. Dual modulators (Drone + LFO) + Plaity Modal + SAP (CONE) + Reverb
        def s21(drv):
            drv.reset_baseline_patch()
            drv.pc(7)  # Modal
            time.sleep(0.08)
            drv.cc(CC_FLT_TYPE, 1)
            drv.cc(CC_FLT_CUTOFF, 90)
            drv.cc(CC_FLT_RESO, 68)
            drv.cc(CC_FLT_DRIVE, 55)
            _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=105, depth=90)
            _set_drone(drv, dest=LFODEST_OSCK2, div=0, depth=90, length=64)
            _set_fx1(drv, 14, mix=95, k=(88, 94, 86, 76), algo_param=2)  # SAP CONE
            _set_fx2(drv, 7, mix=88, k=(100, 52, 60, 110))
            time.sleep(0.05)
        scenarios.append(("heavy_21_drone_lfo_modal_sap_cone_rev", "LFO", s21,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K1, CC_FX_K1, CC_FX_K2), restrike_s=0.6)))

        # 22. Dual heavy FX (Parallel): Tryads (CYCLE) + Cloudy Spectral (FREEZE)
        def s22(drv):
            drv.reset_baseline_patch()
            drv.pc(6)  # Swarm 4v
            time.sleep(0.08)
            drv.cc(CC_FX_ROUTE, 1)  # PARALLEL
            _set_fx1(drv, 13, mix=95, k=(90, 96, 78, 72), algo_param=88, freeze=1)  # FX_TRYAD CYCLE
            _set_fx2(drv, 4, mix=95, k=(64, 82, 96, 80), algo_param=76, freeze=0)   # Cloudy Spectral
            time.sleep(0.05)
        scenarios.append(("heavy_22_dualfx_parallel_tryads_spectral", "FX", s22,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K1, CC_FX_K1, CC_REV_DECAY))))

        # 23. Dual heavy FX (Series): Ringy Modal + Cloudy Granular (+12st)
        def s23(drv):
            drv.reset_baseline_patch()
            drv.pc(22)  # Six-Op 2
            time.sleep(0.08)
            _set_fx1(drv, 11, mix=92, k=(76, 84, 88, 74), algo_param=0)  # FX_RINGS MODAL
            _set_fx2(drv, 1, mix=95, k=(64, 84, 96, 82), algo_param=76)  # Cloudy Granular +12st
            time.sleep(0.05)
        scenarios.append(("heavy_23_dualfx_sixop2_ringy_granular", "HOME", s23,
                          lambda d: d.play_chord_sweep(chord4, 2.8, (CC_OSC_K1, CC_FX_K1, CC_REV_DECAY))))

        # 24. Dual heavy FX: Additive (4v) + Comb + Vactrol Gate + SAP (WOUND) + Distort (SHRED)
        def s24(drv):
            drv.reset_baseline_patch()
            drv.pc(8)  # Additive 4v
            time.sleep(0.08)
            drv.cc(CC_ENV_MODE, 1)
            drv.cc(CC_ENV_R, 96)
            drv.cc(CC_FLT_TYPE, 5)  # Comb
            drv.cc(CC_FLT_CUTOFF, 84)
            drv.cc(CC_FLT_RESO, 110)
            drv.cc(CC_FLT_DRIVE, 75)
            _set_lfo(drv, shape=0, dest=LFODEST_CUTOFF, k1=100, depth=85)
            _set_fx1(drv, 14, mix=95, k=(86, 94, 88, 78), algo_param=1)  # SAP WOUND
            _set_fx2(drv, 0, mix=90, k=(100, 72, 64, 74), algo_param=4)  # DISTORT SHRED
            time.sleep(0.05)
        scenarios.append(("heavy_24_dualfx_additive_comb_gate_sap_shred", "FX", s24,
                          lambda d: d.play_chord_sweep(chord4, 2.6, (CC_OSC_K1, CC_FLT_CUTOFF, CC_FX_K1), restrike_s=0.6)))

    return scenarios


# Engines whose normal musical waveform intentionally contains sharp pulses or rapid decay to silence
_PERCUSSIVE_DECAY_SCENARIOS = {"osc_12_bass_drum", "osc_13_snare_drum", "osc_14_hi_hat"}
_TRANSIENT_TIMBRE_SCENARIOS = {
    "osc_04_wavtbl", "osc_06_swarm", "osc_10_noise", "osc_11_particle",
    "osc_15_speech", "osc_16_va_vcf", "osc_18_wave_terrain", "osc_20_chiptune",
}


def wav_relevance_score(name, entry):
    """Return a positive diagnostic priority score if this scenario's WAV is worth listening to, else 0."""
    aud = entry.get("audio") or {}
    cpu = entry.get("peak_cpu_pct") or 0
    late = entry.get("audio_late") or 0
    t5l = entry.get("t5_late") or 0
    drops = aud.get("dropouts") or 0
    clicks = aud.get("clicks") or 0
    crackles = aud.get("crackles") or 0
    clips = aud.get("clip_samples") or 0
    hot_sat = aud.get("near_clip_pct") or 0.0
    warns = aud.get("warnings") or []

    score = 0.0
    if cpu >= 100:
        score += 100.0 + (cpu - 100) * 3.0
    if late > 0:
        score += 120.0 + late * 15.0
    if t5l > 0:
        score += 80.0 + t5l * 10.0
    if drops > 0 and (cpu >= 95 or late > 0 or name not in _PERCUSSIVE_DECAY_SCENARIOS):
        score += 90.0 + drops * 25.0
    if (clicks > 3 or crackles > 12) and (cpu >= 95 or late > 0 or name not in _TRANSIENT_TIMBRE_SCENARIOS):
        score += min(120.0, clicks * 1.5 + crackles * 0.8)
    if clips > 64:
        score += 60.0
    if hot_sat >= 15.0:
        score += 35.0 + hot_sat * 0.5
    if any(w.startswith(("near-silent", "dc(", "lr-imbalance")) for w in warns):
        score += 70.0
    return score


def write_summary_and_bundle(out_dir, report_data, zip_all=False, max_zip_mb=18.0):
    """Write human-readable summary.txt and create a shareable stress_bundle.zip (capped to max_zip_mb)."""
    scenarios = report_data.get("scenarios", {})
    lines = [
        f"Crescent FM-1 Hardware Performance & Audio Stress Report",
        f"Build:       {report_data.get('build') or 'unknown'}",
        f"Suite:       {report_data.get('suite')}",
        f"MIDI port:   {report_data.get('port')}",
        f"USB audio:   {report_data.get('audio_device') or 'disabled'}",
        f"New crashes: {report_data.get('new_crashes', 0)}",
    ]
    if report_data.get("latest_debug_stat"):
        lines.append(f"Debug stat:  {report_data['latest_debug_stat']}")
    lines.append("")
    lines.append(f"{'SCENARIO':46s} {'CPU%':>5s} {'C1%':>4s} {'C2%':>4s} {'LATE':>4s} {'T5LT':>4s} {'GAPus':>6s} {'RMS':>6s} {'PEAK':>6s} {'DROP':>4s} {'CLK':>4s} {'CRK':>4s}  WARNINGS")
    lines.append("-" * 129)

    def sort_key(kv):
        nm, d = kv
        aud = d.get("audio") or {}
        cpu = d.get("peak_cpu_pct") if d.get("peak_cpu_pct") is not None else -1
        rel = wav_relevance_score(nm, d)
        return (-(1 if rel > 0 else 0), -rel, -cpu, -aud.get("dropouts", 0), -aud.get("clicks", 0), nm)

    relevant_wavs = []
    all_wavs = []
    for name, d in sorted(scenarios.items(), key=sort_key):
        aud = d.get("audio") or {}
        cpu = d.get("peak_cpu_pct")
        cpu_s = f"{cpu:4d}%" if cpu is not None else "   --"
        c1 = d.get("c1_cpu_pct")
        c2 = d.get("c2_cpu_pct")
        c1_s = f"{c1:3d}%" if c1 is not None else "  --"
        c2_s = f"{c2:3d}%" if c2 is not None else "  --"
        late = d.get("audio_late")
        late_s = f"{late:4d}" if late is not None else "  --"
        t5l = d.get("t5_late", 0)
        gap = d.get("t5_gap_max_us", 0)
        rms = f"{aud['rms_db']:5.1f}" if "rms_db" in aud else "   --"
        pk = f"{aud['peak_db']:5.1f}" if "peak_db" in aud else "   --"
        dr = aud.get("dropouts", 0)
        ck = aud.get("clicks", 0)
        cr = aud.get("crackles", 0)
        warns = list(aud.get("warnings") or [])
        if late:
            warns.insert(0, f"AUDIO-LATE({late})")
        if cpu is not None and cpu >= 95:
            warns.insert(0, f"HIGH-CPU({cpu}%)")
        elif cpu is not None and cpu >= 85:
            warns.insert(0, f"cpu({cpu}%)")
        if t5l > 0:
            warns.append(f"t5_late({t5l})")
        lines.append(f"{name:46s} {cpu_s:>5s} {c1_s:>4s} {c2_s:>4s} {late_s:>4s} {t5l:4d} {gap:6d} {rms:>6s} {pk:>6s} {dr:4d} {ck:4d} {cr:4d}  {', '.join(warns) or 'OK'}")
        wp = os.path.join(out_dir, f"{name}.wav")
        if os.path.isfile(wp):
            all_wavs.append((name, wp))
            sc = wav_relevance_score(name, d)
            if sc > 0:
                relevant_wavs.append((sc, name, wp))

    relevant_wavs.sort(key=lambda x: (-x[0], x[1]))
    candidates = [(nm, wp) for nm, wp in all_wavs] if zip_all else [(nm, wp) for _, nm, wp in relevant_wavs]

    max_bytes = int(max_zip_mb * 1024 * 1024) if (max_zip_mb and max_zip_mb > 0 and not zip_all) else 0
    wavs_to_zip = []
    skipped_cap = 0
    used_bytes = 256 * 1024  # reserve for report.json + summary.txt + ZIP headers
    for nm, wp in candidates:
        sz = os.path.getsize(wp)
        if max_bytes and (used_bytes + sz > max_bytes) and wavs_to_zip:
            skipped_cap += 1
            continue
        wavs_to_zip.append((nm, wp))
        used_bytes += sz

    lines.append("")
    lines.append(f"Bundled {len(wavs_to_zip)}/{len(all_wavs)} WAVs into stress_bundle.zip"
                 + (f" ({skipped_cap} lower-priority WAVs omitted to stay under {max_zip_mb:.0f} MB)" if skipped_cap else "")
                 + ":")
    for nm, _ in wavs_to_zip:
        lines.append(f"  - wavs/{nm}.wav")

    summary_path = os.path.join(out_dir, "summary.txt")
    with open(summary_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")

    bundle_path = os.path.join(out_dir, "stress_bundle.zip")
    with zipfile.ZipFile(bundle_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.write(os.path.join(out_dir, "report.json"), "report.json")
        zf.write(summary_path, "summary.txt")
        for nm, wp in wavs_to_zip:
            zf.write(wp, f"wavs/{nm}.wav")
    return summary_path, bundle_path, len(wavs_to_zip), len(all_wavs)


def main():
    ap = argparse.ArgumentParser(description="Automated Crescent FM-1 hardware performance & USB audio stress runner.")
    ap.add_argument("--port", help="FM-1 MIDI port substring (auto-detected if omitted)")
    ap.add_argument("--channel", type=int, default=1, help="MIDI channel 1..16 (default 1)")
    ap.add_argument("--suite", choices=["heavy", "osc", "fx", "mod", "all"], default="heavy",
                    help="Test suite to run (default: heavy)")
    ap.add_argument("--out-dir", help="Directory to save per-scenario WAVs, report.json, summary.txt, and stress_bundle.zip")
    ap.add_argument("--audio-device", help="Audio input device name/index (auto-detects CRESCENT/FM-1 USB audio by default)")
    ap.add_argument("--no-audio", action="store_true", help="Skip USB audio recording (MIDI + CPU/crash telemetry only)")
    ap.add_argument("--relevant-only", action="store_true", default=True,
                    help="Bundle only diagnostic-relevant WAVs (CPU>=100%%, real dropouts/clicks/crackles/saturation) capped under --max-zip-mb (default)")
    ap.add_argument("--zip-all", action="store_true", help="Include ALL scenario WAVs in stress_bundle.zip (ignores --max-zip-mb)")
    ap.add_argument("--max-zip-mb", type=float, default=18.0,
                    help="Max size in MB for stress_bundle.zip when bundling relevant WAVs (default: 18.0 MB)")
    ap.add_argument("--repack", metavar="DIR",
                    help="Repack stress_bundle.zip + summary.txt from an existing stress_runs/DIR without re-running hardware")
    ap.add_argument("--baseline-dir", help="Previous run directory containing report.json to compare against")
    ap.add_argument("--analyze-only", metavar="DIR", help="Skip hardware run; re-analyze existing WAVs in DIR")
    args = ap.parse_args()

    if args.repack:
        rep_path = os.path.join(args.repack, "report.json")
        report_data = json.load(open(rep_path, encoding="utf-8"))
        sp, bp, nz, na = write_summary_and_bundle(
            args.repack, report_data, zip_all=args.zip_all, max_zip_mb=args.max_zip_mb
        )
        sz_mb = os.path.getsize(bp) / (1024 * 1024)
        print(f"Repacked {bp} ({sz_mb:.2f} MB, {nz}/{na} relevant WAVs)")
        print(f"Updated  {sp}")
        return

    if args.analyze_only:
        report = {}
        for fn in sorted(os.listdir(args.analyze_only)):
            if fn.endswith(".wav"):
                name = fn[:-4]
                m = analyze_wav(os.path.join(args.analyze_only, fn))
                report[name] = m
                warn = f"  WARN: {', '.join(m['warnings'])}" if m.get("warnings") else ""
                print(f"{name:44s} RMS {m.get('rms_db', 0):6.1f} dB  Peak {m.get('peak_db', 0):6.1f} dB  "
                      f"drop={m.get('dropouts', 0)} clk={m.get('clicks', 0)} crk={m.get('crackles', 0)}{warn}")
        if args.baseline_dir:
            base = json.load(open(os.path.join(args.baseline_dir, "report.json")))
            base_map = base.get("scenarios", base.get("audio", base))
            diffs = compare_reports(report, base_map)
            print("\nBaseline comparison:" if diffs else "\nBaseline comparison: no regressions detected.")
            for name, msg in diffs:
                print(f"  DIFF {name}: {msg}")
        return

    if args.audio_device and not args.out_dir:
        ap.error("--audio-device needs --out-dir")

    recorder = None
    audio_desc = None
    if args.out_dir and not args.no_audio:
        recorder = AudioRecorder(args.audio_device)
        audio_desc = recorder.resolve(required=True)
        print(f"Recording USB audio from {audio_desc}")
    if args.out_dir:
        os.makedirs(args.out_dir, exist_ok=True)

    drv = CrescentDriver(args.port, channel=max(0, min(15, args.channel - 1)))
    print(f"Connected to FM-1 MIDI: {drv.name} (ch {drv.ch + 1})")

    if drv.init_perf_monitor():
        print(f"Firmware build: {drv.build_hex} (per-scenario peak Audio CPU % telemetry active)")
    else:
        t = drv.read_perf_telemetry()
        if t.get("build"):
            print(f"Firmware build: {t['build']} (note: GLO->PERF auto-reset unavailable; reading cumulative peak CPU)")

    (crashes_before, _), (stats_before, _) = drv.read_crashes_and_stats()
    drv.read_log()  # clear pre-run gap/late/lock high-water marks
    scenarios = build_scenarios(args.suite)
    print(f"Running {len(scenarios)} scenario(s) in suite '{args.suite}'...\n")

    scen_report = {}
    audio_report = {}
    with (recorder if recorder is not None else contextlib.nullcontext()):
        for idx, (name, active_scr, setup_fn, play_fn) in enumerate(scenarios, 1):
            print(f"[{idx:02d}/{len(scenarios):02d}] {name:46s} ", end="", flush=True)
            setup_fn(drv)
            drv.reset_peak_cpu(active_scr)
            pre_perf = drv.read_perf_telemetry()
            xruns_before = pre_perf.get("xruns")
            drv.read_log()  # zero per-scenario TIMER5 gap/late/lock high-water marks
            if recorder:
                wav_path = os.path.join(args.out_dir, f"{name}.wav")
                recorder.record_during(wav_path, lambda: play_fn(drv))
                perf = drv.read_perf_telemetry()
                if xruns_before is not None and perf.get("xruns") is not None:
                    perf["audio_late"] = (perf["xruns"] - xruns_before) & 0xFFFF
                lg_timing = parse_lg_timing(drv.read_log())
                drv.panic()
                m = analyze_wav(wav_path)
                audio_report[name] = m
                entry = {"screen": active_scr, **perf, **lg_timing, "audio": m}
                scen_report[name] = entry
                cpu = perf.get("peak_cpu_pct")
                c1, c2 = perf.get("c1_cpu_pct"), perf.get("c2_cpu_pct")
                late = perf.get("audio_late")
                cpu_s = f"CPU={cpu:3d}%" if cpu is not None else "CPU= --"
                cc_s = f"({c1:2d}/{c2:2d})" if (c1 is not None and c2 is not None) else ""
                late_s = f" late={late}" if late is not None else ""
                warns = list(m.get("warnings") or [])
                if late:
                    warns.insert(0, f"AUDIO-LATE({late})")
                if cpu is not None and cpu >= 95:
                    warns.insert(0, f"HIGH-CPU({cpu}%)")
                if lg_timing.get("t5_late", 0) > 0:
                    warns.append(f"t5_late({lg_timing['t5_late']})")
                tag = f"WARN: {', '.join(warns)}" if warns else "OK"
                print(f"{cpu_s}{cc_s}{late_s} RMS={m.get('rms_db', 0):5.1f}dB pk={m.get('peak_db', 0):5.1f}dB "
                      f"drop={m.get('dropouts', 0)} clk={m.get('clicks', 0)} crk={m.get('crackles', 0)}  {tag}")
            else:
                play_fn(drv)
                perf = drv.read_perf_telemetry()
                if xruns_before is not None and perf.get("xruns") is not None:
                    perf["audio_late"] = (perf["xruns"] - xruns_before) & 0xFFFF
                lg_timing = parse_lg_timing(drv.read_log())
                drv.panic()
                entry = {"screen": active_scr, **perf, **lg_timing}
                scen_report[name] = entry
                cpu = perf.get("peak_cpu_pct")
                c1, c2 = perf.get("c1_cpu_pct"), perf.get("c2_cpu_pct")
                late = perf.get("audio_late")
                cpu_s = f"CPU={cpu:3d}%" if cpu is not None else "CPU= --"
                cc_s = f"({c1:2d}/{c2:2d})" if (c1 is not None and c2 is not None) else ""
                late_s = f" late={late}" if late is not None else ""
                print(f"{cpu_s}{cc_s}{late_s} t5_late={lg_timing.get('t5_late', 0)} gap={lg_timing.get('t5_gap_max_us', 0)}us")

        drv.reset_baseline_patch()
        drv.tap_btn("GLO")

    (crashes_after, c_end), (stats_after, s_end) = drv.read_crashes_and_stats()
    new_crashes = len(crashes_after) - len(crashes_before)
    latest_stat_str = fm1_remote.format_stats(stats_after[-1]) if stats_after else None

    print(f"\nCrash check: {len(crashes_after)} total in flash ({new_crashes} new during run; end={c_end}).")
    if latest_stat_str:
        print(f"Latest debug stat: {latest_stat_str}")
    if recorder and recorder.stream_warnings:
        print(f"USB audio stream warnings from host OS: {recorder.stream_warnings}")

    if args.out_dir:
        report_data = {
            "build": drv.build_hex,
            "suite": args.suite,
            "port": drv.name,
            "audio_device": audio_desc,
            "host_audio_warnings": recorder.stream_warnings if recorder else 0,
            "new_crashes": new_crashes,
            "latest_debug_stat": latest_stat_str,
            "scenarios": scen_report,
            "audio": audio_report,
        }
        out_json = os.path.join(args.out_dir, "report.json")
        with open(out_json, "w", encoding="utf-8") as f:
            json.dump(report_data, f, indent=2)
        summary_path, bundle_path, n_zip, n_all = write_summary_and_bundle(
            args.out_dir, report_data, zip_all=args.zip_all, max_zip_mb=args.max_zip_mb
        )
        sz_mb = os.path.getsize(bundle_path) / (1024 * 1024)
        print(f"\nSaved report:  {out_json}")
        print(f"Saved summary: {summary_path}")
        print(f"Shareable zip: {bundle_path} ({sz_mb:.2f} MB, {n_zip}/{n_all} relevant WAVs; use --zip-all for all)")

    if args.baseline_dir and scen_report:
        base = json.load(open(os.path.join(args.baseline_dir, "report.json")))
        base_map = base.get("scenarios", base.get("audio", base))
        flat_cur = {k: {**(v.get("audio") or {}), "peak_cpu_pct": v.get("peak_cpu_pct")} for k, v in scen_report.items()}
        flat_base = {k: {**(v.get("audio") or v), "peak_cpu_pct": v.get("peak_cpu_pct")} for k, v in base_map.items()}
        diffs = compare_reports(flat_cur, flat_base)
        print("\nBaseline comparison:" if diffs else "\nBaseline comparison: no regressions detected.")
        for name, msg in diffs:
            print(f"  DIFF {name}: {msg}")

    if new_crashes > 0:
        sys.exit(2)


if __name__ == "__main__":
    main()
