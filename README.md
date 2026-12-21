# Flare

**Flare** is an Elektron-inspired 8-track drum machine and groovebox firmware for the **M-VAVE FM-1** (sibling to [Crescent](https://github.com/dr-saff/crescent)), licensed under **GPL-3.0-only**.

> Early dev preview — documentation will be expanded as features mature.

- **Dev Web Installer:** https://dr-saff.github.io/flare/install-dev/
- **Dev Browser Emulator:** https://dr-saff.github.io/flare/emu-dev/

## Highlights

- **16 white keys = Elektron step sequencer** (hold step + turn any knob for instant P-locks; `OCT-`/`OCT+` pages up to **128 steps** per track).
- **11 black keys = 8 free monophonic tracks + FX1 + FX2 + Master**, with Analog Rytm modes cycled via `SEL` (**`PLAY`**, **`SEL`**, **`MUTE`**) and Chromatic keyboard toggle on `ARP` (**`CHRO`**).
- **18 Track Machines:** Erica Synths / Sonic Potions LXR-02 DSP ports (`LXR DRUM`, `LXR SNARE`, `LXR FM`, `LXR CYM`), 44.1 kHz IMA-ADPCM silky cymbals/rides/hats (`SAMPLE`, CC0), Crescent originals (`RAINS`, `DRYAD`, `TRYAD`, `RIFTIA`, `SWARMZ`), `RINGY`, and curated Plaits (`BD`, `SD`, `HH`, `VA`, `2-OP FM`, `NOISE`, `MODAL`).
- **Dual Core-2 Send Busses + Master Bus:** Send A (`BEADY`, `CLOUDY`, `TAPE DLY`, `PING PONG`, `SAP`, `TRYAD`), Send B (`REVERB`), **2× oversampled analog Tube/Tape Master Drive**, and **Sidechain Master Compressor** with live gain-reduction metering.

## Building

```sh
python3 tools/build.py flare          # FM-1 firmware package (flare/build/flare.fwsc)
python3 tools/build.py flare --host   # Native host emulator & tests
python3 tools/build.py flare --web    # Browser WASM emulator (emcc)
```

## Licence

GNU General Public License v3.0 only (`GPL-3.0-only`). See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).
