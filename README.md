# SPECTRA | DYNAMIQ

A two-stage harmonic compressor: a smooth, program-dependent Level stage (with
optional upward lift) and a fast Peak stage in series, each followed by its own
tone stage (Clean, Tape, Tube, Iron, Clip). Clean is fully transparent, so it
works as a clean mastering compressor or a coloured one.

Part of the SPECTRA plugin family (HARMONIQ, TRANSMORPHIQ).

## Status: test prototype (v0.1.0)

The full engine with the designed panel from the mockup, factory and user
presets, and A/B compare. Not in this build yet: external sidechain input,
Delta listen.

![Editor](docs/editor-v0.1.0.png)

### What changed in v0.1.0

- The designed editor (1280 x 904, resizable 50 to 150 %), ported from
  TRANSMORPHIQ's editor code. Layout comes from the mockup:
  `tools/measure_layout.js` measures it with Playwright and
  `tools/gen_layout.py` writes `source/ui/LayoutData.h`.
- Header: preset browser (save, delete, edited dot), A/B with copy,
  oversampling, bypass.
- Hero: 6 s gain-reduction history (input, output, Level, Peak and lift,
  thresholds dashed), the static curve with a live dot, the GR meter.
- Each stage has its own GR meter (Mid and Side bars in M/S), the tone plate
  with notes, and the Tone Scope runs the real saturator at the stage's live
  level and drive (including the drive the compression adds).
- The processor records a lock-free 10 ms history and per-channel meters.
- Factory presets: Glue & Sheen, Clean Master, Iron Weight, Wide M/S
  Polish, Two-Way Leveller, Tape Bus, Drum Crush (Parallel), Vocal
  Leveller, Init. User presets are XML files (`.dmqpreset`) in
  `~/Library/Application Support/SPECTRA/SPECTRA DYNAMIQ/Presets`.
  Bypass, oversampling and Listen are session settings, left alone by
  presets and A/B.

### What changed in v0.0.6

Oversampling defaults to 4x (62 samples of latency at 48 kHz, about 5 to
7 % of one Apple Silicon core). New instances start at 4x; saved sessions
keep the setting they were saved with.

### What changed in v0.0.5

Fix: the Sidechain HPF kept its 48 kHz tuning when the processing rate
changed, so at 2x the default 90 Hz acted like 180 Hz and at 4x like
360 Hz (also at 96 kHz sessions). The compressor heard much less low end
at 2x and 4x than at 1x. Gain reduction now matches at every factor.
`dmq_render` also prints processing time and latency.

### What changed in v0.0.4

Three mastering controls on each stage. Their defaults leave the sound
exactly as v0.0.3.

- **Knee**: Level 0 to 18 dB (default 8), Peak 0 to 12 dB (default 3).
- **Max GR**: the most the stage may take off, 1 to 24 dB (24 = Off), with
  a 1 dB soft corner. Keeps a loud chorus from being pulled down more than
  you set.
- **Side Threshold** (Mid/Side only): the Side's threshold relative to the
  Mid's, -12 to +12 dB. Positive leaves the Side freer (wider loud
  passages), negative holds it tighter. Ignored in Stereo.

### What changed in v0.0.2

v0.0.1 worked but did not bring a master to life. Measured on a dynamic
acoustic jazz track with about 4 dB of levelling and up to 6 dB of peak
reduction, it left the crest factor where it was (19.5 to 19.3 dB) and came
out 1 dB quieter. v0.0.2 replaces that voicing:

- **Feedback levelling**: the Level stage detects on its own output. Same
  ratio, but the grip eases in and the timing follows the ratio.
- **Two-stage Program release**: a slow part (500 ms up, 2 s down) carries
  the average, a fast part (12 ms up, 90 ms down) takes what stands above
  it and lets go at once, so a loud hit does not duck what follows it.
- **Colour follows the compression**: each tone stage is driven harder as
  its compressor works (1.25 dB of drive per dB of reduction, up to
  +12 dB). Before, compressing took colour away.
- **Slower tone auto-gain** (2 s, not 300 ms): holds the average level and
  lets the swell through. Drive starts 6 dB hotter.
