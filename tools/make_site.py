#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 Charles Vestal (from fm1-ctl and fm1-fomni)
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments (product_of, strip_module: Felucca's)
"""Make a firmware's site (GitHub Pages) from its app directory and a release package:

  index.html                  the front page (APP_DIR/site/landing.md, with {{VERSION}} and {{PKG}} filled in; its
                              images from APP_DIR/site/img)
  install/index.html          the web installer (web/installer.html, with fm1ports.js, fm1pkg.js, fm1ota.js and the
                              package's metadata inlined; Chrome or Edge, Web MIDI)
  manual/index.html, img/     the manual (APP_DIR/docs/MANUAL.md, its images from APP_DIR/docs/img), if there is one
  emu/                        the firmware in the browser (APP_DIR/build/emu: tools/build.py APP_DIR --web)
  words/                      the screen reader's words files (APP_DIR/web/words), every one ever made
  mirror/index.html           the screen mirror (web/mirror/index.html, with fm1ports.js inlined), with mirror = true
  companion/                  the companion page (web/companion/: index.html, companion.js, zip.js; web/fm1ports.js at
                              the site's top, which companion.js imports), with companion = true
  backup/index.html           backup and restore in the browser (web/backup/index.html, with fm1ports.js inlined), with
                              backup = true: its magic and version from APP_DIR/app.h (APP_BACKUP_MAGIC, APP_BACKUP_VERSION)
  firmware/NAME-VERSION.fwsc  the package the installer writes; also the download
  firmware/NAME-VERSION-res.bin  the resource region (fm1.toml resources), when PKG_STEM-res.bin is beside the
                              package (tools/build.py): the installer writes it after the firmware
  firmware/m-bootloader-X.Y.fwsc  m-bootloader (MIT), which the installer offers after the firmware

  tools/make_site.py APP_DIR APP_DIR/build/NAME-VERSION.fwsc VERSION OUT_DIR

The package must be a release build (tools/build.py APP_DIR --release VERSION): its identity, fm1.toml's id_prefix and
six digits, is what the installer checks the download against and what the FM-1 reports after the install. From
fm1.toml: name, tagline, repo (the source's URL), licence, credits (a sentence for the installer's footer); with
backup = true, backup_ext (the files' extension, default "bak") and backup_holds (what a backup holds, a phrase for
the page: "the songs and the settings"). tool_pages(APP_DIR) gives those two pages filled in, for a firmware's own
site tool."""
import hashlib
import html as html_mod
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
MBOOT_VERSION = "2.4"                             # web/m-bootloader/fm1-uboot-X.Y.fwsc: a new release is a new file and this
sys.path.insert(0, str(SRC / "tools"))
from build import read_conf  # noqa: E402

BLOCKS, BLK, KEEP = 20, 0x30, 0x2F


def strip_module(src):
    """an ES module's text as plain script: no export, no import (to inline it in a page)"""
    src = re.sub(r"^export\s+", "", src, flags=re.M)
    return re.sub(r"^import .*?;\n", "", src, flags=re.M)


def product_of(raw):
    """the package identity: one marker byte after each of the first 20 blocks (fm1pkg.js productOf)"""
    return "".join(chr((m - i - 1) & 0xFF) for i in range(BLOCKS) if (m := raw[i * BLK + KEEP]) != 0x7D)


def ports_js():
    """web/fm1ports.js (finding FM-1s on Web MIDI) as plain script, for a page's {{PORTS_JS}}"""
    return strip_module((SRC / "web" / "fm1ports.js").read_text(encoding="utf-8"))


def panel_js():
    """web/fm1panel.js (the panel's drawing and lights) as plain script, for a page's {{PANEL_JS}}"""
    return strip_module((SRC / "web" / "fm1panel.js").read_text(encoding="utf-8"))


def fill(html, values, what):
    """a page's {{KEY}}s filled in; every one must be"""
    for key, val in values.items():
        html = html.replace("{{" + key + "}}", val)
    left = sorted(set(re.findall(r"\{\{[A-Z_]+\}\}", html)))
    if left:
        raise SystemExit(f"{what}: {' '.join(left)} not filled in")
    return html


def backup_values(app, conf):
    """the backup page's values: the app's magic and version (app.h), the name, the identity, the files"""
    src = (Path(app) / "app.h").read_text(encoding="utf-8")
    m = re.search(r"#define\s+APP_BACKUP_MAGIC\s+0x([0-9A-Fa-f]{8})u?", src)
    v = re.search(r"#define\s+APP_BACKUP_VERSION\s+(\d+)u?", src)
    if not m or not v:
        raise SystemExit(f"{app}/app.h: backup = true needs APP_BACKUP_MAGIC 0x........u and APP_BACKUP_VERSION N")
    magic = int(m.group(1), 16).to_bytes(4, "little").decode("ascii")
    name = conf.get("name", Path(app).name)
    return {"NAME": name, "ID": conf.get("id_prefix", ""), "MAGIC": magic, "BACKUP_VERSION": v.group(1),
            "EXT": conf.get("backup_ext", "bak"), "HOLDS": conf.get("backup_holds", f"everything {name} saves"),
            "EXTRA": "", "EXTRAS_JS": "const EXTRAS = [];",
            "TERMINAL": "You can also back up from a terminal. Run <code>python3 tools/fm1_backup.py</code> in fm1-base's "
                        "repository. It does the same, and makes the same files."}


def tool_pages(app, conf=None, values=None):
    """{"mirror/index.html": html, "backup/index.html": html, "companion/...": ...}, as fm1.toml asks (mirror, backup,
    companion), filled in; values:
    the firmware's own, over the defaults (EXTRA: its notes; EXTRAS_JS: its own sections, web/backup/index.html)"""
    app = Path(app).resolve()
    conf = conf or read_conf(app / "fm1.toml")
    out = {}
    if conf.get("mirror"):
        out["mirror/index.html"] = fill((SRC / "web" / "mirror" / "index.html").read_text(encoding="utf-8"),
                                        dict({"NAME": conf.get("name", app.name), "PORTS_JS": ports_js(), "PANEL_JS": panel_js()},
                                             **(values or {})),
                                        "web/mirror")
    if conf.get("backup"):
        out["backup/index.html"] = fill((SRC / "web" / "backup" / "index.html").read_text(encoding="utf-8"),
                                        dict(backup_values(app, conf), PORTS_JS=ports_js(), **(values or {})),
                                        "web/backup")
    if conf.get("companion"):                     # (generic: everything it shows comes from the FM-1)
        for f in ("index.html", "companion.js", "zip.js"):
            out[f"companion/{f}"] = (SRC / "web" / "companion" / f).read_text(encoding="utf-8")
        out["fm1ports.js"] = (SRC / "web" / "fm1ports.js").read_text(encoding="utf-8")   # (the module: companion.js
                                                  # imports ../fm1ports.js, as in web/)
    return out


def page(md, dst, conf, home):
    args = [sys.executable, str(SRC / "tools" / "manual_html.py"), str(md), str(dst), "--name", conf["name"],
            "--repo", conf.get("repo", ""), "--tagline", conf.get("tagline", "")]
    subprocess.run(args + (["--home"] if home else []), check=True, capture_output=True)


NUM_VER_RE = re.compile(r"^\d+\.\d+(?:\.\d+)?$")
UNSTABLE_VER = "latest (unstable)"


def ver_sort_key(v):
    nums = [int(x) for x in re.findall(r"\d+", v)]
    return (nums, v)


def main(app, pkg, version, out, prev_dir=None, prev_site=None):
    app, pkg, out = Path(app).resolve(), Path(pkg), Path(out)
    prev_site = Path(prev_site) if prev_site else None
    if prev_dir is None and prev_site and (prev_site / "firmware").is_dir():
        prev_dir = prev_site / "firmware"
    conf = read_conf(app / "fm1.toml")
    conf.setdefault("name", app.name)
    file_name = conf["name"].lower()
    raw = pkg.read_bytes()
    product = product_of(raw)
    is_unstable = version == "unstable"
    id_prefix = conf.get("id_prefix", "FM-1_0")
    id_re = re.compile(re.escape(id_prefix) + r"\d{6}")
    dev_id_re = re.compile(re.escape(id_prefix) + r"(?:00|\d{6})")
    if is_unstable:
        if not dev_id_re.fullmatch(product):
            raise SystemExit(f"{pkg}: identity {product!r}: expected {id_prefix}00 or release identity")
    else:
        if not id_re.fullmatch(product):
            raise SystemExit(f"{pkg}: identity {product!r}: make a release build (tools/build.py {app} --release X.Y)")
    if b"FELUCCA-LOADER-1" not in raw:
        raise SystemExit(f"{pkg}: no update loader in it")
    emu = app / "build" / "emu"
    if not (emu / "app.wasm").exists():
        raise SystemExit(f"no {emu}/app.wasm: run tools/build.py {app} --web (needs Emscripten)")
    unstable_name = f"{file_name}-latest-unstable.fwsc"
    name = unstable_name if is_unstable else f"{file_name}-{re.sub(r'[^A-Za-z0-9.-]', '-', version)}.fwsc"
    if out.exists():
        shutil.rmtree(out)
    for d in ("install", "install-dev", "firmware"):
        (out / d).mkdir(parents=True)
    shutil.copy(pkg, out / "firmware" / name)
    # the resource region beside the package (tools/build.py: fm1.toml resources), checked as the FM-1 checks it
    res_src, res_name = pkg.with_name(pkg.stem + "-res.bin"), Path(name).stem + "-res.bin"
    unstable_res_name = Path(unstable_name).stem + "-res.bin"
    if res_src.exists():
        from fm1_resources import ResError, payload_of
        try:
            payload_of(res_src.read_bytes())
        except ResError as e:
            raise SystemExit(f"{res_src}: {e}")
        shutil.copy(res_src, out / "firmware" / res_name)
    # Prefer FM1B_BUILD (written beside .fwsc by tools/build.py as .build) so the installer matches GLO -> PERF BUILD.
    build_file = pkg.with_suffix(".build")
    pkg_hash = build_file.read_text(encoding="utf-8").strip().upper() if build_file.exists() \
        else hashlib.sha256(raw).hexdigest()[:8].upper()
    prev_entries = {}
    if prev_dir:
        prel_json = Path(prev_dir) / "releases.json"
        if prel_json.exists():
            try:
                for entry in json.loads(prel_json.read_text(encoding="utf-8")):
                    if entry.get("version"):
                        prev_entries[entry["version"]] = entry
            except Exception:
                pass
    if is_unstable:
        unstable_entry = {
            "version": UNSTABLE_VER, "hash": pkg_hash, "product": product,
            "pkg": "../firmware/" + unstable_name,
            "res": ("../firmware/" + unstable_res_name) if res_src.exists() else None,
            "latest": False, "unstable": True,
        }
    else:
        # Preserve an existing dev/unstable build on gh-pages when cutting a stable numbered release on main so
        # experimental features incubating on dev are never overwritten by a stable release.
        prev_u = Path(prev_dir) / unstable_name if prev_dir else None
        if prev_u and prev_u.is_file():
            shutil.copy(prev_u, out / "firmware" / unstable_name)
            prev_u_res = Path(prev_dir) / unstable_res_name
            u_res_url = None
            if prev_u_res.is_file():
                shutil.copy(prev_u_res, out / "firmware" / unstable_res_name)
                u_res_url = "../firmware/" + unstable_res_name
            pu_raw = prev_u.read_bytes()
            pu_meta = prev_entries.get(UNSTABLE_VER, {})
            u_hash = str(pu_meta.get("hash") or hashlib.sha256(pu_raw).hexdigest()[:8]).upper()
            u_prod = str(pu_meta.get("product") or product_of(pu_raw))
            unstable_entry = {
                "version": UNSTABLE_VER, "hash": u_hash, "product": u_prod,
                "pkg": "../firmware/" + unstable_name, "res": u_res_url,
                "latest": False, "unstable": True,
            }
        else:
            shutil.copy(pkg, out / "firmware" / unstable_name)
            if res_src.exists():
                shutil.copy(res_src, out / "firmware" / unstable_res_name)
            unstable_entry = {
                "version": UNSTABLE_VER, "hash": pkg_hash, "product": product,
                "pkg": "../firmware/" + unstable_name,
                "res": ("../firmware/" + unstable_res_name) if res_src.exists() else None,
                "latest": False, "unstable": True,
            }
    # Carry forward ONLY numbered releases (X.Y or X.Y.Z) from gh-pages firmware/ so the dropdown never accumulates
    # replaced unstable or release-candidate builds.
    numbered = []
    if not is_unstable:
        numbered.append({"version": version, "hash": pkg_hash, "product": product, "pkg": "../firmware/" + name,
                         "res": "../firmware/" + res_name if res_src.exists() else None, "latest": True})
    if prev_dir:
        pdir = Path(prev_dir)
        if pdir.is_dir():
            prefix = file_name + "-"
            prev_items = []
            for f in sorted(pdir.glob(f"{prefix}*.fwsc")):
                if f.name in (name, unstable_name):
                    continue
                pver = f.stem[len(prefix):]
                if not NUM_VER_RE.fullmatch(pver):
                    continue
                praw = f.read_bytes()
                if b"FELUCCA-LOADER-1" not in praw:
                    continue
                pprod = product_of(praw)
                if not re.fullmatch(r"FM-1_\d{6,12}", pprod):
                    continue
                pm = prev_entries.get(pver, {})
                phash = str(pm.get("hash") or hashlib.sha256(praw).hexdigest()[:8]).upper()
                shutil.copy(f, out / "firmware" / f.name)
                pres = f.with_name(f.stem + "-res.bin")
                pres_url = None
                if pres.exists():
                    shutil.copy(pres, out / "firmware" / pres.name)
                    pres_url = "../firmware/" + pres.name
                prev_items.append({"version": pver, "hash": phash, "product": pprod, "pkg": "../firmware/" + f.name,
                                   "res": pres_url, "latest": False})
            prev_items.sort(key=lambda r: ver_sort_key(r["version"]), reverse=True)
            numbered.extend(prev_items)
    if numbered:
        for i, r in enumerate(numbered):
            r["latest"] = (i == 0)
        releases = [numbered[0], unstable_entry] + numbered[1:]
    else:
        releases = [unstable_entry]
    primary = releases[0]
    (out / "firmware" / "releases.json").write_text(json.dumps(releases, indent=2) + "\n", encoding="utf-8")
    rfm1_src = pkg.with_suffix(".rfm1")
    if rfm1_src.exists():
        shutil.copy(rfm1_src, out / "firmware" / rfm1_src.name)
    if prev_dir and Path(prev_dir).is_dir():
        prefix = file_name + "-"
        for rf in sorted(Path(prev_dir).glob(f"{prefix}*.rfm1")):
            dst = out / "firmware" / rf.name
            if not dst.exists() and NUM_VER_RE.fullmatch(rf.stem[len(prefix):]):
                shutil.copy(rf, dst)
    # m-bootloader (MIT), which the installer offers to install after the firmware, with its licence
    boot = SRC / "web" / "m-bootloader" / f"fm1-uboot-{MBOOT_VERSION}.fwsc"
    boot_name = f"m-bootloader-{MBOOT_VERSION}.fwsc"
    shutil.copy(boot, out / "firmware" / boot_name)
    shutil.copy(SRC / "web" / "m-bootloader" / "LICENSE", out / "firmware" / "m-bootloader-LICENSE.txt")
    for lic in sorted((SRC / "LICENSES").glob("*.txt")):   # the packages' parts under other licences (the JieLi SDK
        shutil.copy(lic, out / "firmware" / lic.name)      # files, an own-stack build's Apache / BSD parts): beside them
    # the installers: install/ defaults to latest stable numbered release; install-dev/ defaults to dev/unstable
    html = (SRC / "web" / "installer.html").read_text(encoding="utf-8")
    lib = "\n".join(strip_module((SRC / "web" / f).read_text(encoding="utf-8"))
                    for f in ("fm1ports.js", "fm1pkg.js", "fm1ota.js"))
    boot_meta = {"pkg": "../firmware/" + boot_name, "version": MBOOT_VERSION,
                 "sha256": hashlib.sha256(boot.read_bytes()).hexdigest()}
    meta_stable = json.dumps({"channel": "stable", "version": primary["version"], "hash": primary["hash"],
                              "product": primary["product"], "pkg": primary["pkg"], "backup": bool(conf.get("backup")),
                              "res": primary["res"], "releases": releases, "boot": boot_meta})
    meta_dev = json.dumps({"channel": "dev", "version": unstable_entry["version"], "hash": unstable_entry["hash"],
                           "product": unstable_entry["product"], "pkg": unstable_entry["pkg"],
                           "backup": bool(conf.get("backup")), "res": unstable_entry["res"],
                           "releases": releases, "boot": boot_meta})
    for mark in ("/*LIB*/", "/*META*/"):
        if html.count(mark) != 1:
            raise SystemExit(f"web/installer.html must contain {mark} once")
    repo = conf.get("repo", "")
    credits = conf.get("credits", "")
    for key, val in (("RES", conf.get("resources_what", "{{NAME}}'s data")),   # (fm1.toml: what the resource
                     ("RES_JA", conf.get("resources_what_ja", "{{NAME}} のデータ")),   # region holds, in the page's words)
                     ("NAME", conf["name"]), ("REPO", repo), ("REPO_SHORT", re.sub(r"^https?://", "", repo)),
                     ("LICENSE", conf.get("licence", "MPL-2.0")), ("CREDITS", " " + credits if credits else "")):
        html = html.replace("{{" + key + "}}", val)
    # the firmware's own steps around an install (fm1.toml install_app = "web/install_app.js": an expression, an
    # object with before / after; web/installer.html APP), or none
    app_js = (app / conf["install_app"]).read_text(encoding="utf-8") if conf.get("install_app") else "null"
    base_installer = html.replace("/*LIB*/", lib).replace("/*APP*/", app_js)
    (out / "install" / "index.html").write_text(base_installer.replace("/*META*/", meta_stable), encoding="utf-8")
    (out / "install-dev" / "index.html").write_text(base_installer.replace("/*META*/", meta_dev), encoding="utf-8")

    # Public stable pages (index.html, img/, manual/, emu/, sampler/, presets/):
    # On unstable/dev publishes, preserve the live stable site from prev_site so experimental dev docs & emulator
    # never leak to the public landing/manual/emu URLs, and publish the dev emulator to emu-dev/ instead.
    preserve_stable = is_unstable and prev_site is not None and (prev_site / "index.html").is_file()
    manual = app / "docs" / "MANUAL.md"
    if preserve_stable:
        shutil.copy(prev_site / "index.html", out / "index.html")
        for sub in ("img", "manual", "emu", "sampler", "presets"):
            src_sub = prev_site / sub
            if src_sub.is_dir():
                shutil.copytree(src_sub, out / sub)
        shutil.copytree(emu, out / "emu-dev")
    else:
        landing = app / "site" / "landing.md"
        if not landing.exists():
            raise SystemExit(f"no {landing}: the site's front page")
        landing_ver = numbered[0]["version"] if numbered else UNSTABLE_VER
        landing_pkg = Path(numbered[0]["pkg"]).name if numbered else unstable_name
        filled = out / "_landing.md"                    # the version and the package's file name, known only now
        filled.write_text(landing.read_text(encoding="utf-8").replace("{{VERSION}}", landing_ver).replace("{{PKG}}", landing_pkg),
                          encoding="utf-8")
        page(filled, out / "index.html", conf, True)
        filled.unlink()
        if (app / "site" / "img").is_dir():
            shutil.copytree(app / "site" / "img", out / "img")
        if manual.exists():
            (out / "manual").mkdir()
            page(manual, out / "manual" / "index.html", conf, False)
            if (app / "docs" / "img").is_dir():
                shutil.copytree(app / "docs" / "img", out / "manual" / "img")
        shutil.copytree(emu, out / "emu")
        if is_unstable:
            shutil.copytree(emu, out / "emu-dev")
        elif prev_site and (prev_site / "emu-dev").is_dir():
            shutil.copytree(prev_site / "emu-dev", out / "emu-dev")
        sampler_src = SRC / "web" / "sampler"
        if sampler_src.is_dir():
            shutil.copytree(sampler_src, out / "sampler")
        presets_src = SRC / "web" / "presets"
        if presets_src.is_dir():
            shutil.copytree(presets_src, out / "presets")

    # Hardware performance & USB audio stress suite (works on both stable & dev builds, mobile & desktop Chrome)
    stress_src = SRC / "web" / "stress"
    if stress_src.is_dir():
        shutil.copytree(stress_src, out / "stress")

    # Inject Stable <-> Latest dev build switcher into both emu/ and emu-dev/ (idempotent across preserved stable copies)
    stable_lbl = f"Stable (v{numbered[0]['version']})" if numbered else "Stable"
    has_dev_emu = (out / "emu-dev" / "index.html").is_file()
    dev_hash = (unstable_entry.get("hash") or "").upper()
    emu_style = (
        "/*EMU_CHAN_STYLE*/\n"
        "header { align-items: center; }\n"
        "header nav { margin-left: auto; display: flex; flex-wrap: wrap; align-items: center; gap: .6rem 1rem; font-size: .92rem; }\n"
        ".chan-switch { display: inline-flex; align-items: center; gap: 2px; padding: 2px; background: var(--card); border: 1px solid var(--rule); border-radius: 999px; }\n"
        ".chan-switch a { text-decoration: none; color: var(--muted); padding: .24em .78em; border-radius: 999px; font-weight: 600; line-height: 1.25; }\n"
        ".chan-switch a:hover { color: var(--ink); }\n"
        ".chan-switch a.on { background: var(--ink); color: var(--ground); }\n"
        ".chan-switch a.on.dev { background: var(--accent); color: var(--ground); }\n"
        ".dev-banner { margin: 0 0 .9rem; padding: .6rem .95rem; background: var(--card); border: 1px solid var(--accent); border-radius: 10px; font-size: .92rem; }\n"
        ".dev-banner strong { color: var(--accent); }\n"
        "/*END_EMU_CHAN_STYLE*/\n"
    )
    def _patch_emu_html(hp: Path, is_dev_page: bool) -> None:
        if not hp.is_file():
            return
        txt = hp.read_text(encoding="utf-8")
        txt = re.sub(r"/\*EMU_CHAN_STYLE\*/.*?/\*END_EMU_CHAN_STYLE\*/\n?", "", txt, flags=re.S)
        txt = txt.replace("</style>", emu_style + "</style>", 1)
        if is_dev_page:
            txt = re.sub(r"<title>([^<]+?) in the browser</title>", lambda m: f"<title>{m.group(1).replace(' (dev)', '')} (dev) in the browser</title>", txt, count=1)
            txt = txt.replace('-emu-store"', '-dev-emu-store"').replace('-dev-dev-emu-store"', '-dev-emu-store"')
        nav_parts = []
        if has_dev_emu:
            s_cls = '' if is_dev_page else ' class="on" aria-current="page"'
            d_cls = ' class="on dev" aria-current="page"' if is_dev_page else ''
            nav_parts.append(
                f'<div class="chan-switch" role="group" aria-label="Emulator build">'
                f'<a href="../emu/"{s_cls}>{html_mod.escape(stable_lbl)}</a>'
                f'<a href="../emu-dev/"{d_cls}>Latest dev</a>'
                f'</div>'
            )
        nav_parts.append('<a href="../">Home</a>')
        nav_parts.append(f'<a href="../{"install-dev" if is_dev_page else "install"}/">{"Install dev" if is_dev_page else "Install"}</a>')
        if (out / "manual").is_dir():
            nav_parts.append('<a href="../manual/">Manual</a>')
        nav_html = f'<!--EMU_CHAN-->\n  <nav aria-label="Build channel and links">{"".join(nav_parts)}</nav>\n<!--/EMU_CHAN-->'
        txt = re.sub(r"<!--EMU_CHAN-->.*?<!--/EMU_CHAN-->", "", txt, flags=re.S)
        txt = txt.replace("</header>", nav_html + "\n</header>", 1)
        txt = re.sub(r"<!--EMU_DEV_BANNER-->.*?<!--/EMU_DEV_BANNER-->\n?", "", txt, flags=re.S)
        if is_dev_page:
            hash_s = f" ({html_mod.escape(dev_hash)})" if dev_hash else ""
            banner = (
                f'<!--EMU_DEV_BANNER--><p class="dev-banner"><strong>Latest dev build{hash_s}</strong> — '
                f'experimental <code>dev</code> branch with upcoming features (Dryads &amp; Tryads, Costeria, '
                f'Rains, Riftia, Parch, Step P-Locks). Switch back to <a href="../emu/">{html_mod.escape(stable_lbl)}</a> '
                f'anytime, or <a href="../install-dev/">install dev on FM-1</a>.</p><!--/EMU_DEV_BANNER-->\n'
            )
            txt = re.sub(r"<main>\s*", "<main>\n" + banner, txt, count=1)
        hp.write_text(txt, encoding="utf-8")

    _patch_emu_html(out / "emu" / "index.html", False)
    _patch_emu_html(out / "emu-dev" / "index.html", True)

    # Cookie-free GoatCounter analytics across landing, manual, emulators, sample manager, preset manager, and stress suite
    gc_tag = '<script data-goatcounter="https://dr-saff.goatcounter.com/count" async src="https://gc.zgo.at/count.js"></script>\n</body>'
    for hp in (out / "index.html", out / "manual" / "index.html", out / "emu" / "index.html",
               out / "emu-dev" / "index.html", out / "sampler" / "index.html", out / "presets" / "index.html",
               out / "stress" / "index.html"):
        if hp.exists():
            txt = hp.read_text(encoding="utf-8")
            if "goatcounter" not in txt and "</body>" in txt:
                hp.write_text(txt.replace("</body>", gc_tag, 1), encoding="utf-8")
    # Merge screen-reader wordlists from both prev_site and current build so both stable and dev emulators find theirs
    (out / "words").mkdir(exist_ok=True)
    for wdir in ([prev_site / "words"] if prev_site else []) + [app / "web" / "words"]:
        if wdir.is_dir():
            for wf in wdir.iterdir():
                if wf.is_file():
                    shutil.copy(wf, out / "words" / wf.name)
    tools = tool_pages(app, conf)
    for p, h in tools.items():
        (out / p).parent.mkdir(parents=True, exist_ok=True)
        (out / p).write_text(h, encoding="utf-8")
    (out / ".nojekyll").write_text("")
    prev_msg = f" (+{len(releases) - 1} prev)" if len(releases) > 1 else ""
    emu_msg = "emu/, emu-dev/, " if (out / "emu-dev").is_dir() else "emu/, "
    print(f"site: {out}: index.html, install/ ({primary['product']}), install-dev/ ({unstable_entry['product']}), "
          f"{'manual/, ' if (out / 'manual').is_dir() else ''}{emu_msg}"
          f"{'sampler/, ' if (out / 'sampler').is_dir() else ''}{'presets/, ' if (out / 'presets').is_dir() else ''}words/, "
          f"{''.join(d + '/, ' for d in dict.fromkeys(p.split('/')[0] for p in tools if '/' in p))}firmware/{name} ({len(raw)} B){prev_msg}"
          f"{f', firmware/{res_name}' if res_src.exists() else ''}")


if __name__ == "__main__":
    args = sys.argv[1:]
    prev_dir = None
    prev_site = None
    while True:
        if "--prev-dir" in args:
            idx = args.index("--prev-dir")
            if idx + 1 >= len(args):
                sys.exit(__doc__)
            prev_dir = args[idx + 1]
            args = args[:idx] + args[idx + 2:]
        elif "--prev-site" in args:
            idx = args.index("--prev-site")
            if idx + 1 >= len(args):
                sys.exit(__doc__)
            prev_site = args[idx + 1]
            args = args[:idx] + args[idx + 2:]
        else:
            break
    if len(args) != 4:
        sys.exit(__doc__)
    main(*args, prev_dir=prev_dir, prev_site=prev_site)
