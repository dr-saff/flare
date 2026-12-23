# Flare (`dr-saff/flare`) — Standing Engineering Rules

## 1. Mandatory Crescent Parity Rule
**Crescent** (`dr-saff/crescent`) is the single source of truth for every shared oscillator, effect, filter, envelope, LFO, visual, and UI convention in Flare. **Only deviate when the user explicitly asks to deviate** (e.g., Flare's 8-track Elektron sequencer workflow, always-visible left `SELECT`/`ALGORITHM` stack, `LXR`/`SAMPLE` machines, `EUCLID` sequencer, `MASTER` bus, and Flare Orange `#FF6B00` / Solar Yellow `#FFD000` palette).

Before implementing or modifying any shared feature, always verify verbatim against Crescent's source (`crescent/crescent/app.c`, `voice.c`, `fx.c`, `lib/`):
- **Knob labels & units:** Copy Crescent's exact labels, value units, symbolic readouts, and bipolarity. **Never fall back to raw `%`** where Crescent displays `ms`/`s`/`INF`, `Hz`/`k`/`LP`/`HP`/`OPEN`/`FLAT`/`WARM`, `dB`, bits (`b`), ratios (`x`), `st`/`c`/`UNI`, `MONO`/`STEREO`/`WIDE`, `NOTE`/`Hz REG`/`Hz RND`, `SPARSE`/`ROOM`/`HALL`/`CLOUD`, `FREE`/`MUT %`/`LOCK`/`SHF %`/`SHUFFLE`, or engine enums (`SAW`/`SQR`/`PW`, `BEAM`/`TUBE`/`DRUM`/`BOWL`, `OCT..MAJ`, etc.).
- **Knob typography:** Both knob labels (`C_GRAY`) and values (`FL_WHITE`) MUST use **`FONT_XS` (12 px)** matching Crescent — never `FONT_T` (10 px).
- **DSP & visuals:** Reuse Crescent's DSP math, knob curves/ranges, 24-sample render cadence, and visualizers verbatim (adjusted only for Flare's palette and right-hand viewport).
- **Alphabetical menus:** Every picker list (`MCH`, `OSCFAM`, `LXR`, `PLAITY`, `EMODE`, `FLT`, `BARK`, `LW`, `LMODE`, `LDEST` after `NONE`, `SEQM`, `FXA`, `FXB`, `MDRV`, `SC` after `OFF`, `GLO`) must remain strictly alphabetical (`menus_alpha == 1`).

## 2. Verification & Publishing Discipline
- Always run `python3 tools/build.py flare --host && ./flare/build/host/flare_host flare/tests/core.txt /tmp/flare_out` and visually inspect screenshots of every modified screen.
- Always run `python3 tools/build.py flare` and confirm zero soft-double routines, call-free `.ram_text`, and healthy free SRAM.
- Batch queued user requests and wait until the queue is empty before rebuilding/publishing `sh tools/publish_site.sh flare unstable`. Never commit `flare/web` or `flare/build`.
