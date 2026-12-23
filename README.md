<p align="center">
  <img src="docs/img/flare_logo.png" width="180" alt="Flare" style="image-rendering: pixelated;" />
</p>

# Flare

**Flare** is an Elektron-inspired 8-track drum machine and groovebox firmware for the **M-VAVE FM-1** — sibling to **[Crescent](https://github.com/dr-saff/crescent)**, by **Dr. Saff**. It combines an instant zero-shift hardware workflow (16 white-key steps with hold-and-turn Parameter Locks, 11 black-key tracks and FX busses) with LXR-02 drum synthesis, 44.1 kHz silky cymbals and hi-hats, Crescent's original engines & stereo FX, and a dual-core analog-driven master bus.

- **Elektron 27-key workflow:** 16 white keys = **128-step P-Lock sequencer** (`OCT-`/`OCT+` pages `1–8`; hold any step + turn any knob to lock); 11 black keys = **8 free monophonic tracks (`T1`–`T8`) + `FX1` + `FX2` + `MST`**, with Analog Rytm **`PLAY` / `SEL` / `MUTE`** modes cycled via `HOME`.
- **18 Track Machines:** **Erica Synths / Sonic Potions LXR-02** drum DSP ports (`LXR DRUM`, `LXR SNARE`, `LXR FM`, `LXR CYM`), a **44.1 kHz CC0 silky cymbal & drum sample bank** (`SAMPLE` — 12 rides, hats, crashes, rimshot & clap), **Crescent originals** (`DRYAD`, `RAINS`, `RIFTIA`, `SWARMZ`, `TRYAD`), **Mutable Instruments Rings** (`RINGY`), and **7 curated Plaits engines** (`BD`, `SD`, `HH`, `VA`, `FM`, `NOISE`, `MODAL`).
- **Per-track shaping + Dual Core-2 Send Busses & Master:** Every track gets a **6-mode self-oscillating filter** with exponential **Glide**, an `AD`/`AHD`/`GATE` **Amp Envelope** with **Choke Groups**, a 2-page **`BARK`** insert distortion + Ring Mod, and an independent **LFO**. Two Core-2 stereo send busses run **`FX1`** (`BEADY`, `CLOUDY`, `PING PONG`, `SAP`, `TAPE DLY`, `TRYAD`) and **`FX2`** (Clouds **`REVERB`**), summed into a **2× oversampled Analog Master Drive** and **Sidechain Master Compressor** — all P-lockable per step.

<p align="center">
  <img src="docs/img/home.png" width="210" alt="Flare Home 8-track mixer" style="image-rendering: pixelated;" />
  <img src="docs/img/edit_snare.png" width="210" alt="Plaits Snare Drum native 1:1 visual" style="image-rendering: pixelated;" />
  <img src="docs/img/edit_rains.png" width="210" alt="Rains droplet synthesizer" style="image-rendering: pixelated;" />
  <br />
  <img src="docs/img/trig.png" width="210" alt="Elektron TRIG 4x4 step grid" style="image-rendering: pixelated;" />
  <img src="docs/img/flt.png" width="210" alt="6-mode self-oscillating filter with glide" style="image-rendering: pixelated;" />
  <img src="docs/img/bark.png" width="210" alt="Per-track Bark distortion and ring mod" style="image-rendering: pixelated;" />
  <br />
  <img src="docs/img/fx1_tape.png" width="210" alt="FX1 Tape Delay send bus" style="image-rendering: pixelated;" />
  <img src="docs/img/fx2_reverb.png" width="210" alt="FX2 Clouds Reverb send bus" style="image-rendering: pixelated;" />
  <img src="docs/img/master.png" width="210" alt="Master analog drive and sidechain compressor" style="image-rendering: pixelated;" />
</p>

- **[Try Flare in your browser](https://dr-saff.github.io/flare/emu-dev/)** — runs the real firmware compiled to WebAssembly, with audio (boots into `01 SOLAR DUB`).
- **[Install on your FM-1 (dev)](https://dr-saff.github.io/flare/install-dev/)** — one-click Web MIDI installer (Chrome / Edge over USB; can also restore stock firmware).
- **[User Manual](flare/docs/MANUAL.md)** (also published at **[dr-saff.github.io/flare/manual/](https://dr-saff.github.io/flare/manual/)**) — full screen map, Elektron P-lock workflow, machine & FX reference, hardware notes, and rescue mode.

---

## Features

- **18 Free Monophonic Track Machines (`EDIT`):** Assign any machine to any of `T1`–`T8` (`PRESET` picks machine alphabetically, `SELECT` sets Pitch `-24..+24 st`, `ALGORITHM` picks sample/model/morph/twist/decay, `K1`–`K4` control machine parameters):
  - **LXR-02 Drum DSP (`LXR CYM`, `LXR DRUM`, `LXR FM`, `LXR SNARE`):** Adapted from Erica Synths / Sonic Potions LXR-02 (`GPL-3.0-only`).
  - **44.1 kHz Silky Sample Machine (`SAMPLE`):** 12 CC0 4-bit IMA-ADPCM cymbals and drums streamed directly from flash (`FLAT RIDE`, `JAZZ RIDE`, `RIDE BELL`, `SIZZLE CR`, `AC CHH`, `AC H-OPEN`, `AC RIM`, `909 CHH`, `909 OHH`, `909 RIDE`, `909 CRASH`, `909 CLAP`) with per-step P-lockable sample flipping (`SMPL`), `TUNE`, `START`, `DECAY`, and `SHIM` air shelf.
  - **Crescent Originals (`DRYAD`, `RAINS`, `RIFTIA`, `SWARMZ`, `TRYAD`):** Exact Crescent DSP, parameter ranges, 18 exotic tuning worlds on `RIFTIA`/`SWARMZ`, continuous cross-material `MORPH`/`BODY`, and live visuals.
  - **Ringy (`RINGY`):** Vendored Mutable Instruments Rings (`FM VOICE`, `MODAL`, `STRING`, `SYMPATH`) with MI Rings `DAMP` polarity (`0%` damped → `100%` open).
  - **Curated Plaits (`PL BD`, `PL FM`, `PL HH`, `PL MODAL`, `PL NOISE`, `PL SD`, `PL VA`):** Vendored Mutable Instruments Plaits v1.2 with Crescent's exact parameter mappings and bespoke live visuals (including native 1:1 transparent 3D Snare).
- **Per-Track Shaping (`ENV`, `SEL`, `FX`, `LFO`):**
  - **`ENV`:** `AD` / `AHD` / `GATE` amp envelope with continuous `EXP`–`LIN`–`LOG` curve and choke groups (`OFF`, `G1`, `G2`).
  - **`SEL` (Filter & Glide):** Crescent's 6-mode self-oscillating `filter_multi` (`BP 12`, `COMB`, `HP 12`, `LP 12`, `LP 24`, `NOTCH` with bipolar resonance on `COMB`/`NOTCH`), bipolar filter envelope (`F ENV`, `F DEC`), `KEYTRK`, and per-track exponential **`GLIDE`** (`OFF`, `5 ms – 1.5 s`, P-lockable).
  - **`FX` (`BARK` Insert):** Dedicated per-track 2-page distortion + Ring Mod (`BYPASS`, `CRUSH`, `DRYAD`, `FOLD`, `FUZZ`, `HARD`, `S-CURVE`, `SHRED`, `TRI`, `TUBE`) with `PRE`/`POST` filter routing.
  - **`LFO`:** 7-shape per-track modulator (`EXP`, `RAMP`, `S&H`, `SAW`, `SIN`, `SQR`, `TRI`), `FREE` or `SYNC` (`4B..1/32`), 4 trigger modes (`FREE`, `HOLD`, `ONE`, `TRIG`), and 13 targets.
- **128-Step Polyrhythmic & Euclidean Elektron Sequencer (`ARP` = `TRIG`, `SEQ` = `EUCLID` / `STEP`):**
  - Per-track non-destructive **`EUCLID`** mode (`PULSES`, clockwise `ROTATE`, nested Euclidean **`ACCENT`** ring, per-track `PROB`, live circular polygon visual, full compatibility with per-step P-locks & `TRIG` note locks) alongside **`STEP`** mode, independent `1–128` step lengths per lane (`T1`–`T8`, `FX1`, `FX2`, `MST`), per-track clock dividers (`1/4x`, `1/2x`, `1x`, `2x`), per-step `NOTE`, `N.LEN` (`TRIG`, `1/8..64`, `INF`), `PROB` / Elektron conditions (`1:2..4:4`, `FILL`, `!FILL`), `MICRO` (`-7..+7`), `RETRIG` (`1x..4x`), `VEL`, and up to **1024 sparse P-locks**.
- **Dual Core-2 Stereo Send Busses & Master Bus (Black Keys `9–11`):**
  - **`FX1` (Send A):** Crescent's exact **`BEADY`** (4 qualities + Delay Mode + `NOTE` seeding + Page 2), **`CLOUDY`** (`GRANULAR`, `LOOP`, `STRETCH` + Page 2), **`PING PONG`**, **`SAP`** (5 botanical modes: `BURL`, `CONE`, `LATEX`, `SLICE`, `WOUND`), **`TAPE DLY`** (0–110% feedback, wear, +22 dB bias drive + Page 2 varispeed/freeze), and **`TRYAD`** (pitch-tracked + `CYCLE` hold).
  - **`FX2` (Send B):** Crescent Clouds **`REVERB`** (`DARK`, `HALL`, `PLATE`, `ROOM`, `DECAY`, `LO DMP`, `HI DMP`, `DIFFUS`, `WIDTH` `0–200%`).
  - **`MST` (Master):** 2× oversampled Analog Drive (`HARD`, `TAPE`, `TUBE`, `WARM`) + Sidechain Master Compressor (`OFF`, `HPF`, `T1`, `T1+T2`, `T2`) with live curve and gain-reduction metering.
- **16-Slot OTA-Safe Pattern Bank (`SAVE`) & USB Audio:** Exact Crescent `PATTERNS` UI with `00 INIT PATCH` (all sends zeroed), 4 pre-seeded factory grooves (`01 SOLAR DUB`, `02 SILKY JAZZ`, `03 LXR ACID`, `04 DRIFT RAIN`), Quick-Save (`SAVE` hold) / Quick-Restore (`HOME + SAVE`), automatic boot reload of the last loaded pattern, per-core `GLO → PERF` telemetry, MIDI Start/Stop/Continue & Note-On input, and 44.1 kHz stereo USB audio recording (`FLARE FM-1`).

---

## Building & Installing from Source

Flare builds on [`fm1-base`](https://github.com/charlesvestal/fm1-base). After cloning with submodules (`git clone --recursive`) and setting up the JieLi toolchain and AC79 SDK:

```sh
# Build native host simulator & tests (no JieLi toolchain required)
python3 tools/build.py flare --host
./flare/build/host/flare_host flare/tests/core.txt /tmp/flare_out

# Build FM-1 firmware package (flare/build/flare.fwsc)
python3 tools/build.py flare

# Build browser WASM emulator (requires Emscripten)
python3 tools/build.py flare --web

# Flash over USB
python3 tools/fm1_install.py flare/build/flare.fwsc --yes
```

> **Rescue mode:** If anything ever goes wrong after flashing, hold **OCT-** while powering on the FM-1 to enter update-only mode and re-flash.

---

## Open-Source Credits & License

Flare is free software licensed under the **GNU General Public License v3.0 only (`GPL-3.0-only`)** — see [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md). It builds on:

- **[LXR-02 Drum DSP](https://github.com/erica-synths/lxr-desktop-app)** by **Erica Synths / Sonic Potions** (`GPL-3.0-only`).
- **[Mutable Instruments Eurorack](https://github.com/pichenettes/eurorack)** by **Emilie Gillet** (MIT) — Plaits, Rings, Clouds, and `stmlib` DSP.
- **[Crescent](https://github.com/dr-saff/crescent)** by **Dr. Saff** (MPL-2.0, combined under `GPL-3.0-only`) — Rains, Dryad, Tryad, Riftia, Swarmz, Sap, Bark, 6-mode `filter_multi`, Tape/Beady/Cloudy FX, and UI architecture.
- **[Virtuosity Drums](https://github.com/sfzinstruments/virtuosity_drums)** (Versilian Studios & Karoryfer Samples, **CC0 1.0**) & **[0x808](https://github.com/averagenative/0x808)** (**Public Domain / CC0**) — 44.1 kHz factory cymbal & drum samples.
- **[fm1-base](https://github.com/charlesvestal/fm1-base)** by **Charles Vestal** (MPL-2.0), **[felucca-bsp](https://github.com/hugelton/felucca-bsp)** by **Leo Kuroshita / Hügelton Instruments** (`GPL-3.0`), and **[Melodee](https://github.com/keremimo/melodee)** by **Kerem Kilic (`keremimo`)** (MPL-2.0) — platform layer, BSP, second core, host simulator, WebAssembly emulator, and Web MIDI installer.
- **Fonts:** Barlow Semi Condensed (SIL OFL 1.1).

---

## Contact

- **Elektronauts:** [@dr_saff](https://www.elektronauts.com/u/dr_saff)
- **YouTube:** [@drsaff](https://youtube.com/@drsaff)

*M-VAVE, FM-1, Erica Synths, LXR, LXR-02, Elektron, and Mutable Instruments are trademarks of their respective owners. Flare is an independent open-source project and is not affiliated with any of them.*
