#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 the Crescent project
"""Unattended Hardware-in-the-Loop (HIL) Runner for Crescent FM-1.

Closes the firmware optimization & bug-fix loop safely between a remote cloud
coding agent and a real M-VAVE FM-1 plugged into your laptop via USB:

  1. Polls the dedicated orphan git branch `origin/hil` (inside an isolated
     cache clone under ~/.cache/crescent-hil/repo — NEVER touches your working
     checkout or current branch) for a new `job.json`.
  2. Verifies the target `.fwsc` package BEFORE touching USB:
       - Fetched atomically from `origin/gh-pages` (zero CDN cache lag)
       - Validated via `fm1_install.load_package()` (header + FELUCCA-LOADER-1)
       - Product prefix checked (`FM-1_37*`)
       - Optional SHA-256 verified against `job.json`
  3. Checks the FM-1's live `FM1B_BUILD` first — skips flashing completely if
     the unit is already running the target build!
  4. Flashes exclusively & atomically via `tools/fm1_install.py --yes`:
       - Exclusive OS file lock (`/tmp/crescent_fm1_hil.lock`) prevents ANY
         concurrent process from touching USB-MIDI.
       - All MIDI ports closed before invoking `fm1_install.py`.
       - Zero other MIDI/audio traffic during flashing.
       - On ANY flash or post-reboot verification failure, uploads the error
         report to `origin/hil` and HALTS immediately (never loop-reflashes!).
  5. Strictly after verified reboot into the target build, runs:
       - Any targeted `cr1_checks` (RAM-only 0xFF audition — never overwrites
         your 64 saved preset slots!) measuring live C1/C2/peak CPU + xruns delta.
       - Optional `tools/fm1_stress_test.py` suite (`heavy`, `osc`, `fx`, `mod`, `all`).
       - Non-destructive `tools/fm1_remote.py crashes` Flash crash log check.
  6. Commits `results/<job_id>/` (`result.json`, `summary.txt`, `report.json`,
     `crashes.txt`) and `latest_result.json` back to `origin/hil` and pushes.

Usage:
  ./tools/run_hil.sh --watch                # poll origin/hil every 15s (Ctrl-C to stop)
  ./tools/run_hil.sh --once                 # run at most one pending job and exit
  ./tools/run_hil.sh --watch --no-audio     # skip USB audio recording (MIDI/CPU/xruns only)
  ./tools/run_hil.sh --watch --no-flash     # diagnostics only (never flash firmware)
  ./tools/run_hil.sh --watch --watch-unstable  # also auto-run `heavy` on new gh-pages unstable builds
"""
import argparse
import base64
import datetime
import fcntl
import hashlib
import json
import os
import pathlib
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
TOOLS_DIR = ROOT / "tools"
sys.path.insert(0, str(TOOLS_DIR))

import fm1_install  # noqa: E402
import fm1_stress_test as st  # noqa: E402

LOCK_PATH = pathlib.Path(tempfile.gettempdir()) / "crescent_fm1_hil.lock"
CACHE_DIR = pathlib.Path.home() / ".cache" / "crescent-hil"
HIL_REPO_DIR = CACHE_DIR / "repo"
STATE_FILE = CACHE_DIR / "state.json"

MIN_FWSC_BYTES = 180 * 1024
MAX_FWSC_BYTES = 2 * 1024 * 1024
FLASH_TIMEOUT_SEC = 240
REBOOT_SETTLE_SEC = 4.5
REBOOT_POLL_SEC = 25.0


def utc_now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def log(msg):
    ts = datetime.datetime.now().strftime("%H:%M:%S")
    print(f"[{ts}] [HIL] {msg}", flush=True)


def run_cmd(cmd, cwd=None, timeout=60, check=True, capture=True):
    return subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        timeout=timeout,
        check=check,
        text=True,
        capture_output=capture,
    )


