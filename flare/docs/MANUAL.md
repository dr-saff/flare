# Flare User Manual

**Flare** is an Elektron-inspired 8-track drum machine and groovebox firmware for the **M-VAVE FM-1** (sibling to [Crescent](https://github.com/dr-saff/crescent)), by **Dr. Saff**. Like Crescent, Flare uses a zero-shift modal UI — one button per screen, live visualizations, and always-visible performance dials (`SELECT` and `ALGORITHM` stacked on the left above `K1`–`K4`).

![Flare Home mixer screen](img/home.png)

---

## Navigation & Core Controls

| Control | Role |
| --- | --- |
| **Screen buttons** (`HOME`, `EDIT`, `ENV`, `SEL`, `FX`, `LFO`, `ARP`, `SEQ`, `GLO`) | Switch screens (the active screen's button stays lit bright): `HOME` = 8-track Mixer, `EDIT` = Track Machine, `ENV` = Amp Envelope & Choke, `SEL` = Filter & Glide, `FX` = Per-track Insert `BARK` (Page 1 ↔ Page 2), `LFO` = Per-track LFO, `ARP` = `TRIG` Step & P-Lock Editor, `SEQ` = Polyrhythmic Sequencer Overview, `GLO` = Global Settings & Performance Monitor |
| **11 Black Keys** | **Always select tracks/busses silently without triggering audio** (unless in Chromatic Keyboard mode): `F#3..A#4` select tracks `T1`–`T8`; `C#5` opens **Send Bus A (`FX1`)** (second tap toggles Page 1 ↔ Page 2 on `BEADY`, `CLOUDY`, `TAPE DLY`, `TRYAD`), `D#5` opens **Send Bus B (`FX2` Reverb)**, and `F#5` opens **Master (`MST`)** |
| **16 White Keys (`REC` OFF)** | **Track Play / Mute surface** aligned directly below each black key (`F3=T1, G3=T2, A3=T3, C4=T4, D4=T5, F4=T6, G4=T7, A4=T8`, plus `C5=FX1, D5=FX2, F5=MST` in Mute mode). **Last white key `G` (`G5`)** toggles white keys between **Play (`G5` LED ON)** and **Mute (`G5` LED OFF)** from any screen without leaving your current screen |
| **16 White Keys (`REC` ON)** | **Elektron 16-step sequencer** for the active track or bus (`T1`–`T8`, `FX1`, `FX2`, `MST`): tap to toggle a trig on/off; **hold any white step key (even empty) and turn any knob** to create the trig with that Parameter-Lock directly in one gesture; hold a white step key and tap **`HOME`** to clear all P-locks on that step |
| **`REC`** | Short tap toggles **Step Sequencer (`STEP REC`)** on the 16 white keys without changing screens (`REC` LED solid ON); hold `≥ 350 ms` acts as **`FILL`** for `FILL`/`!FILL` trig conditions |
| **`PLAY` + `REC`** | Toggles **Live Record (`LIVE REC`)** (`REC` LED blinks): tapping white track keys (or chromatic keys in `KB` mode) records hits directly into the running sequence |
| **`ARP` + `PLAY`** | Toggles **Chromatic Keyboard mode (`KB MODE`)** from any screen (`OCT-` & `OCT+` LEDs lit): all 27 keys play the selected track chromatically (`OCT-`/`OCT+` shift octave) |
| **`PRESET`** | Picks the active screen's primary machine, filter type, Bark mode, LFO shape, FX algorithm, or pattern slot from a full-height alphabetical list (inert on `HOME` — pattern loading/switching happens only on `SAVE`) |
| **`SELECT` (top-left dial)** | Always-visible top-left dial directly above `ALGORITHM`: `HOME` Swing, `EDIT` Pitch (`-24..+24 st`), `ENV` Curve, `SEL` Key Tracking, `FX` Ring Mod Mix, `LFO` Destination list, `ARP`/`TRIG` Note (track or held step), `SEQ` Length, `FX1`/`FX2` Return level, `MST` Sidechain Source, `SAVE` Default Template |
| **`ALGORITHM` (mid-left dial)** | Always-visible middle-left dial directly above `K1`: `HOME` Tempo, `EDIT` Sample / Ringy Model / Body / Morph / Mod / Twist / Decay, `ENV` Choke Group, `SEL` Glide (Portamento), `FX` Pre/Post Filter Route, `LFO` Free/Sync, `ARP`/`TRIG` Note Length, `SEQ` Clock Divider, `FX1` Sub-mode / Quality / Morph / Tone, `FX2` Stereo Width, `MST` Bus On/Bypass, `SAVE` Bank Jump |
| **`K1`–`K4`** | Main performance knobs for the current screen (always P-lockable while holding any white step key in `STEP REC`) |
| **`OCT-` / `OCT+`** | Step between pattern pages **`1/8..8/8`** (up to **128 steps** per lane; pressing `OCT+` past the current lane length automatically extends that lane in 16-step increments), or shift keyboard octave in `KB` mode |
| **`PLAY`** | Starts / stops the pattern transport |
| **`SAVE`** (short tap) | Opens the **`PATTERNS`** browser (`00 INIT PATCH` + 16 OTA-safe flash pattern slots); while on `PATTERNS`, stores / confirms / commits rename |
| **`SAVE`** (hold `≥ 450 ms`) | Glitch-free **Quick-Save** of the current Working Pattern to flash |
| **`HOME` + `SAVE`** | **Quick-Restore** from the last saved working pattern without losing your current screen |

---

## The 27-Key Elektron Workflow

Flare repurposes the FM-1's 27-key keyboard into a tactile Elektron groovebox surface that never forces you to leave your current editing screen:

- **11 Black Keys = Always Silent Track & Bus Select:**
  - `F#3`, `G#3`, `A#3`, `C#4`, `D#4`, `F#4`, `G#4`, `A#4` silently select **Tracks `T1`–`T8`** without triggering sound. Every track is completely free — load any of Flare's 18 drum, sample, or synth machines on any track.
  - `C#5` opens **`FX1` (Send Bus A)**, `D#5` opens **`FX2` (Send Bus B — Reverb)**, and `F#5` opens **`MST` (Master Drive & Sidechain Compressor)**.
- **White Keys (`REC` OFF) = Aligned Track Play & Instant Mute:**
  - The white key directly below/left of each track's black key acts as its drum pad: **`F3`=T1, `G3`=T2, `A3`=T3, `C4`=T4, `D4`=T5, `F4`=T6, `G4`=T7, `A4`=T8** (plus `C5`=FX1, `D5`=FX2, and `F5`=MST in Mute mode).
  - Tap the **last white key `G` (`G5`)** to toggle between **PLAY (`G5` LED ON)** — auditioning or finger-drumming tracks live without losing your selected track — and **MUTE (`G5` LED OFF)** — instant performance mutes (lit white keys = active, unlit = muted) from any screen.
- **White Keys (`REC` ON) = 128-Step Parameter-Lock Sequencer:**
  - Tap **`REC`** from any screen to toggle the 16 white keys into the **16-step sequencer** (`REC` LED solid ON). Each of the 11 lanes (`T1`–`T8`, `FX1`, `FX2`, `MST`) has its own independent length (`1–128` steps), paged via **`OCT-` / `OCT+`**.
  - **Tap** a white key to toggle a step on or off (step LEDs mirror active trigs and invert as the playhead passes).
  - **Hold any white key (active or empty) + turn any knob** on any screen (`EDIT`, `ENV`, `SEL`, `FX`, `LFO`, `ARP`, `HOME`, `FX1`, `FX2`, `MST`) to create the trig with that **Parameter Lock** in one gesture (the locked dial lights **Solar Yellow** while the step is held; locked steps show a black center square on `TRIG`).
  - **Hold a white key + tap `HOME`** to clear all P-locks on that step cleanly (`LOCK CLR`).
- **Live Record (`PLAY` + `REC`) & Chromatic Keyboard (`ARP` + `PLAY`):**
  - Press **`PLAY` + `REC`** to toggle real-time **Live Record** (`REC` LED blinks).
  - Press **`ARP` + `PLAY`** from any screen to toggle **Chromatic Keyboard mode (`KB MODE`)**, turning all 27 keys into a melodic keyboard for the active track (`OCT-`/`OCT+` shift octave, works with legato glide and `LIVE REC`).

---

## Screens

### HOME — 8-Track Mixer & Performance Modes
![Flare Home mixer screen](img/home.png)

Shows live peak and level bars for all 8 tracks (`T1`–`T8`) with 2-letter machine tags, active pattern badge (`P01..P16` or `P00` for `INIT PATCH`), and current keyboard mode (`PLAY`, `MUTE`, `STEP`, `LIVE`, or `KB`).
- **`SELECT` (`SWING`):** Global swing (`50%–75%`).
- **`ALGORITHM` (`TEMPO`):** Global tempo (`40–240 BPM`).
- **`K1`–`K4` (for selected track, all P-lockable):** `LEVEL` (`0–100%`), `PAN` (`-50..C..+50`), `SEND A` (`0–100%` into `FX1`), `SEND B` (`0–100%` into `FX2` Reverb).

---

### EDIT — Track Machines (35 Engines)
![Plaits Snare Drum](img/edit_snare.png)
![Rains droplet synthesizer](img/edit_rains.png)
![Swarmz oscillator](img/edit_swarmz.png)
![Sample machine Flat Ride](img/edit_sample.png)

`PRESET` opens a grouped two-column menu across **9 alphabetical instrument families** (`DRYADS`, `LXR`, `PLAITY`, `RAINS`, `RIFTIA`, `RINGY`, `SAMPLE`, `SWARMZ`, `TRYADS`) for the active track (`T1`–`T8`); `SELECT` sets **`PITCH`** (`-24..+24 st`, P-lockable); `ALGORITHM` opens the secondary variant menu (`LXR`, `PLAITY`, `RINGY`, `SAMPLE`) or dials the engine's material morph / mod / twist; `K1`–`K4` control the machine's four primary parameters (all P-lockable and aligned with Crescent's parameter names, value labels, and DSP):

- **`LXR` (LXR-02 Drum DSP — `ALGORITHM` picks `CYMBAL`, `DRUM`, `FM`, `SNARE`):** Ported from Erica Synths / Sonic Potions LXR-02 drum synthesis:
  - **`CYMBAL`:** Metallic 6-oscillator cymbal/hat generator (`RATIO1`, `RATIO2`, `METAL`, `SHIM`).
  - **`DRUM`:** Punchy pitch-swept analog/FM kick & tom (`SWEEP`, `FM AMT`, `FM RAT`, `CLICK`).
  - **`FM`:** 2-operator percussive FM voice (`RATIO`, `INDEX`, `SWEEP`, `SNAP`).
  - **`SNARE`:** Dual-body resonant snare with noise burst (`SNAP`, `TONE`, `BODY`, `WIRE`).
- **`SAMPLE` (44.1 kHz 4-Bit IMA-ADPCM Factory Bank, CC0):** 12 full-bandwidth rides, hats, crashes, rimshots, and claps streamed directly from resource flash with zero SRAM copy (`ALGORITHM` `SMPL` picks the sample slot, P-lockable for sample-flipping on any step!; `K1` `TUNE` `-12..+12 st`, `K2` `START`, `K3` `DECAY`, `K4` `SHIM` high-shelf air boost):
  1. `FLAT RIDE` (1.55 s) — Virtuosity Drums silky jazz flat ride
  2. `JAZZ RIDE` (1.45 s) — Virtuosity Drums warm jazz ride
  3. `RIDE BELL` (1.10 s) — Virtuosity Drums cutting ride bell
  4. `SIZZLE CR` (1.35 s) — Virtuosity Drums sizzle crash
  5. `AC CHH` (0.22 s) — Virtuosity Drums acoustic closed hi-hat
  6. `AC H-OPEN` (0.55 s) — Virtuosity Drums acoustic half-open hi-hat
  7. `AC RIM` (0.25 s) — Virtuosity Drums acoustic cross-stick rimshot
  8. `909 CHH` (0.18 s) — Classic 909 closed hi-hat
  9. `909 OHH` (0.55 s) — Classic 909 open hi-hat
  10. `909 RIDE` (0.95 s) — Classic 909 ride cymbal
  11. `909 CRASH` (0.95 s) — Classic 909 crash cymbal
  12. `909 CLAP` (0.32 s) — Classic 909 handclap
- **Crescent Original Engines (`DRYADS`, `RAINS`, `RIFTIA`, `SWARMZ`, `TRYADS`):**
  - **`DRYADS`:** Two coupled physical-modeling resonators driven into mutual feedback and asymmetric analogue overdrive (`COUPLE` `SOLO..HOWL`, `DRIVE` `CLEAN..BURN`, `RATIO` `0.50x..4.00x`, `FILTER` `DEEP..GLASS`; `ALGORITHM` `MORPH` across 15 cross-material pairs from `WOOD` / `SKIN` / `METAL` / `REED` / `TWIN-T`, P-lockable).
  - **`RAINS`:** Stochastic multi-material droplet synthesizer (`TONE`, `PITCH`, `SCATR`, `FLOW`; `ALGORITHM` `BODY` continuous morph across `ICE`, `METAL`, `CRYSTAL`, `GLASS`, `WOOD`, P-lockable).
  - **`RIFTIA`:** 16-partial additive synthesizer across **18 tuning worlds** (`12-TET`, `JUST`, `PYTHAG`, `MEANTN`, `MINOR`, `FIFTHS`, `WHOLE`, `DIMIN`, `CHROM`, `J.CHRM`, `GOURD`, `PELOG`, `SLENDR`, `OASIS`, `BOHLEN`, `CHLDNI`, `PRIME`, `GOLDEN`) with `CENTR`, `SHAPE`, `TUNING`, `DETUNE`, and `ALGORITHM` `TWIST` (P-lockable).
  - **`SWARMZ`:** Detuned swarm oscillator across the same 18 tuning worlds (`SHAPE`, `SPREAD` with fine 1% low-end resolution below 24%, `TUNING`, `XMOD`; `ALGORITHM` `MOD` cross-mod/topology, P-lockable).
  - **`TRYADS`:** Three coupled resonators in an equilateral feedback triangle with asymmetric analogue overdrive (`COUPLE` `SOLO..STORM`, `DRIVE` `CLEAN..BLAZE`, `RATIO` across 11 voicings `SUB5..2OCT`, `FILTER` `DEEP..GLASS`; `ALGORITHM` `MORPH` across 17 3-body material triples, P-lockable).
- **`RINGY` (Mutable Instruments Rings):** Physical-modeling resonator synth (`ALGORITHM` picks `FM VOICE`, `MODAL`, `STRING`, or `SYMPATH` alphabetically; `K1`–`K4` control `STRUCT` / `CHORD` / `RATIO`, `BRIGHT`, `DAMP` up to `INF`, and `POS` / `FDBK`, following MI Rings `DAMP` polarity `0%` short/damped → `100%` long/open ring).
- **`PLAITY` (Full Mutable Instruments Plaits v1.2 — all 24 alphabetical engines via `ALGORITHM`):** Identical DSP, parameter mappings, value labels, live DX7 patch names / spoken word readouts, and native visuals as Crescent:
  - `ADDITIVE` (`CENTR`, `TILT`, `BUMPS`, `ORGAN`)
  - `BASS DR` (`BRIGHT`, `DECAY`, `ATTACK`, `SYNTH`)
  - `CHIPTUNE` (`ARP`, `WAVE`, `CHORD`, `BASS` — auto-clocked to master tempo)
  - `CHORD` (`INVERT`, `VOICE`, `CHORD`, `BASS`)
  - `FM` (`INDEX`, `FDBK`, `RATIO`, `SUB`)
  - `GRAIN` (`FORMNT`, `WIDTH`, `RATIO`, `VOSIM`)
  - `HI-HAT` (`HPF`, `DECAY`, `NOISE`, `RING`)
  - `MODAL` (`BRIGHT`, `DECAY`, `MATRL`, `MALLET`)
  - `NOISE` (`CLOCK`, `RESO`, `FILTER`, `BANDS`)
  - `PARTICLE` (`DENS`, `FILTER`, `SPREAD`, `DRY`)
  - `PH DIST` (`DEPTH`, `ASYM`, `RATIO`, `SINE`)
  - `SIX-OP 1` / `SIX-OP 2` / `SIX-OP 3` (`BRIGHT`, `ENV`, `PATCH` `#01..#32` with live 10-char DX7 patch name & constellation, `DRIVE`)
  - `SNARE` (`TONE`, `DECAY`, `SNAP`, `SYNTH`)
  - `SPEECH` (`VOICE`, `WORD` / `VOWEL`, `BANK` `FORMNT..SYNTH` with live spoken word readout, `RAW`)
  - `STR MCH` (`FILTER`, `REGIST`, `CHORD`, `CHORUS`)
  - `STRING` (`BRIGHT`, `DECAY`, `INHARM`, `PLUCK`)
  - `SWARM` (`RATE`, `SHAPE`, `SPREAD`, `GRAINS`)
  - `TERRAIN` (`PATH`, `OFFSET`, `MAP`, `FOLD`)
  - `VA VCF` (`CUTOFF`, `WAVE`, `RESO`, `HPF`)
  - `VIRT AN` (`WAVE 1`, `WAVE 2`, `DETUNE`, `RAW`)
  - `WAVSHP` (`FOLD`, `ASYM`, `SHAPE`, `SINE`)
  - `WAVTBL` (`ROW`, `COL`, `BANK`, `LO-FI`)

---

### ENV — Per-Track Amp Envelope & Choke Groups
![Flare Amp Envelope screen](img/env.png)

- **`PRESET`:** Switches envelope mode alphabetically between **`AD`**, **`AHD`**, and **`GATE`** (sustained by `TRIG` `N.LEN`).
- **`SELECT` (`CURVE`):** Morphs envelope curvature continuously from **`EXP`** through **`LIN`** to **`LOG`**.
- **`ALGORITHM` (`CHOKE`):** Assigns the track to a choke group (`OFF`, `G1`, `G2`) — triggering any track in `G1` or `G2` immediately cuts off any other sounding track in the same group (ideal for closed/open hi-hats and rides).
- **`K1`–`K4` (all P-lockable):** `ATTACK`, `HOLD`, `DECAY` (`25 ms – 6.5 s`, max **`INF`** for infinite sustain), and `LEVEL`.

---

### SEL — 6-Mode Self-Oscillating Filter & Portamento
![Flare Filter screen](img/flt.png)

Runs Crescent's exact `filter_multi` DSP with closed-form `|H(jω)|` frequency response display and screaming self-oscillation:
- **`PRESET`:** Picks filter mode alphabetically: **`BP 12`**, **`COMB`**, **`HP 12`**, **`LP 12`**, **`LP 24`**, or **`NOTCH`**.
- **`SELECT` (`KEYTRK`):** Filter keyboard/pitch tracking (`0–100%`).
- **`ALGORITHM` (`GLIDE`):** Per-track exponential **Portamento / Glide** (`OFF`, `5 ms – 1.5 s`, P-lockable) across every machine.
- **`K1`–`K4` (all P-lockable):**
  - `K1` **`CUTOFF`** (`20 Hz – 18 kHz`).
  - `K2` **`RESO`** (becomes bipolar **`FDBK`** `-100%..+100%` on `COMB` and bipolar **`Q`** `-100%..+100%` on `NOTCH`; pushes into self-oscillation at high settings).
  - `K3` **`F ENV`** (bipolar filter envelope depth `-50..+50`).
  - `K4` **`F DEC`** (filter envelope decay `0–100%`).

---

### FX — Per-Track Insert FX (`BARK` Distortion + Ring Mod)
![Flare per-track Bark screen](img/bark.png)

Every track has its own dedicated Crescent **`BARK`** 2-page distortion & ring-modulator insert processor. Tap **`FX`** a second time while on `FX` to flip **`1/2` (Drive/Crush) ↔ `2/2 RM` (Ring Mod)**:
- **`PRESET`:** Picks distortion character alphabetically: **`BYPASS`**, **`CRUSH`** (bitcrusher), **`DRYAD`** (asymmetric triode + West-Coast wavefold + rail sag), **`FOLD`** (foldback), **`FUZZ`** (Crescent filter fuzz), **`HARD`** (hard clip), **`S-CURVE`**, **`SHRED`**, **`TRI`** (tri clip), or **`TUBE`** (Crescent hot asymmetric analog triode).
- **`SELECT` (`RM MIX`):** Series Ring Modulator dry/wet (`0%` = zero-CPU bypass; P-lockable).
- **`ALGORITHM` (`ROUTE`):** Places `BARK` **`PRE`** or **`POST`** the track's filter.
- **Page 1 (`1/2`, all P-lockable):** `K1` `DRIVE` (`RATE` on `CRUSH`), `K2` `LEVEL`, `K3` `BIAS` (`FOLD` on `DRYAD`, `BITS` on `CRUSH`), `K4` `TONE` (`LP` / `FLAT` / `HP`).
- **Page 2 (`2/2 RM`):** `K1` `RM FRQ` (`20 Hz – 4 kHz`), `K2` `RM WAV` (`SIN` / `TRI` / `SQR`), `K3` `RM ORD` (`PRE` RM→Drive / `POST` Drive→RM), `K4` `DRIVE` (P-lockable).

---

### LFO — Per-Track Modulator
![Flare LFO screen](img/lfo.png)

Each track has an independent Crescent-mirror LFO with live anti-aliased waveform / step / Marbles display and live yellow modulation dots on any modulated dial (including global FX1, FX2, and Master bus targets):
- **`PRESET`:** Picks shape alphabetically: **`ASR`**, **`SQUARE`**, **`STEPS`**, **`TRIANGLE`**, or **`WARBLY`**.
- **`SELECT` (`DEST`):** Opens the alphabetical **41-destination** live picker covering `BARK` (`BIAS`, `DRV`, `LVL`, `RM`, `TONE`), `ENV` (`ATK`, `CRV`, `DEC`, `HOLD`), `FLT` (`CUT`, `DEC`, `ENV`, `GLD`, `KEY`, `RES`), `FX1` (`K1`–`K4`, `KA`, `RET`), `FX2` (`DEC`, `DIF`, `HI`, `LO`, `RET`, `WID`), `MIX` (`LVL`, `PAN`, `SA`, `SB`), `MST` (`DRV`, `MIX`, `THR`), and `OSC` (`K1`–`K4`, `KA`, `PITCH` with fine ±5c..±24st stepping). Each row shows the live parameter name for the active machine/effect and dims inactive targets.
- **`ALGORITHM` + `K1`–`K4` (per shape):**
  - **`TRIANGLE` / `SQUARE`:** `ALGORITHM` switches **`CLOCK`** (`HZ` free vs `SYNC` `8 BAR..1/32`, beat-locked during playback); `K1` `RATE`, `K2` `MODE` (`FREE`, `FREE LEG`, `FREE RST`, `NOTE`, `NOTE LEG`), `K3` bipolar `FADE` (`IN` / `OFF` / `OUT`), `K4` bipolar `DEPTH`.
  - **`ASR`:** `ALGORITHM` picks **`TRIG`** mode (`FREE`, `FREE LEG`, `FREE RST`, `NOTE`, `NOTE LEG`); `K1` `ATTACK`, `K2` `SUSTAIN`, `K3` `RELEASE`, `K4` bipolar `DEPTH`.
  - **`STEPS`:** `ALGORITHM` sets **`LEN`** (`1–16` steps); `K1` `RATE` (`1/16..4 BAR`, beat-locked), `K2` `VALUE` (`-100%..+100%` for selected step), `K3` `STEP` cursor, `K4` bipolar `DEPTH`.
  - **`WARBLY` (Marbles Turing-loop modulator):** `ALGORITHM` sets loop **`LEN`** (`1–64`); `K1` hybrid `RATE` (beat-locked synced `4 BAR..1/64` left half, free `15ms..8.0s` right half), `K2` `DEJA VU` (`FRESH` → `LOCK` → `SHUFFLE`), `K3` bipolar `BIAS`, `K4` `SPREAD` (depth / range).

---

### ARP — `TRIG` Step & Parameter-Lock Editor
![Flare TRIG step editor](img/trig.png)

Displays a clean Digitakt-style 4×4 step grid for the active page of the selected track or bus (`T1`–`T8`, `FX1`, `FX2`, `MST`), with orange active steps, yellow live playhead, black center dots on P-locked steps, and a white outline around any held step key. Use **`OCT-` / `OCT+`** to switch pages (`1/8..8/8`).
- **`SELECT` (`NOTE`):** Sets the track's base MIDI note (`C0..C8`), or — while **holding a white step key** (even empty) — creates the trig and P-locks a custom melodic note for that step!
- **`ALGORITHM` (`N.LEN`):** Sets note/gate length (`TRIG` one-shot drum, `1/8`, `1/4`, `1/2`, `3/4`, `1`, `1.5`, `2`, `3`, `4`, `6`, `8`, `12`, `16`, `32`, `64` steps, or `INF` latched; P-lockable per step).
- **`K1`–`K4` (edit while holding any white step key — creates the trig directly if empty):**
  - `K1` **`PROB`:** Per-step trig probability & Elektron conditions (`100%`, `90%`, `75%`, `50%`, `25%`, `10%`, all `X:Y` ratios from **`1:2` through `8:8`**, `FILL`, `!FILL`).
  - `K2` **`MICRO`:** Musical sub-step microtiming nudge (`-1/2`, `-3/8`, `-1/3`, `-1/4`, `-1/6`, `-1/8`, `-1/16`, `0`, `+1/16`, `+1/8`, `+1/6`, `+1/4`, `+1/3`, `+3/8`, `+1/2` of a step — exact 32nd notes, triplets, 64th notes, and pocket humanization).
  - `K3` **`RETRIG`:** Step ratchet / roll (`1x`, `2x`, `3x`, `4x` evenly across the step).
  - `K4` **`VEL`:** Step velocity (`1–127`).

---

### SEQ — Sequencer (`EUCLID` & `STEP`)
![Flare EUCLID circular polygon sequencer](img/euclid.png)
![Flare SEQ polyrhythmic overview](img/seq.png)

`PRESET` switches each voice track (`T1`–`T8`) non-destructively between **`EUCLID`** and **`STEP`** (switching modes never erases your hand-programmed `STEP` trigs!). Both modes share **`SELECT` (`LEN`, `1–128` steps)** and **`ALGORITHM` (`DIV`, `1/4x`, `1/2x`, `1x`, `2x`)** on the left:

- **`EUCLID` (Bjorklund / Euclidean Polyrhythm Generator):** Evenly distributes `PULSES` hits across `LEN` steps with a live antialiased circular polygon, nested accent ring, and rotating playhead spoke. Active Euclidean trigs mirror live onto the 16 white key LEDs and the `ARP`/`TRIG` 4×4 grid — and you can still **hold any white step key and turn any knob** to add per-step P-locks, custom melodic notes, microtiming, retrigs, or step conditions on top of a Euclidean groove!
  - `K1` **`PULSES`** (`0..LEN`): Number of evenly spaced Euclidean hits (clamps automatically when `LEN` shrinks).
  - `K2` **`ROTATE`** (`0..LEN-1`): Rotates the entire rhythm and polygon clockwise by `0..LEN-1` steps.
  - `K3` **`ACCENT`** (`OFF`, `1..PULSES`): Nested Euclidean accent ring distributing high-velocity (`127`) accents evenly across the active pulses while ghosting unaccented pulses for instant groove.
  - `K4` **`PROB`** (`0–100%`): Per-track trigger probability for organic rhythmic variation.
- **`STEP` (Polyrhythmic Step Overview):** Shows all 8 tracks' independent step lengths and live playhead positions side by side for instant polyrhythms:
  - `K1` **`LENGTH`** (`1–128` steps for the selected track or `FX1`/`FX2`/`MST` bus lane), `K2` **`TEMPO`** (`40–240 BPM`), `K3` **`SWING`** (`50%–75%`), `K4` **`PAGE`**.

---

### Send Busses & Master (`FX1` / `FX2` / `MST` — Black Keys 9–11)
![FX1 Tape Delay](img/fx1_tape.png)
![FX1 Beady granular](img/fx1_beady.png)
![FX2 Clouds Reverb](img/fx2_reverb.png)
![Master Drive and Sidechain Compressor](img/master.png)

All stereo send effects and master bus processing run on **Core 2**, and every `K1`–`K4` parameter on Page 1 can be **P-locked step by step** on the `FX1`, `FX2`, and `MST` sequencer lanes!

#### `FX1` (Black Key 9) — Send Bus A
Uses Crescent's exact DSP, hybrid sync/free delay timing (`< 50%` tempo-synced divisions, `≥ 50%` free `ms`), live note seeding (`fx_note_seed`), and visuals. **`SELECT`** controls Bus A **`RET`** (return level). Tap black key 9 (`FX1`) a second time to toggle **`1/2` ↔ `2/2`** on `BEADY`, `CLOUDY`, `TAPE DLY`, and `TRYAD`:
- **`BEADY`** (`ALGORITHM` `QUAL`: `COLD` / `SCORCH` 8-bit µ-law + wow/flutter / `SUNNY` / `TAPE`):
  - **P1:** `TIME` (hybrid sync/free), `SIZE` (reverse grains → forward grains → smooth pitched stereo **`DELAY`** at `≥ 97%`), `DENS` (regular / **`NOTE`** noon grain seeding / random), `SHAPE`.
  - **P2:** `PITCH` (`-24..+24 st`), `FDBK`, bipolar `RND` attenurandomizer, `FREEZ` (`OFF`/`ON`).
- **`CLOUDY`** (`ALGORITHM` `MODE`: `GRANULAR` / `LOOP` / `STRETCH`):
  - **P1:** `POS` (or hybrid `TIME` in `LOOP`), `SIZE`, `DENS` (with `NOTE` seeding in `GRANULAR`) / `FDBK` (`LOOP` & `STRETCH`), `TEXTUR`.
  - **P2:** `PITCH` (`-24..+24 st`), `SMEAR`, `STERO`, `FREEZ` (`OFF`/`ON`).
- **`PING PONG`:** Hybrid sync/free `TIME`, `FDBK`, `WIDTH`, `TONE` (`ALGORITHM` toggles `BUS ON/MUTE`).
- **`SAP`** (`ALGORITHM` `MODE`: `BURL`, `CONE`, `LATEX`, `SLICE`, `WOUND`): Crescent's 5-mode botanical phase/chorus hybrid FX with exact per-mode knob labels (`BURL`: `SPIN / VORTEX / MORPH / WHIP`; `CONE`: `FREQ / INDEX / BIAS / WAVE`; `LATEX`: `CENTER / SELF-PM / X-FM / DAMP`; `SLICE`: `CHAOS / DRIFT / STARVE / SPUTTR`; `WOUND`: `CENTER / GHOST / RESO / RATE`).
- **`TAPE DLY`:** Reel-to-reel stereo tape delay (`ALGORITHM` `TONE`):
  - **P1:** `TIME` (hybrid sync/free with tape slew), `FDBK` (`0–110%`), `WEAR` (hiss, crackle, dropouts, dual wow/flutter), `DRIVE` (`0–+22 dB` asymmetric bias saturation).
  - **P2:** `SPEED` (varispeed `-24..+24 st`), `WIDTH`, `FREEZ` (`OFF`/`ON` lossless loop), `TONE`.
- **`TRYAD`:** Stereo triple coupled feedback resonator tracking played track pitch (`ALGORITHM` continuous `MORPH`):
  - **P1:** `COUPLE`, `DRIVE`, `RATIO` (`SUB5..2OCT`), `FILTER`.
  - **P2:** `CYCLE` (`OFF` / `HOLD`).

#### `FX2` (Black Key 10) — Send Bus B (Clouds Reverb)
Stereo Mutable Instruments Clouds Reverb with Crescent's full parameter set:
- **`PRESET`:** Reverb character (`DARK`, `HALL`, `PLATE`, `ROOM`).
- **`SELECT` (`RET`):** Send B return level (`0–100%`).
- **`ALGORITHM` (`WIDTH`):** Stereo width (`0–200%`).
- **`K1`–`K4` (P-lockable on `FX2` lane):** `DECAY`, `LO DMP` (wet low-cut), `HI DMP`, and `DIFFUS`.

#### `MST` (Black Key 11) — Master Drive & Sidechain Compressor
2× oversampled analog master saturation feeding a stereo sidechain bus compressor with live transfer curve, compression knee, and gain-reduction meter:
- **`PRESET`:** Analog drive curve (`HARD`, `TAPE`, `TUBE`, `WARM`).
- **`SELECT` (`SC SRC`):** Sidechain detector source (`OFF`, `HPF` internal high-pass bus, `T1`, `T1+T2`, `T2`).
- **`ALGORITHM` (`BUS`):** `ON` / `BYP` master bus bypass.
- **`K1`–`K4` (P-lockable on `MST` lane):** `DRIVE`, `THRESH` (`0..-36 dB`), `REL` (`25–425 ms`), and parallel `MIX` (`0–100%`).

---

### SAVE — 16-Slot Pattern Bank, `00 INIT PATCH` & Quick-Save
![Flare Patterns bank browser](img/patterns.png)

Short-tap **`SAVE`** from any screen to open the **`PATTERNS`** browser (`00 INIT PATCH` + 16 OTA-safe flash slots). Flare automatically reloads your most recently loaded pattern on startup.

- **Factory Grooves & Clean `INIT PATCH`:** Fresh units are pre-seeded with 4 showcase patterns in slots `01..04` (**`01 SOLAR DUB`**, **`02 SILKY JAZZ`**, **`03 LXR ACID`**, **`04 DRIFT RAIN`**). Slot **`00 INIT PATCH`** provides a clean blank 8-track starting kit with all steps cleared and **all FX sends (`SEND A` / `SEND B`) set to `0%`**.
- **Direct Knob Controls (identical to Crescent):**
  - `PRESET` or `K1` (`SLOT`): scroll `00 INIT PATCH` and `01..16`.
  - `SELECT` (`TEMPLATE`): pick your default template slot (`00 INIT` or any occupied slot, marked `D`).
  - `ALGORITHM`: jump in banks of 4 (`00`, `01`, `05`, `09`, `13`).
  - `K2` (`LOAD`): turn **right** to load the highlighted pattern live; turn **left** to revert to the pattern you had before opening `PATTERNS`.
  - `SAVE` tap: store the current pattern to the highlighted slot (stores immediately to an empty slot, or prompts `OVERWRITE NN? SAVE` if occupied).
  - `K3` (`RENAME`): inline 12-character renamer (`K1` `POS`, `K2`/`PRESET` `CHAR`, `K3` `DEL`, `K4` `TRIM`, `SAVE` commits, any screen button cancels).
  - `K4` (`NEW` on empty slots / `CLEAR` or `CANCEL` on occupied slots): turn **right** on an empty slot to start a fresh pattern from your default template (`D`), or turn **right** on an occupied slot to arm `CLEAR NN? SAVE` (turn **left** to cancel).
- **Quick-Save & Quick-Restore:** Hold **`SAVE` (`≥ 450 ms`)** on any other screen to quick-save your working pattern to flash; press **`HOME` + `SAVE`** to restore it cleanly.

---

### GLO — Global Settings & Dual-Core Performance Monitor

`PRESET` moves the cursor across 9 alphabetical global settings; turn `SELECT`, `ALGORITHM`, or `K1`–`K4` to edit:
- **`CLOCK`:** `INT` (internal clock), `MIDI` (USB/TRS MIDI transport), or `TRS`.
- **`LARGE UI`:** `OFF` / `ON` — Crescent-style high-contrast readability mode. Replaces small dials and visuals with a bold 2×2 parameter card grid (with temporary `SEL` / `ALG` cards for 2.4 s when turned), a fullscreen 2×-scaled turned-knob popup (`K1`–`K4`, `SEL`, `ALG`), 5-row big-font menus (preserving both columns on instrument/variant pickers), and large-format `GLO` / `PERF` / `PATTERNS` / `RENAME` screens.
- **`MIDI CH`:** `OMNI` (MIDI channels `1–8` trigger tracks `T1–T8` directly; higher channels trigger the active track) or fixed channel `1–16` (triggers the active track).
- **`PANIC`:** Turn to silence all active voices immediately.
- **`PERF`:** Live dual-core telemetry shown below the list only while `PERF` is highlighted — separate Core 1 (`C1` / `PK1`) and Core 2 (`C2` / `PK2`) CPU load, `LATE` block counter, voice arena usage (`ARENA`), loaded sample count (`SMPL`), and firmware build hash (`FM1B_BUILD`). Turn `SELECT` or `K4` to reset peaks and late counter.
- **`SCALE`:** Global non-tempered tuning system matching Crescent's 14 alphabetical scales (`12-TET`, `19-EDO`, `24-EDO`, `31-EDO`, `BOHLEN-P`, `CARLOS-A`, `HARMONIC`, `JUST`, `MAQAM`, `MEANTONE`, `PELOG`, `PYTHAG`, `SLENDRO`, `WERCK 3`) applied across keyboard playback, MIDI, and step/Euclidean sequencers. Turn `SELECT` or `K4` to pick the scale; turn `K3` or `ALGORITHM` to choose the **`ROOT`** key (`C`–`B`, shown next to the scale name when non-12-TET).
- **`SWING`:** Global swing (`50%–75%`).
- **`TEMPO`:** Global tempo (`40–240 BPM`).
- **`VISUALS`:** `LIVE` / `STILL`.

---

## USB Audio & MIDI Control

- **USB Audio Recording:** Connect over USB to record 44.1 kHz stereo audio directly from **`FLARE FM-1`** at full scale (independent of the `MASTER` volume knob). The internal speaker mutes automatically while USB audio is streaming; headphones remain live.
- **MIDI Input & Transport:** Responds to MIDI **Start (`0xFA`)**, **Stop (`0xFC`)**, and **Continue (`0xFB`)**, plus pitched **Note-On** messages with velocity (`OMNI` maps MIDI channels `1–8` directly to tracks `T1`–`T8`; fixed channel `1–16` plays the currently selected track chromatically).

---

## Hardware Notes

- **Power-On Speaker Clicks (Expected):** Hearing two brief clicks through the internal speaker when switching the FM-1 on — one immediately at the power switch and a second a fraction of a second later — is normal FM-1 hardware behavior. The first click is the speaker amplifier powering up on the supply rail, and the second is the external I2S DAC waking from power-down and biasing its analog output when I2S clocks start (Flare streams pure digital silence throughout boot, and the FM-1 board has no software-controlled speaker-amp mute pin).

---

## Rescue Mode

If an update ever fails or locks up, **hold `OCT-` while switching the FM-1 on** to boot into update-only mode, then re-flash from the web installer or `tools/fm1_install.py`.
