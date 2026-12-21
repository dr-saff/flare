#!/usr/bin/env python3
"""Pack WAV files or generate Crescent's built-in factory CRSB sample bank.

Binary layout matches lib/osc_sampler.h (little-endian, 4-byte aligned):
  - sampler_bank_hdr_t  (16 B): magic="CRSB", version=1, n_inst, n_zones, reserved, total_bytes
  - sampler_inst_t[]    (24 B each)
  - sampler_zone_t[]    (32 B each)
  - Audio payloads      (4-byte aligned, PCM16 LE or G.711 mu-law 8-bit)

Usage:
  python3 tools/pack_samples.py --factory --out-h crescent/sampler_bank.h --out-bin crescent/build/factory.crsb
  python3 tools/pack_samples.py --pack manifest.json -o mybank.crsb
"""
import argparse
import json
import math
import os
import random
import struct
import wave

MAGIC = 0x42535243  # "CRSB"
VERSION = 1
FMT_PCM16 = 0
FMT_ULAW8 = 1
FLAG_ZC_SNAP = 1
MAX_BANK_BYTES = 0xCB000 - 0x9D000  # 184 KiB user sample bank in PLAT_DATA (0xCB000..0xDFFFF = 84 KiB factory resource region)


def ulaw_encode_sample(s: int) -> int:
    """Standard ITU G.711 mu-law encode matching sampler_ulaw_decode() in lib/osc_sampler.h."""
    if s < 0:
        sign = 0x80
        mag = -s
    else:
        sign = 0
        mag = s
    if mag > 32635:
        mag = 32635
    mag += 0x84
    exp = 7
    while exp > 0 and mag < (0x80 << exp):
        exp -= 1
    man = (mag >> (exp + 3)) & 0x0F
    return (~(sign | (exp << 4) | man)) & 0xFF


def encode_samples(floats, fmt: int) -> bytes:
    out = bytearray()
    if fmt == FMT_ULAW8:
        for x in floats:
            s = max(-32768, min(32767, int(round(x * 32767.0))))
            out.append(ulaw_encode_sample(s))
    else:
        for x in floats:
            s = max(-32768, min(32767, int(round(x * 32767.0))))
            out.extend(struct.pack("<h", s))
    return bytes(out)


def read_wav_mono(path: str):
    """Read 8/16/24-bit mono or stereo WAV as list of floats in [-1, 1] + sample_rate."""
    with wave.open(path, "rb") as w:
        nch = w.getnchannels()
        sw = w.getsampwidth()
        sr = w.getframerate()
        nframes = w.getnframes()
        raw = w.readframes(nframes)
    samples = []
    stride = nch * sw
    for i in range(0, len(raw), stride):
        acc = 0.0
        for c in range(nch):
            off = i + c * sw
            if sw == 1:
                v = (raw[off] - 128) / 128.0
            elif sw == 2:
                v = struct.unpack_from("<h", raw, off)[0] / 32768.0
            elif sw == 3:
                b0, b1, b2 = raw[off], raw[off + 1], raw[off + 2]
                iv = b0 | (b1 << 8) | (b2 << 16)
                if iv & 0x800000:
                    iv -= 0x1000000
                v = iv / 8388608.0
            else:
                raise ValueError(f"Unsupported WAV sample width {sw} in {path}")
            acc += v
        samples.append(acc / nch)
    return samples, sr


def resample_linear(samples, src_sr: int, dst_sr: int):
    if src_sr == dst_sr or not samples:
        return samples
    ratio = src_sr / float(dst_sr)
    out_n = max(64, int(round(len(samples) / ratio)))
    n = len(samples)
    out = [0.0] * out_n
    for i in range(out_n):
        pos = i * ratio
        i0 = int(pos)
        if i0 >= n - 1:
            out[i] = samples[-1]
        else:
            f = pos - i0
            out[i] = samples[i0] * (1.0 - f) + samples[i0 + 1] * f
    return out


def midi_to_hz(note: float) -> float:
    return 440.0 * (2.0 ** ((note - 69.0) / 12.0))


def normalize(sig, peak=0.92):
    m = max((abs(x) for x in sig), default=0.0)
    if m > 1e-6:
        g = peak / m
        return [x * g for x in sig]
    return sig