def acquire_lock():
    """Acquire an exclusive non-blocking process lock so only ONE HIL runner can touch the FM-1."""
    LOCK_PATH.parent.mkdir(parents=True, exist_ok=True)
    fp = open(LOCK_PATH, "w")
    try:
        fcntl.flock(fp.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        fp.close()
        raise SystemExit(
            f"ERROR: Another Crescent HIL runner already holds {LOCK_PATH}.\n"
            "Refusing to run concurrently to protect the FM-1 during USB updates."
        )
    fp.write(f"{os.getpid()}\n")
    fp.flush()
    return fp


def write_state(phase, extra=None):
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    data = {"phase": phase, "pid": os.getpid(), "updated_at": utc_now()}
    if extra:
        data.update(extra)
    tmp = STATE_FILE.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    tmp.replace(STATE_FILE)


# ------------------------------------------------------------------- Git HIL Bus ---

def detect_remote_url():
    p = run_cmd(["git", "remote", "get-url", "origin"], cwd=ROOT, check=True)
    return p.stdout.strip()


def ensure_hil_repo(remote_url):
    """Maintain an isolated clone for `hil` + `gh-pages` so we never touch the user's checkout."""
    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    if not (HIL_REPO_DIR / ".git").is_dir():
        if HIL_REPO_DIR.exists():
            shutil.rmtree(HIL_REPO_DIR)
        log(f"Initializing isolated HIL cache repo at {HIL_REPO_DIR} ...")
        run_cmd(["git", "init", str(HIL_REPO_DIR)])
        run_cmd(["git", "remote", "add", "origin", remote_url], cwd=HIL_REPO_DIR)
        # Copy user.name / user.email from main checkout if configured
        for k in ("user.name", "user.email"):
            r = run_cmd(["git", "config", "--get", k], cwd=ROOT, check=False)
            val = (r.stdout or "").strip()
            if val:
                run_cmd(["git", "config", k, val], cwd=HIL_REPO_DIR)
    else:
        run_cmd(["git", "remote", "set-url", "origin", remote_url], cwd=HIL_REPO_DIR)


def fetch_hil_and_pages():
    """Fetch `hil` (if it exists) and `gh-pages` into the isolated cache repo."""
    r_pages = run_cmd(
        ["git", "fetch", "--depth=1", "origin", "+refs/heads/gh-pages:refs/remotes/origin/gh-pages"],
        cwd=HIL_REPO_DIR,
        timeout=60,
        check=False,
    )
    if r_pages.returncode != 0:
        log(f"Warning: failed to fetch gh-pages: {(r_pages.stderr or '').strip()}")
    r_hil = run_cmd(
        ["git", "fetch", "origin", "+refs/heads/hil:refs/remotes/origin/hil"],
        cwd=HIL_REPO_DIR,
        timeout=60,
        check=False,
    )
    has_hil = (r_hil.returncode == 0)
    return has_hil


def git_show_bytes(ref_path):
    p = subprocess.run(
        ["git", "show", ref_path],
        cwd=str(HIL_REPO_DIR),
        timeout=60,
        check=False,
        capture_output=True,
    )
    return p.stdout if p.returncode == 0 else None


def git_show_json(ref_path):
    raw = git_show_bytes(ref_path)
    if not raw:
        return None
    try:
        return json.loads(raw.decode("utf-8"))
    except Exception:
        return None


def read_unstable_release():
    rels = git_show_json("origin/gh-pages:firmware/releases.json")
    if not isinstance(rels, list):
        return None
    for entry in rels:
        if entry.get("unstable") or "unstable" in str(entry.get("version", "")).lower():
            return entry
    return None


def push_hil_result(job_id, result_obj, summary_text="", report_obj=None, crashes_text=""):
    """Commit and push result files for `job_id` onto `origin/hil` cleanly."""
    has_hil = fetch_hil_and_pages()
    if has_hil:
        run_cmd(["git", "checkout", "-B", "hil", "origin/hil"], cwd=HIL_REPO_DIR)
    else:
        run_cmd(["git", "checkout", "--orphan", "hil"], cwd=HIL_REPO_DIR)
        run_cmd(["git", "rm", "-rf", "--ignore-unmatch", "."], cwd=HIL_REPO_DIR, check=False)

    res_dir = HIL_REPO_DIR / "results" / job_id
    res_dir.mkdir(parents=True, exist_ok=True)
    (res_dir / "result.json").write_text(json.dumps(result_obj, indent=2) + "\n", encoding="utf-8")
    if summary_text:
        (res_dir / "summary.txt").write_text(summary_text, encoding="utf-8")
    if report_obj is not None:
        (res_dir / "report.json").write_text(json.dumps(report_obj, indent=2) + "\n", encoding="utf-8")
    if crashes_text:
        (res_dir / "crashes.txt").write_text(crashes_text, encoding="utf-8")

    latest = {
        "job_id": job_id,
        "status": result_obj.get("status"),
        "all_clean": bool(result_obj.get("all_clean", False)),
        "issues": result_obj.get("issues") or [],
        "finished_at": result_obj.get("finished_at"),
        "target_build": result_obj.get("target_build"),
        "device_build_after": result_obj.get("device_build_after"),
        "flash_ran": result_obj.get("flash_ran"),
        "crashes_count": result_obj.get("crashes_count"),
        "cr1_summary": [
            {
                "name": c.get("name"),
                "peak_cpu_pct": c.get("peak_cpu_pct"),
                "c1_cpu_pct": c.get("c1_cpu_pct"),
                "c2_cpu_pct": c.get("c2_cpu_pct"),
                "xruns_delta": c.get("xruns_delta"),
            }
            for c in (result_obj.get("cr1_results") or [])
        ],
        "stress_summary_head": (summary_text or "").splitlines()[:25],
        "result_path": f"results/{job_id}/result.json",
    }
    (HIL_REPO_DIR / "latest_result.json").write_text(json.dumps(latest, indent=2) + "\n", encoding="utf-8")

    run_cmd(["git", "add", f"results/{job_id}", "latest_result.json"], cwd=HIL_REPO_DIR)
    status = run_cmd(["git", "status", "--porcelain"], cwd=HIL_REPO_DIR).stdout.strip()
    if status:
        run_cmd(
            ["git", "commit", "-m", f"HIL result {job_id}: {result_obj.get('status')} (FW {result_obj.get('device_build_after') or '?'})"],
            cwd=HIL_REPO_DIR,
        )
        # Rebase once if a new job.json was pushed while we were testing
        if fetch_hil_and_pages():
            run_cmd(["git", "rebase", "origin/hil"], cwd=HIL_REPO_DIR)
        run_cmd(["git", "push", "origin", "hil:hil"], cwd=HIL_REPO_DIR, timeout=60)
        log(f"Pushed results/{job_id}/ to origin/hil")


# ------------------------------------------------------------------- CR1 & MIDI Helpers ---

def crc16_ccitt(data):
    c = 0xFFFF
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if (c & 0x8000) else ((c << 1) & 0xFFFF)
    return c


def decode_cr1_to_tlv(cr1_str):
    s = cr1_str.strip()
    if s.upper().startswith("CR1:"):
        s = s[4:].strip()
    b64 = s.replace("-", "+").replace("_", "/")
    b64 += "=" * ((4 - len(b64) % 4) % 4)
    raw = base64.b64decode(b64)
    if len(raw) < 2:
        raise ValueError("CR1 string too short")
    tlv = raw[:-2]
    got_crc = (raw[-2] << 8) | raw[-1]
    want_crc = crc16_ccitt(tlv)
    if got_crc != want_crc:
        raise ValueError(f"CR1 CRC-16 mismatch (got 0x{got_crc:04X}, want 0x{want_crc:04X})")
    return tlv


def audition_tlv_ram(midi, name, tlv):
    """Load TLV into RAM-only audition slot (0xFF). Never writes Flash or modifies saved slots."""
    nm = (name or "HIL TEST").upper()[:16].encode("ascii", errors="ignore").ljust(16, b"\x00")
    hdr = bytes([0xFF, len(tlv) & 0xFF, (len(tlv) >> 8) & 0xFF]) + nm
    rep = midi.query_crescent_sysex(0x04, hdr, secs=1.5)
    if not rep or rep[0] != 0:
        raise RuntimeError(f"PUT_BEGIN(0xFF) failed: {rep!r}")
    off = 0
    while off < len(tlv):
        chunk = tlv[off:off + 120]
        body = bytes([off & 0xFF, (off >> 8) & 0xFF]) + chunk
        rep = midi.query_crescent_sysex(0x05, body, secs=1.5)
        if not rep or rep[0] != 0:
            raise RuntimeError(f"PUT_CHUNK(off={off}) failed: {rep!r}")
        off += len(chunk)
    crc = zlib.crc32(tlv) & 0xFFFFFFFF
    rep = midi.query_crescent_sysex(0x06, struct.pack("<I", crc), secs=2.0)
    if not rep or rep[0] != 0:
        raise RuntimeError(f"PUT_COMMIT(0xFF) failed: {rep!r}")


def close_driver(drv):
    if drv is None:
        return
    for attr in ("inp", "out"):
        p = getattr(drv, attr, None)
        if p is not None:
            try:
                p.close()
            except Exception:
                pass


def probe_device_telemetry(port=None):
    """Open MIDI briefly, query FM1B_BUILD + CPU + xruns, and ALWAYS close ports before returning."""
    midi = None
    try:
        midi = st.CrescentDriver(port=port, channel=0)
        tel = midi.read_perf_telemetry()
        return tel or {}
    except Exception as e:
        return {"error": str(e)}
    finally:
        close_driver(midi)
        time.sleep(0.35)


# ------------------------------------------------------------------- Safe Verified Flash ---

def extract_and_verify_fwsc(fwsc_ref, expected_sha256=None):
    """Extract .fwsc from git ref (e.g. origin/gh-pages:firmware/crescent-latest-unstable.fwsc)
    and verify its integrity with fm1_install.load_package() BEFORE touching USB."""
    raw = git_show_bytes(fwsc_ref)
    if not raw:
        raise RuntimeError(f"Could not read firmware package from git ref {fwsc_ref!r}")
    if not (MIN_FWSC_BYTES <= len(raw) <= MAX_FWSC_BYTES):
        raise RuntimeError(f"Firmware size {len(raw)} B outside safe range [{MIN_FWSC_BYTES}, {MAX_FWSC_BYTES}]")
    sha = hashlib.sha256(raw).hexdigest().lower()
    if expected_sha256 and sha != expected_sha256.lower():
        raise RuntimeError(f"SHA-256 mismatch: got {sha}, expected {expected_sha256.lower()}")

    CACHE_DIR.mkdir(parents=True, exist_ok=True)
    fwsc_path = CACHE_DIR / "staged_update.fwsc"
    fwsc_path.write_bytes(raw)

    # Validate via fm1_install's own parser (checks product identity + FELUCCA-LOADER-1!)
    product, _img, _digest = fm1_install.load_package(str(fwsc_path), force=False)
    if not product.startswith("FM-1_37"):
        raise RuntimeError(f"Refusing to flash non-Crescent product identity: {product!r}")

    return fwsc_path, product, sha, len(raw)


def safe_flash_firmware(fwsc_path, target_build, port=None):
    """Exclusive, uninterruptible OTA flash with strict exit-code & post-reboot build verification."""
    log(f"FLASHING {fwsc_path.name} (target FM1B_BUILD={target_build}) — DO NOT UNPLUG FM-1!")
    write_state("flashing", {"target_build": target_build, "fwsc": str(fwsc_path)})

    # Defer Ctrl-C while the flash subprocess is actively writing to Flash
    interrupted = {"flag": False}
    prev_handler = signal.getsignal(signal.SIGINT)

    def _defer_sigint(_sig, _frame):
        interrupted["flag"] = True
        log("SIGINT received during flash — deferring exit until fm1_install.py finishes safely!")

    signal.signal(signal.SIGINT, _defer_sigint)
    t0 = time.time()
    try:
        cmd = [sys.executable, str(TOOLS_DIR / "fm1_install.py"), str(fwsc_path), "--yes"]
        if port:
            cmd.extend(["--port", port])
        # Give USB-MIDI a clean quiet window before starting OTA
        time.sleep(0.5)
        proc = subprocess.run(cmd, cwd=str(ROOT), timeout=FLASH_TIMEOUT_SEC, text=True, capture_output=True)
    finally:
        signal.signal(signal.SIGINT, prev_handler)
        write_state("post_flash_verify", {"target_build": target_build})

    elapsed = round(time.time() - t0, 2)
    out_tail = "\n".join((proc.stdout or "").splitlines()[-20:])
    err_tail = "\n".join((proc.stderr or "").splitlines()[-20:])

    if proc.returncode != 0:
        raise RuntimeError(
            f"fm1_install.py exited with code {proc.returncode} after {elapsed}s!\n"
            f"STDOUT:\n{out_tail}\nSTDERR:\n{err_tail}"
        )

    log(f"Flash completed in {elapsed}s; waiting {REBOOT_SETTLE_SEC}s for FM-1 reboot & USB re-enumeration...")
    time.sleep(REBOOT_SETTLE_SEC)

    # Poll until FM-1 boots into normal synth mode and reports expected FM1B_BUILD
    deadline = time.time() + REBOOT_POLL_SEC
    last_tel = {}
    while time.time() < deadline:
        tel = probe_device_telemetry(port=port)
        if tel.get("build"):
            last_tel = tel
            if not target_build or tel["build"].upper() == target_build.upper():
                log(f"Verified reboot OK: FM-1 running FM1B_BUILD {tel['build']} (xruns={tel.get('xruns')})")
                if interrupted["flag"]:
                    raise KeyboardInterrupt("Deferred Ctrl-C after verified flash")
                return elapsed, tel["build"]
        time.sleep(1.5)

    raise RuntimeError(
        f"Post-flash reboot verification failed! Expected build {target_build}, "
        f"last telemetry: {last_tel!r}"
    )


# ------------------------------------------------------------------- Diagnostic Phases ---

def run_cr1_checks(cr1_checks, port=None):
    """Audition each requested CR1 patch in RAM (0xFF), hold notes, and measure C1/C2 CPU + xruns delta."""
    results = []
    if not cr1_checks:
        return results
    midi = st.CrescentDriver(port=port, channel=0)
    try:
        midi.init_perf_monitor()
        for item in cr1_checks:
            name = item.get("name") or "cr1_check"
            cr1 = item.get("cr1") or ""
            notes = item.get("notes") or [60, 64, 67, 71]
            dur_s = float(item.get("duration_s", 4.5))
            log(f"Running CR1 check '{name}' ({len(notes)} notes for {dur_s:.1f}s)...")
            try:
                tlv = decode_cr1_to_tlv(cr1)
                midi.panic()
                time.sleep(0.15)
                audition_tlv_ram(midi, name, tlv)
                time.sleep(0.25)
                midi.reset_peak_cpu()
                before = midi.read_perf_telemetry()
                for n in notes:
                    midi.note_on(int(n), 110)
                    time.sleep(0.02)
                time.sleep(dur_s)
                after = midi.read_perf_telemetry()
                midi.panic()
                time.sleep(0.2)
                xr_b = before.get("xruns")
                xr_a = after.get("xruns")
                xr_d = ((xr_a - xr_b) & 0xFFFF) if (xr_b is not None and xr_a is not None) else None
                res = {
                    "name": name,
                    "ok": True,
                    "notes": notes,
                    "duration_s": dur_s,
                    "build": after.get("build"),
                    "peak_cpu_pct": after.get("peak_cpu_pct"),
                    "c1_cpu_pct": after.get("c1_cpu_pct"),
                    "c2_cpu_pct": after.get("c2_cpu_pct"),
                    "xruns_before": xr_b,
                    "xruns_after": xr_a,
                    "xruns_delta": xr_d,
                }
                log(
                    f"  -> {name}: peak={res['peak_cpu_pct']}% "
                    f"(C1={res['c1_cpu_pct']}% C2={res['c2_cpu_pct']}%) "
                    f"xruns_delta={xr_d}"
                )
                results.append(res)
            except Exception as e:
                log(f"  -> {name} FAILED: {e}")
                results.append({"name": name, "ok": False, "error": str(e)})
    finally:
        try:
            midi.panic()
        except Exception:
            pass
        close_driver(midi)
        time.sleep(0.35)
    return results


def run_stress_suite(suite, out_dir, port=None, no_audio=False, extra_args=None):
    cmd = [sys.executable, str(TOOLS_DIR / "fm1_stress_test.py"), "--suite", suite, "--out-dir", str(out_dir)]
    if port:
        cmd.extend(["--port", port])
    if no_audio:
        cmd.append("--no-audio")
    if extra_args:
        cmd.extend(extra_args)
    log(f"Running stress suite '{suite}' ({'no-audio' if no_audio else 'with USB audio'})...")
    proc = subprocess.run(cmd, cwd=str(ROOT), timeout=900, text=True, capture_output=False)
    summary_path = out_dir / "summary.txt"
    report_path = out_dir / "report.json"
    summary_text = summary_path.read_text(encoding="utf-8") if summary_path.is_file() else ""
    report_obj = json.loads(report_path.read_text(encoding="utf-8")) if report_path.is_file() else None
    return proc.returncode, summary_text, report_obj


def read_crashes_text(port=None):
    cmd = [sys.executable, str(TOOLS_DIR / "fm1_remote.py"), "crashes"]
    if port:
        cmd.extend(["--port", port])
    proc = subprocess.run(cmd, cwd=str(ROOT), timeout=30, text=True, capture_output=True)
    text = (proc.stdout or "") + (("\n" + proc.stderr) if proc.stderr else "")
    count = 0
    for line in text.splitlines():
        if line.strip().startswith("crash ") or "PC=" in line or "pc=" in line:
            count += 1
    return count, text.strip()


# ------------------------------------------------------------------- Cleanliness Gate ---

def assess_clean_pass(result, report_obj, max_cpu_pct=95):
    """Return (all_clean: bool, issues: list[str]).
    A run is clean iff status == 'ok', 0 crashes, every CR1 check has 0 xruns & CPU < max_cpu_pct,
    and every stress scenario has wav_relevance_score == 0 (0 LATE, 0 dropouts/clicks/clipping) & CPU < max_cpu_pct.
    """
    issues = []
    if result.get("status") != "ok":
        issues.append(f"job status={result.get('status')}: {result.get('error') or 'failed'}")
    if (result.get("crashes_count") or 0) > 0:
        issues.append(f"flash crash log has {result['crashes_count']} record(s)")
    if result.get("stress_rc") not in (None, 0):
        issues.append(f"stress suite exited with rc={result['stress_rc']}")

    for c in (result.get("cr1_results") or []):
        nm = c.get("name") or "cr1"
        if not c.get("ok"):
            issues.append(f"CR1 {nm}: {c.get('error') or 'failed'}")
            continue
        xd = c.get("xruns_delta")
        cpu = c.get("peak_cpu_pct") or 0
        if xd is not None and xd > 0:
            issues.append(f"CR1 {nm}: +{xd} LATE xruns (CPU {cpu}%)")
        elif cpu >= max_cpu_pct:
            issues.append(f"CR1 {nm}: peak CPU {cpu}% >= {max_cpu_pct}% (C1 {c.get('c1_cpu_pct')}%, C2 {c.get('c2_cpu_pct')}%)")

    if isinstance(report_obj, dict):
        if (report_obj.get("new_crashes") or 0) > 0:
            issues.append(f"stress run logged {report_obj['new_crashes']} new crash(es)")
        for name, entry in sorted((report_obj.get("scenarios") or {}).items()):
            cpu = entry.get("peak_cpu_pct") or 0
            late = entry.get("audio_late") or 0
            t5l = entry.get("t5_late") or 0
            aud = entry.get("audio") or {}
            rel = st.wav_relevance_score(name, entry)
            if rel > 0 or cpu >= max_cpu_pct:
                parts = [f"CPU {cpu}%"]
                if entry.get("c1_cpu_pct") is not None:
                    parts.append(f"C1 {entry['c1_cpu_pct']}%/C2 {entry.get('c2_cpu_pct')}%")
                if late > 0:
                    parts.append(f"LATE {late}")
                if t5l > 0:
                    parts.append(f"T5LT {t5l}")
                if aud.get("dropouts"):
                    parts.append(f"drop={aud['dropouts']}")
                if aud.get("clicks"):
                    parts.append(f"clk={aud['clicks']}")
                if aud.get("crackles"):
                    parts.append(f"crk={aud['crackles']}")
                if aud.get("warnings"):
                    parts.append(" ".join(aud["warnings"]))
                issues.append(f"{name}: " + ", ".join(parts))

    return (len(issues) == 0), issues


# ------------------------------------------------------------------- Job Execution ---

def execute_job(job, args):
    job_id = str(job["job_id"])
    target_build = (job.get("target_build") or "").upper()
    fwsc_ref = job.get("fwsc_ref") or "origin/gh-pages:firmware/crescent-latest-unstable.fwsc"
    want_flash = bool(job.get("flash", True)) and not args.no_flash
    force_flash = bool(job.get("force_flash", False))
    suite = job.get("suite")
    no_audio = bool(job.get("no_audio", False)) or args.no_audio
    cr1_checks = job.get("cr1_checks") or []
    max_cpu_pct = int(job.get("max_cpu_pct") or args.max_cpu)

    log(f"=== Starting HIL job {job_id} (target_build={target_build or 'any'}, flash={want_flash}, suite={suite}) ===")
    started_at = utc_now()

    result = {
        "job_id": job_id,
        "started_at": started_at,
        "finished_at": None,
        "status": "running",
        "all_clean": False,
        "issues": [],
        "max_cpu_pct": max_cpu_pct,
        "target_build": target_build,
        "device_build_before": None,
        "device_build_after": None,
        "flash_ran": False,
        "flash_sec": 0.0,
        "fwsc_sha256": None,
        "fwsc_product": None,
        "cr1_results": [],
        "stress_rc": None,
        "crashes_count": 0,
        "error": None,
        "notes": job.get("notes") or "",
    }

    # Step 1: Probe live FM-1 build (and close ports completely!)
    write_state("probing", {"job_id": job_id})
    tel_before = probe_device_telemetry(port=args.port)
    dev_before = (tel_before.get("build") or "").upper()
    result["device_build_before"] = dev_before or None
    log(f"FM-1 before job: build={dev_before or 'UNKNOWN'} tel={tel_before}")

    # Step 2: Flash ONLY if requested AND build differs (or force_flash)
    if want_flash and (force_flash or not target_build or dev_before != target_build):
        try:
            fwsc_path, product, sha, nbytes = extract_and_verify_fwsc(
                fwsc_ref, expected_sha256=job.get("expected_sha256")
            )
            result["fwsc_sha256"] = sha
            result["fwsc_product"] = product
            log(f"Verified {fwsc_ref}: {nbytes} B, product={product}, sha256={sha[:12]}...")
            flash_sec, dev_after = safe_flash_firmware(fwsc_path, target_build, port=args.port)
            result["flash_ran"] = True
            result["flash_sec"] = flash_sec
            result["device_build_after"] = dev_after
        except Exception as e:
            result["status"] = "flash_failed"
            result["error"] = str(e)
            result["issues"] = [f"flash_failed: {e}"]
            result["finished_at"] = utc_now()
            log(f"CRITICAL: Flash/verify failed — HALTING to protect FM-1: {e}")
            push_hil_result(job_id, result)
            return "halt_error"
    else:
        if want_flash and dev_before == target_build:
            log(f"FM-1 already running target build {target_build} — skipping flash.")
        result["device_build_after"] = dev_before or None

    # Step 3: Targeted CR1 checks (strictly after verified boot)
    write_state("testing", {"job_id": job_id})
    summary_text = ""
    report_obj = None
    try:
        if cr1_checks:
            result["cr1_results"] = run_cr1_checks(cr1_checks, port=args.port)

        if suite:
            out_dir = CACHE_DIR / "runs" / job_id
            if out_dir.exists():
                shutil.rmtree(out_dir)
            out_dir.mkdir(parents=True, exist_ok=True)
            rc, summary_text, report_obj = run_stress_suite(
                suite, out_dir, port=args.port, no_audio=no_audio, extra_args=job.get("extra_args")
            )
            result["stress_rc"] = rc

        crashes_count, crashes_text = read_crashes_text(port=args.port)
        result["crashes_count"] = crashes_count
        result["status"] = "ok"
    except Exception as e:
        result["status"] = "test_error"
        result["error"] = str(e)
        crashes_text = ""
        log(f"Test phase error: {e}")
    finally:
        all_clean, issues = assess_clean_pass(result, report_obj, max_cpu_pct=max_cpu_pct)
        result["all_clean"] = all_clean
        result["issues"] = issues
        result["finished_at"] = utc_now()
        write_state("idle", {"last_job_id": job_id, "last_status": result["status"], "all_clean": all_clean})

    push_hil_result(job_id, result, summary_text=summary_text, report_obj=report_obj, crashes_text=crashes_text)
    if result["all_clean"]:
        log(f"=== Finished HIL job {job_id}: ALL CLEAN (0 issues, 0 xruns, 0 crashes, CPU < {max_cpu_pct}%) ===")
        return "clean"
    log(f"=== Finished HIL job {job_id}: status={result['status']} ({len(result['issues'])} issue(s)) ===")
    for iss in result["issues"][:10]:
        log(f"  ISSUE: {iss}")
    return "issues"


def next_pending_job(args):
    has_hil = fetch_hil_and_pages()
    if has_hil:
        job = git_show_json("origin/hil:job.json")
        if isinstance(job, dict):
            if job.get("halt"):
                return {"_halt": True, "reason": job.get("reason") or "remote halt requested in job.json"}
            if job.get("job_id"):
                jid = str(job["job_id"])
                done = git_show_json(f"origin/hil:results/{jid}/result.json")
                if done is None:
                    return job

    if args.watch_unstable:
        rel = read_unstable_release()
        if rel and rel.get("hash"):
            bhash = str(rel["hash"]).upper()
            jid = f"auto-unstable-{bhash}"
            done = git_show_json(f"origin/hil:results/{jid}/result.json") if has_hil else None
            if done is None:
                return {
                    "job_id": jid,
                    "target_build": bhash,
                    "fwsc_ref": "origin/gh-pages:firmware/crescent-latest-unstable.fwsc",
                    "flash": True,
                    "suite": "heavy",
                    "no_audio": args.no_audio,
                    "notes": f"Auto-triggered by new unstable build {bhash}",
                }
    return None


def main():
    ap = argparse.ArgumentParser(description="Safe unattended Crescent FM-1 Hardware-in-the-Loop runner")
    ap.add_argument("--watch", action="store_true", help="Poll origin/hil until all tests pass cleanly or --max-jobs is reached")
    ap.add_argument("--once", action="store_true", help="Run at most one pending job and exit")
    ap.add_argument("--max-jobs", type=int, default=10,
                    help="Stop cleanly after executing N jobs in --watch mode (default 10; 0 = unlimited)")
    ap.add_argument("--max-cpu", type=int, default=95,
                    help="Peak CPU %% threshold for a clean pass (default 95; must be strictly below this)")
    ap.add_argument("--keep-watching", action="store_true",
                    help="Keep polling even after a job passes with zero issues (disables default stop-on-clean)")
    ap.add_argument("--watch-unstable", action="store_true",
                    help="Also auto-flash & run `heavy` suite whenever a new unstable FM1B_BUILD lands on gh-pages")
    ap.add_argument("--poll-sec", type=int, default=15, help="Poll interval in seconds (default 15)")
    ap.add_argument("--port", help="FM-1 USB-MIDI port substring (auto-detected if omitted)")
    ap.add_argument("--no-audio", action="store_true", help="Skip USB audio recording during stress runs")
    ap.add_argument("--no-flash", action="store_true", help="Safety dry-run: never flash firmware, run diagnostics only")
    ap.add_argument("--remote", help="Override git remote URL (default: origin of this repo)")
    args = ap.parse_args()

    if not args.watch and not args.once:
        args.once = True

    stop_on_clean = not args.keep_watching
    jobs_done = 0

    lock_fp = acquire_lock()
    try:
        remote_url = args.remote or detect_remote_url()
        ensure_hil_repo(remote_url)
        write_state("idle")
        log(
            f"Ready (remote={remote_url}, mode={'watch' if args.watch else 'once'}, "
            f"max_jobs={args.max_jobs or 'unlimited'}, stop_on_clean={stop_on_clean}, "
            f"max_cpu={args.max_cpu}%, no_flash={args.no_flash})"
        )

        while True:
            job = next_pending_job(args)
            if job and job.get("_halt"):
                log(f"Remote halt received: {job.get('reason')} — stopping cleanly.")
                break
            if job:
                outcome = execute_job(job, args)
                if outcome == "halt_error":
                    log("Runner HALTED due to flash/reboot verification error. Fix/inspect FM-1 before restarting.")
                    sys.exit(1)
                jobs_done += 1
                if args.once:
                    break
                if outcome == "clean" and stop_on_clean:
                    log("ALL TESTS PASSED WITH ZERO ISSUES — stopping watch loop cleanly!")
                    break
                if args.max_jobs > 0 and jobs_done >= args.max_jobs:
                    log(f"Reached --max-jobs {args.max_jobs} ({jobs_done} job(s) completed) — stopping cleanly.")
                    break
            else:
                if args.once:
                    log("No pending HIL jobs on origin/hil.")
                    break
                time.sleep(max(5, args.poll_sec))
    except KeyboardInterrupt:
        log("Stopped by user (Ctrl-C).")
    finally:
        write_state("stopped")
        lock_fp.close()


if __name__ == "__main__":
    main()