- **Auto makeup holds the loud passages' reduction** (1 s up, 15 s down), as
  an engineer would set it: loud parts return to where they were, quiet
  parts come up. It is capped by the room between the input's and the
  processed signal's recent peaks, so on dense, already limited material it
  stays about loudness-matched instead of pushing peaks up. It is not a
  limiter: peaks can still land 1 to 2 dB above the input's. (v0.0.3)
- **Weight** and **Air**: first-order shelves after the stages (90 Hz up to
  +3 dB, 9 kHz up to +4 dB), default 30 %.
- New defaults: Peak attack 15 ms and ratio 3:1, sidechain HPF 90 Hz, Level
  tone Tape at Drive 6.

Same track and thresholds now: crest 18.2 dB, 1 dB louder than the input at
nearly the same peak. `dmq_render in.raw [out.raw] [id=value ...]` (48 kHz
stereo float) prints these numbers for any settings.

### Signal path

Input gain, then (oversampled 1x/2x/4x, default 4x):

    Level -> Tone 1 -> Peak -> Tone 2 -> Makeup        (Stage Order can swap Level and Peak)

then Mix against a latency-matched dry path, Output, Bypass.

- **1 Level**: RMS detector, soft knee (Knee, default 8 dB), 12 to 32 ms program-dependent
  attack; Release Fast 80 ms / Medium 300 ms / Slow 1.2 s / Program (70 ms
  after short peaks, stretching toward 1.7 s on sustained reduction).
  **Upward**: below *Below*, quiet material is lifted at 1:1 to 1:3 (*Lift*),
  by at most *Range*; under *Floor* the lift holds instead of chasing noise.
  Lift 0 is off.
- **2 Peak**: peak detector, soft knee (Knee, default 3 dB), Attack 0.1 to 50 ms, Release 20 to
  1000 ms. **Adapt release** shortens the release to 0.35x right after a
  transient and lengthens it to 1.4x on sustained material.
- **Tone** after each stage: Clean (no colour at all), Tape, Tube, Iron, Clip
  (the TRANSMORPHIQ saturator with second-order ADAA), Drive 0 to 24 dB,
  Asymmetry odd/even, per-stage Auto-gain.
- **Sidechain HPF** (off to 400 Hz, detectors only), **Listen** (hear the
  first stage's detector), **Link** 0 to 100 %, **Stereo or Mid/Side**
  (with a per-stage Side Threshold offset).
- **Max GR** per stage caps that stage's reduction.
- **Makeup**: manual, or Auto, which holds the loud passages' downward
  reduction (capped by peak room, see above) and ignores the lift.

Latency: the oversampler plus 2 samples per tone stage (4 at 1x, 2 when
oversampled), constant whatever the settings.

## Building (macOS)

Needs CMake 3.22+ and Xcode. JUCE and GoogleTest are fetched automatically.

```sh
cmake -S . -B build -G Xcode -DSH_COPY_PLUGIN=ON
cmake --build build --config Release
ctest --test-dir build -C Release
auval -v aufx Dmq1 Sptr
```

(Without Homebrew, CMake is `/Applications/CMake.app/Contents/bin/cmake`.
With Ninja or Makefiles, add `-DCMAKE_BUILD_TYPE=Release`.)
With `SH_COPY_PLUGIN=ON` the AU and VST3 are copied into
`~/Library/Audio/Plug-Ins/`.

Plugin code `Dmq1`, manufacturer `Sptr`, bundle `com.spectra.dynamiq`.

## Installer (macOS)

Every merge to `main` builds an installer for the AU and VST3 (universal, into
`/Library/Audio/Plug-Ins/`), under Artifacts on the workflow run's page. A tag
like `v1.0.0` also publishes it as a GitHub Release. Both are signed and
notarized once the signing secret is set up: see
[packaging/README.md](packaging/README.md).

To build one on your own Mac: `packaging/build_installer.sh`.

The version comes from `project()` in `CMakeLists.txt`. Raise it (at least the
last number) for every build you install for testing: macOS and DAWs cache Audio
Units by version, and can keep loading an older copy otherwise.