def build_crsb(instruments) -> bytes:
    """Serialize list of instrument dicts into a 4-byte-aligned CRSB binary blob."""
    n_inst = len(instruments)
    all_zones = []
    inst_records = []
    for inst in instruments:
        zfirst = len(all_zones)
        zcount = len(inst["zones"])
        all_zones.extend(inst["zones"])
        name_b = inst["name"].upper().encode("ascii", "ignore")[:11].ljust(12, b"\x00")
        inst_records.append(struct.pack(
            "<12sHHHHHH",
            name_b,
            zfirst,
            zcount,
            int(round(max(0.0, min(1.0, inst.get("def_start", 0.0))) * 65535)),
            int(round(max(0.0, min(1.0, inst.get("def_lstart", 0.28))) * 65535)),
            int(round(max(0.0, min(1.0, inst.get("def_lend", 0.92))) * 65535)),
            int(round(max(0.0, min(1.0, inst.get("def_xfade", 0.30))) * 65535)),
        ))

    n_zones = len(all_zones)
    hdr_size = 16
    tbl_size = hdr_size + n_inst * 24 + n_zones * 28
    payload = bytearray()
    zone_records = []
    for z in all_zones:
        while (tbl_size + len(payload)) % 4 != 0:
            payload.append(0)
        data_off = tbl_size + len(payload)
        fmt = z["format"]
        enc = encode_samples(z["samples"], fmt)
        payload.extend(enc)
        nframes = len(z["samples"])
        gain_q12 = int(round(z.get("gain", 1.0) * 4096.0))
        gain_q12 = max(-32768, min(32767, gain_q12))
        zone_records.append(struct.pack(
            "<BBBBhHIIIIhH",
            int(z["lo_note"]),
            int(z["hi_note"]),
            int(z["root_note"]),
            int(fmt),
            int(z.get("fine_cents", 0)),
            int(z["sample_rate"]),
            data_off,
            nframes,
            int(z.get("loop_start", int(nframes * 0.30))),
            int(z.get("loop_end", int(nframes * 0.92))),
            gain_q12,
            int(z.get("flags", FLAG_ZC_SNAP)),
        ))
    while (tbl_size + len(payload)) % 4 != 0:
        payload.append(0)
    total_bytes = tbl_size + len(payload)
    hdr = struct.pack("<IHHHHI", MAGIC, VERSION, n_inst, n_zones, 0, total_bytes)
    blob = bytearray(hdr)
    for r in inst_records:
        blob.extend(r)
    for r in zone_records:
        blob.extend(r)
    blob.extend(payload)
    assert len(blob) == total_bytes
    return bytes(blob)


# ------------------------------------------------------------------ factory bank ---
# 6 musical sustaining instruments (3 multi-sampled + 3 single-sample = 11 zones, ~78 KiB in Flash .rodata).
def synth_epiano(root_note: int, sr: int = 22050, dur: float = 0.34):
    """Warm tine electric piano: bell-like FM tine transient + warm decaying body that loops cleanly."""
    f0 = midi_to_hz(root_note)
    n = int(sr * dur)
    out = [0.0] * n
    # Brighter tine on lower/mid notes, softer on high notes
    tine_amt = 0.65 if root_note < 66 else 0.45
    for i in range(n):
        t = i / float(sr)
        atk = 1.0 - math.exp(-t / 0.0025)
        tine_env = math.exp(-t / 0.038)
        body_env = 0.55 + 0.45 * math.exp(-t / 0.22)
        # Subtle FM bell chime on attack + warm fundamental & odd/even warmth
        fm = math.sin(2.0 * math.pi * f0 * 7.0 * t) * tine_amt * tine_env
        s = (
            1.00 * math.sin(2.0 * math.pi * f0 * t + 0.55 * fm)
            + 0.32 * math.sin(2.0 * math.pi * 2.0 * f0 * t) * (0.45 + 0.55 * tine_env)
            + 0.14 * math.sin(2.0 * math.pi * 3.0 * f0 * t) * (0.30 + 0.70 * tine_env)
            + 0.18 * math.sin(2.0 * math.pi * 4.0 * f0 * t) * tine_env
            + 0.12 * math.sin(2.0 * math.pi * 6.97 * f0 * t) * tine_env
        )
        out[i] = s * atk * body_env
    return normalize(out, 0.90)


