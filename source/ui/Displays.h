#pragma once

#include "../PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <functional>
#include <vector>

namespace dmq::ui
{

/** What the editor's timer collected this frame, shared by the displays:
    the meters since the last frame and the gain-reduction history. */
struct LiveState
{
    DynamiqProcessor::Meters meters;
    std::vector<DynamiqProcessor::HistoryPoint> history;   // oldest first, `historyLength` points
    static constexpr int historyLength = 600;              // 6 s at 10 ms a point
    float detectorDb = -120.0f;    // input level, smoothed, for the static-curve dot
    float levelGr = 0.0f, peakGr = 0.0f, liftDb = 0.0f;    // smoothed for the meters
    std::array<float, 2> levelCh {}, peakCh {};
    float makeupDb = 0.0f;
    bool holding = false;

    LiveState() { history.resize ((size_t) historyLength); }
    void pull (DynamiqProcessor&);
};

/** Vertical stereo peak meter with a peak-hold line. */
class LevelMeter final : public juce::Component
{
public:
    explicit LevelMeter (juce::String caption);
    void update (float linearLeft, float linearRight);
    void paint (juce::Graphics&) override;

private:
    juce::String caption;
    std::array<float, 2> level { -60.0f, -60.0f }, peak { -60.0f, -60.0f };
    std::array<int, 2> hold { 0, 0 };
};

/** The hero display: 6 s of history scrolling right to left. The grey fill
    is the input level and the white line the output (lower part, dBFS, with
    each stage's threshold dashed); gain reduction hangs from the zero line
    in the upper part, the first stage on top and the second stacked under
    it, with upward lift rising above the line in green. */
class HistoryDisplay final : public juce::Component, public juce::SettableTooltipClient
{
public:
    HistoryDisplay (juce::AudioProcessorValueTreeState&, const LiveState&);
    void paint (juce::Graphics&) override;

private:
    juce::AudioProcessorValueTreeState& apvts;
    const LiveState& live;
};

/** Both stages' static curve (input to output, -48..0 dB), with a dot that
    rides the live level, and markers for the thresholds and upward lift. */
class CurveDisplay final : public juce::Component, public juce::SettableTooltipClient
{
public:
    CurveDisplay (juce::AudioProcessorValueTreeState&, const LiveState&);
    void paint (juce::Graphics&) override;

    /** The static curve of the current settings (exposed for tests). */
    static double staticOutput (juce::AudioProcessorValueTreeState&, double inputDb);

private:
    juce::AudioProcessorValueTreeState& apvts;
    const LiveState& live;
};

/** The big GR meter: Level and Peak side by side (0..20 dB), and the net
    gain change (reduction less lift) under them. */
class TotalGrMeter final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit TotalGrMeter (const LiveState&);
    void paint (juce::Graphics&) override;

private:
    const LiveState& live;
};

/** A stage's GR meter beside its controls: one bar (two, Mid and Side, in
    Mid/Side), a dB scale and a readout with a held peak. */
class StageGrMeter final : public juce::Component
{
public:
    StageGrMeter (juce::AudioProcessorValueTreeState&, const LiveState&, int stage,
                  juce::Rectangle<float> ticks, juce::Rectangle<float> bars, juce::Rectangle<float> readout);
    void update();
    void paint (juce::Graphics&) override;

private:
    juce::AudioProcessorValueTreeState& apvts;
    const LiveState& live;
    int stage;
    juce::Rectangle<float> ticks, bars, readout;
    float held = 0.0f;
    int holdFrames = 0;
};

/** The drawer's Tone Scope for the focused stage: the tone's transfer curve
    with the part the live signal uses lit, and the harmonics H2..H9 (light
    bars even, dark odd), plus a note. Both come from running the real
    saturator at the stage's drive (including the drive the compression adds)
    on a sine at the stage's live level. */
class ToneScope final : public juce::Component
{
public:
    ToneScope (juce::AudioProcessorValueTreeState&, const LiveState&, juce::Value& focusStage,
               juce::Rectangle<float> curveArea, juce::Rectangle<float> harmonicsArea, juce::Rectangle<float> noteArea);
    void update();
    void paint (juce::Graphics&) override;

    struct Cycle
    {
        std::vector<float> in, out;              // out with its DC removed
        std::array<float, 9> harmonicsDb {};     // H1..H9 relative to H1
    };
    /** One steady-state cycle of the saturator on a 1 kHz sine. character
        0..3 = Tape, Tube, Iron, Clip (exposed for tests). */
    static Cycle simulate (int character, double driveDb, double asymmetry, double amplitude);

private:
    struct Key
    {
        int stage = -1, tone = 0;
        float driveDb = 0.0f, asymmetry = 0.0f;
        bool operator== (const Key&) const = default;
    };
    Key currentKey() const;
    float value (const juce::String& id) const;

    juce::AudioProcessorValueTreeState& apvts;
    const LiveState& live;
    juce::Value focus;
    juce::Rectangle<float> curveArea, harmonicsArea, noteArea;
    Key key, fullKey;
    float level = 0.0f, simulatedLevel = -1.0f;
    Cycle full, current;
    std::array<float, 8> bars {};
    bool barsValid = false;
};

} // namespace dmq::ui
