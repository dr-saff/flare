# Flare

**Flare** is an Elektron-inspired 8-track drum machine and groovebox firmware for the **M-VAVE FM-1** — sibling to [Crescent](https://github.com/dr-saff/crescent), by **Dr. Saff**. The 16 white keys form a **128-step Parameter-Lock & Euclidean sequencer** (`OCT-`/`OCT+` pages 1–8; hold any step and turn any knob to lock; per-track `EUCLID` mode with pulses, rotation, nested accents, probability, and live polygon visual), and the 11 black keys select **8 free monophonic voice tracks (`T1`–`T8`) + `FX1` + `FX2` + `MST`** with Analog Rytm `PLAY` / `SEL` / `MUTE` modes. It packs **18 track machines** (Erica Synths / Sonic Potions LXR-02 drum DSP, 44.1 kHz CC0 silky rides & hats, Rains, Dryad, Tryad, Riftia, Swarmz, Ringy, and 7 curated Plaits engines), per-track amp envelopes with choke groups, Crescent's 6-mode self-oscillating filter with exponential glide, per-track 2-page Bark distortion + Ring Mod, per-track LFOs, dual Core-2 stereo send busses (`FX1` Beady / Cloudy / Ping Pong / Sap / Tape Delay / Tryad + `FX2` Clouds Reverb), a 2× oversampled Analog Master Drive & Sidechain Compressor, a 16-slot OTA-safe pattern bank, and 44.1 kHz stereo USB audio recording.

![Flare Home mixer on the FM-1](manual/img/home.png "Flare on the FM-1's screen")

This is version {{VERSION}}. You install it at your own risk, and the installer can put M-VAVE's own firmware back.

- [Try it in the browser](emu-dev/) — play Flare right here, with sound, running the exact same code as the FM-1 (boots into `01 SOLAR DUB`).
- [Install (dev)](install-dev/) from Chrome or Edge, with the FM-1 connected by USB.
- The [User Manual](manual/) covers every screen, the 27-key Elektron P-lock workflow, all 18 machines, send/master FX, hardware notes, and rescue mode.
- [Backup & Restore](backup/) your patterns and settings over Web MIDI.
- [Download {{PKG}}](firmware/{{PKG}}) to flash from the command line: `python3 tools/fm1_install.py {{PKG}}`.
- The [Source](https://github.com/dr-saff/flare) is `GPL-3.0-only`. Built on
  [fm1-base](https://github.com/charlesvestal/fm1-base) (Charles Vestal) and
  [felucca-bsp](https://github.com/hugelton/felucca-bsp) (Leo Kuroshita / Hügelton Instruments), with LXR-02 drum DSP
  (Erica Synths / Sonic Potions, `GPL-3.0-only`), MIT-licensed DSP from
  [Mutable Instruments](https://github.com/pichenettes/eurorack) (Emilie Gillet), CC0 44.1 kHz cymbals from
  [Virtuosity Drums](https://github.com/sfzinstruments/virtuosity_drums), and original engines from
  [Crescent](https://github.com/dr-saff/crescent).

M-VAVE, FM-1, Erica Synths, LXR-02, Elektron, and Mutable Instruments are trademarks of their respective owners. Flare is an independent open-source project and is not affiliated with any of them.