def synth_organ(root_note: int, sr: int = 22050, dur: float = 0.32):
    """Warm tonewheel drawbar organ with subtle key-click transient and chorus warmth."""
    f0 = midi_to_hz(root_note)
    n = int(sr * dur)
    rng = random.Random(root_note * 17 + 3)
    out = [0.0] * n
    harmonics = [(1.0, 1.00), (2.0, 0.68), (3.0, 0.48), (4.0, 0.35), (6.0, 0.18), (8.0, 0.12)]
    for i in range(n):
        t = i / float(sr)
        atk = 1.0 - math.exp(-t / 0.002)
        click = (rng.uniform(-1.0, 1.0) * math.exp(-t / 0.004)) * 0.28
        s = 0.0
        for mult, amp in harmonics:
            # Gentle rotary chorus beating between pairs
            s += amp * math.sin(2.0 * math.pi * f0 * mult * t)
            s += amp * 0.22 * math.sin(2.0 * math.pi * (f0 * mult + 1.8) * t)
        out[i] = (s * atk + click)
    return normalize(out, 0.88)


def synth_flute(root_note: int, sr: int = 22050, dur: float = 0.36):
    """Airy Mellotron-style breathy flute with soft chiff onset and warm vibrato."""
    f0 = midi_to_hz(root_note)
    n = int(sr * dur)
    rng = random.Random(root_note * 31 + 9)
    out = [0.0] * n
    lp = 0.0
    bp = 0.0
    for i in range(n):
        t = i / float(sr)
        atk = 1.0 - math.exp(-t / 0.028)
        chiff_env = math.exp(-t / 0.045) * (1.0 - math.exp(-t / 0.004))
        # Band-limited breath noise
        w = rng.uniform(-1.0, 1.0)
        lp += 0.22 * (w - lp)
        bp += 0.08 * (lp - bp)
        breath = (lp - bp) * (0.14 + 0.85 * chiff_env)
        vib = 0.0045 * math.sin(2.0 * math.pi * 5.2 * t)
        ph = 2.0 * math.pi * f0 * (t + vib / (2.0 * math.pi * 5.2))
        tone = (
            1.00 * math.sin(ph)
            + 0.28 * math.sin(2.0 * ph + 0.3)
            + 0.09 * math.sin(3.0 * ph)
        )
        out[i] = tone * atk + breath
    return normalize(out, 0.88)


def synth_choir(root_note: int, sr: int = 22050, dur: float = 0.42):
    """Lush formant-filtered vocal choir pad ("Aah/Ooh") ideal for repitched looping."""
    f0 = midi_to_hz(root_note)
    n = int(sr * dur)
    out = [0.0] * n
    # 3 vocal formants (Hz, bandwidth, gain)
    formants = [(650.0, 110.0, 1.0), (1120.0, 150.0, 0.65), (2550.0, 260.0, 0.32)]
    detunes = [-0.006, 0.0, 0.0055]
    # Precompute harmonic amplitudes shaped by vocal formants
    max_h = min(28, int((sr * 0.42) / f0))
    h_amps = []
    for k in range(1, max_h + 1):
        fk = f0 * k
        amp = 0.0
        for fc, bw, fg in formants:
            d = (fk - fc) / bw
            amp += fg / (1.0 + d * d)
        h_amps.append(amp / (k ** 0.35))
    for i in range(n):
        t = i / float(sr)
        atk = 1.0 - math.exp(-t / 0.045)
        s = 0.0
        for d_idx, dt in enumerate(detunes):
            f = f0 * (1.0 + dt)
            for k, amp in enumerate(h_amps, 1):
                s += amp * math.sin(2.0 * math.pi * f * k * t + d_idx * 1.1)
        out[i] = s * atk
    return normalize(out, 0.88)


def synth_strings(root_note: int, sr: int = 22050, dur: float = 0.38):
    """Ensemble bowed strings with rosin onset and rich detuned saw-like harmonic blend."""
    f0 = midi_to_hz(root_note)
    n = int(sr * dur)
    out = [0.0] * n
    detunes = [-0.008, -0.0025, 0.003, 0.009]
    max_h = min(22, int((sr * 0.40) / f0))
    for i in range(n):
        t = i / float(sr)
        atk = 1.0 - math.exp(-t / 0.055)
        s = 0.0
        for j, dt in enumerate(detunes):
            f = f0 * (1.0 + dt)
            for k in range(1, max_h + 1):
                # Warm rolloff above 6th harmonic
                w = 1.0 / (k * (1.0 + (k / 7.0) ** 2))
                s += w * math.sin(2.0 * math.pi * f * k * t + j * 1.7 + k * 0.2)
        out[i] = s * atk
    return normalize(out, 0.88)


