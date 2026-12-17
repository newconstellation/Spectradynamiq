# SPECTRA | DYNAMIQ

A two-stage harmonic compressor: a smooth, program-dependent Level stage (with
optional upward lift) and a fast Peak stage in series, each followed by its own
tone stage (Clean, Tape, Tube, Iron, Clip). Clean is fully transparent, so it
works as a clean mastering compressor or a coloured one.

Part of the SPECTRA plugin family (HARMONIQ, TRANSMORPHIQ).

## Status: test prototype (v0.0.1)

The full engine with JUCE's generic parameter editor and a meter strip
(input, Level and Peak gain reduction, upward lift, auto makeup, output).
The designed panel follows the mockup later. Not in this build yet: presets
and A/B, external sidechain input, Delta listen.

### Signal path

Input gain, then (oversampled 1x/2x/4x, default 2x):

    Level -> Tone 1 -> Peak -> Tone 2 -> Makeup        (Stage Order can swap Level and Peak)

then Mix against a latency-matched dry path, Output, Bypass.

- **1 Level**: RMS detector, 8 dB soft knee, 12 to 32 ms program-dependent
  attack; Release Fast 80 ms / Medium 300 ms / Slow 1.2 s / Program (70 ms
  after short peaks, stretching toward 1.7 s on sustained reduction).
  **Upward**: below *Below*, quiet material is lifted at 1:1 to 1:3 (*Lift*),
  by at most *Range*; under *Floor* the lift holds instead of chasing noise.
  Lift 0 is off.
- **2 Peak**: peak detector, 3 dB knee, Attack 0.1 to 50 ms, Release 20 to
  1000 ms. **Adapt release** shortens the release to 0.35x right after a
  transient and lengthens it to 1.4x on sustained material.
- **Tone** after each stage: Clean (no colour at all), Tape, Tube, Iron, Clip
  (the TRANSMORPHIQ saturator with second-order ADAA), Drive 0 to 24 dB,
  Asymmetry odd/even, per-stage Auto-gain.
- **Sidechain HPF** (off to 400 Hz, detectors only), **Listen** (hear the
  first stage's detector), **Link** 0 to 100 %, **Stereo or Mid/Side**.
- **Makeup**: manual, or Auto, which follows the 3 s average downward
  reduction and ignores the lift.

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