def synth_kalimba(root_note: int, sr: int = 22050, dur: float = 0.34):
    """Plucked wooden/metallic kalimba tine with crisp attack and shimmering overtones."""
    f0 = midi_to_hz(root_note)
    n = int(sr * dur)
    rng = random.Random(root_note * 41 + 5)
    out = [0.0] * n
    # Characteristic inharmonic thumb-piano tine modes
    modes = [(1.0, 1.0, 0.24), (2.94, 0.36, 0.09), (5.40, 0.22, 0.045), (2.0, 0.18, 0.16)]
    for i in range(n):
        t = i / float(sr)
        atk = 1.0 - math.exp(-t / 0.0012)
        pluck = rng.uniform(-1.0, 1.0) * math.exp(-t / 0.003) * 0.35
        s = 0.0
        for mult, amp, tau in modes:
            s += amp * math.exp(-t / tau) * math.sin(2.0 * math.pi * f0 * mult * t)
        # Keep gentle resonant tail so looping the sustain produces crystalline bell pads
        tail = 0.22 * math.sin(2.0 * math.pi * f0 * t) + 0.06 * math.sin(2.0 * math.pi * 2.94 * f0 * t)
        out[i] = (s + tail) * atk + pluck
    return normalize(out, 0.90)


def make_factory_bank() -> bytes:
    sr = 22050
    instruments = [
        {
            "name": "E.PIANO",
            "def_start": 0.00,
            "def_lstart": 0.32,
            "def_lend": 0.92,
            "def_xfade": 0.35,
            "zones": [
                {"lo_note": 0, "hi_note": 54, "root_note": 48, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_epiano(48, sr, 0.34)},
                {"lo_note": 55, "hi_note": 66, "root_note": 60, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_epiano(60, sr, 0.32)},
                {"lo_note": 67, "hi_note": 127, "root_note": 72, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_epiano(72, sr, 0.30)},
            ],
        },
        {
            "name": "ORGAN",
            "def_start": 0.00,
            "def_lstart": 0.22,
            "def_lend": 0.94,
            "def_xfade": 0.40,
            "zones": [
                {"lo_note": 0, "hi_note": 63, "root_note": 48, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_organ(48, sr, 0.32)},
                {"lo_note": 64, "hi_note": 127, "root_note": 72, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_organ(72, sr, 0.30)},
            ],
        },
        {
            "name": "FLUTE",
            "def_start": 0.00,
            "def_lstart": 0.30,
            "def_lend": 0.93,
            "def_xfade": 0.42,
            "zones": [
                {"lo_note": 0, "hi_note": 65, "root_note": 60, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_flute(60, sr, 0.36)},
                {"lo_note": 66, "hi_note": 127, "root_note": 72, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_flute(72, sr, 0.32)},
            ],
        },
        {
            "name": "CHOIR",
            "def_start": 0.00,
            "def_lstart": 0.28,
            "def_lend": 0.94,
            "def_xfade": 0.50,
            "zones": [
                {"lo_note": 0, "hi_note": 127, "root_note": 57, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_choir(57, sr, 0.42)},
            ],
        },
        {
            "name": "STRINGS",
            "def_start": 0.00,
            "def_lstart": 0.30,
            "def_lend": 0.94,
            "def_xfade": 0.48,
            "zones": [
                {"lo_note": 0, "hi_note": 56, "root_note": 48, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_strings(48, sr, 0.36)},
                {"lo_note": 57, "hi_note": 127, "root_note": 60, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_strings(60, sr, 0.36)},
            ],
        },
        {
            "name": "KALIMBA",
            "def_start": 0.00,
            "def_lstart": 0.38,
            "def_lend": 0.92,
            "def_xfade": 0.30,
            "zones": [
                {"lo_note": 0, "hi_note": 127, "root_note": 60, "sample_rate": sr,
                 "format": FMT_ULAW8, "samples": synth_kalimba(60, sr, 0.34)},
            ],
        },
    ]
    return build_crsb(instruments)


def pack_manifest(manifest_path: str) -> bytes:
    base_dir = os.path.dirname(os.path.abspath(manifest_path))
    with open(manifest_path, "r", encoding="utf-8") as f:
        spec = json.load(f)
    default_sr = int(spec.get("sample_rate", 22050))
    default_fmt = FMT_PCM16 if spec.get("format", "ulaw8").lower() == "pcm16" else FMT_ULAW8
    instruments = []
    for inst in spec["instruments"]:
        zones = []
        for z in inst["zones"]:
            wav_path = os.path.join(base_dir, z["file"])
            samples, src_sr = read_wav_mono(wav_path)
            target_sr = int(z.get("sample_rate", default_sr))
            samples = resample_linear(samples, src_sr, target_sr)
            if z.get("normalize", True):
                samples = normalize(samples, float(z.get("peak", 0.92)))
            fmt_str = z.get("format", None)
            fmt = default_fmt if fmt_str is None else (FMT_PCM16 if fmt_str.lower() == "pcm16" else FMT_ULAW8)
            gain = 10.0 ** (float(z.get("gain_db", 0.0)) / 20.0)
            zones.append({
                "lo_note": int(z.get("lo_note", 0)),
                "hi_note": int(z.get("hi_note", 127)),
                "root_note": int(z.get("root_note", 60)),
                "fine_cents": int(z.get("fine_cents", 0)),
                "sample_rate": target_sr,
                "format": fmt,
                "samples": samples,
                "loop_start": int(z.get("loop_start", int(len(samples) * 0.25))),
                "loop_end": int(z.get("loop_end", int(len(samples) * 0.92))),
                "gain": gain,
                "flags": FLAG_ZC_SNAP if z.get("zc_snap", True) else 0,
            })
        instruments.append({
            "name": inst["name"],
            "def_start": float(inst.get("def_start", 0.0)),
            "def_lstart": float(inst.get("def_lstart", 0.28)),
            "def_lend": float(inst.get("def_lend", 0.92)),
            "def_xfade": float(inst.get("def_xfade", 0.35)),
            "zones": zones,
        })
    blob = build_crsb(instruments)
    if len(blob) > MAX_BANK_BYTES:
        raise ValueError(f"Bank size {len(blob)} B exceeds PLAT_DATA limit ({MAX_BANK_BYTES} B)")
    return blob


def write_c_header(blob: bytes, out_h: str):
    with open(out_h, "w", encoding="utf-8") as f:
        f.write("/* SPDX-License-Identifier: MPL-2.0\n")
        f.write(" * Generated by tools/pack_samples.py --factory (do not edit by hand).\n")
        f.write(f" * Built-in Crescent factory CRSB sample bank ({len(blob)} bytes, XIP .rodata, 0 B SRAM). */\n")
        f.write("#pragma once\n")
        f.write("#include <stdint.h>\n\n")
        f.write(f"#define CRESCENT_FACTORY_BANK_BYTES {len(blob)}u\n\n")
        f.write("static const uint8_t __attribute__((aligned(4))) CRESCENT_FACTORY_BANK[CRESCENT_FACTORY_BANK_BYTES] = {\n")
        for i in range(0, len(blob), 16):
            chunk = blob[i:i + 16]
            f.write("    " + ",".join(f"0x{b:02X}" for b in chunk) + ",\n")
        f.write("};\n")


def main():
    ap = argparse.ArgumentParser(description="Pack Crescent CRSB sample banks")
    ap.add_argument("--factory", action="store_true", help="Generate built-in factory multi-sample bank")
    ap.add_argument("--pack", metavar="MANIFEST.json", help="Pack user WAV manifest into a .crsb binary")
    ap.add_argument("--out-h", metavar="FILE.h", help="Write C .rodata header")
    ap.add_argument("-o", "--out-bin", metavar="FILE.crsb", help="Write binary .crsb file")
    args = ap.parse_args()

    if args.factory:
        blob = make_factory_bank()
    elif args.pack:
        blob = pack_manifest(args.pack)
    else:
        ap.error("Specify --factory or --pack MANIFEST.json")

    if args.out_h:
        write_c_header(blob, args.out_h)
        print(f"wrote {args.out_h} ({len(blob)} B)")
    if args.out_bin:
        os.makedirs(os.path.dirname(os.path.abspath(args.out_bin)), exist_ok=True)
        with open(args.out_bin, "wb") as f:
            f.write(blob)
        print(f"wrote {args.out_bin} ({len(blob)} B)")


if __name__ == "__main__":
    main()
