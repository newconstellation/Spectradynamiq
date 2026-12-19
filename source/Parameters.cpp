#include "Parameters.h"

namespace dmq
{

namespace
{
    using namespace juce;

    constexpr int version = 1;

    ParameterID pid (const String& id) { return ParameterID { id, version }; }

    NormalisableRange<float> skewed (float min, float max, float centre, float interval = 0.0f)
    {
        NormalisableRange<float> range (min, max, interval);
        range.setSkewForCentre (centre);
        return range;
    }

    AudioParameterFloatAttributes withText (const String& label, std::function<String (float)> text)
    {
        return AudioParameterFloatAttributes().withLabel (label)
            .withStringFromValueFunction ([text] (float v, int) { return text (v); });
    }

    AudioParameterFloatAttributes db() { return withText ("dB", [] (float v) { return String (v, 1); }); }
    AudioParameterFloatAttributes ms() { return withText ("ms", [] (float v) { return String (v, v < 10.0f ? 1 : 0); }); }
    AudioParameterFloatAttributes percent() { return withText ("%", [] (float v) { return String (roundToInt (v)); }); }
    AudioParameterFloatAttributes ratio() { return withText (":1", [] (float v) { return String (v, v < 10.0f ? 1 : 0); }); }

    AudioParameterFloatAttributes signedDb()
    {
        return withText ("dB", [] (float v) { return (v > 0.05f ? "+" : "") + String (v, 1); });
    }

    /** Knee, Max GR and Side threshold, the same on both stages. */
    void addMastering (AudioProcessorParameterGroup& g, const String& stage, const char* knee, const char* maxGr,
                       const char* side, float kneeMax, float kneeDefault)
    {
        g.addChild (std::make_unique<AudioParameterFloat> (pid (knee), stage + " Knee",
            NormalisableRange<float> (0.0f, kneeMax), kneeDefault, db()));
        g.addChild (std::make_unique<AudioParameterFloat> (pid (maxGr), stage + " Max GR",
            skewed (1.0f, 24.0f, 6.0f), 24.0f,
            withText ("dB", [] (float v) { return v >= 23.95f ? String ("Off") : String (v, 1); })));
        // Continuous so 0 is exact.
        g.addChild (std::make_unique<AudioParameterFloat> (pid (side), stage + " Side Threshold",
            NormalisableRange<float> (-12.0f, 12.0f), 0.0f, signedDb()));
    }

    const StringArray toneNames { "Clean", "Tape", "Tube", "Iron", "Clip" };

    void addTone (AudioProcessorParameterGroup& g, const String& stage, const char* tone, const char* drive,
                  const char* asym, const char* autoGain, int defaultTone)
    {
        g.addChild (std::make_unique<AudioParameterChoice> (pid (tone), stage + " Tone", toneNames, defaultTone));
        g.addChild (std::make_unique<AudioParameterFloat> (pid (drive), stage + " Drive",
            NormalisableRange<float> (0.0f, 24.0f), defaultTone == 0 ? 0.0f : 6.0f, db()));
        // Biases the tone toward even (2nd, +) or odd (3rd, -) harmonics. Continuous so 0 is exact.
        g.addChild (std::make_unique<AudioParameterFloat> (pid (asym), stage + " Asymmetry",
            NormalisableRange<float> (-100.0f, 100.0f), 0.0f,
            withText ("%", [] (float v) { const auto r = roundToInt (v); return (r > 0 ? "+" : "") + String (r); })));
        g.addChild (std::make_unique<AudioParameterBool> (pid (autoGain), stage + " Auto-gain", true));
    }
}

AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;

    // Gentle shelves after the stages: lows at 90 Hz (up to +3 dB), highs at 9 kHz (up to +4 dB).
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::weight), "Weight",
        NormalisableRange<float> (0.0f, 100.0f), 30.0f, percent()));
    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::air), "Air",
        NormalisableRange<float> (0.0f, 100.0f), 30.0f, percent()));

    layout.add (std::make_unique<AudioParameterFloat> (pid (ids::inputGain), "Input",
        NormalisableRange<float> (-24.0f, 24.0f), 0.0f, db()));

    {
        auto g = std::make_unique<AudioProcessorParameterGroup> ("s1", "1 Level", " | ");
        g->addChild (std::make_unique<AudioParameterBool> (pid (ids::levelOn), "Level On", true));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::levelThreshold), "Level Threshold",
            NormalisableRange<float> (-40.0f, 0.0f), -18.0f, db()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::levelRatio), "Level Ratio",
            skewed (1.2f, 6.0f, 2.5f), 2.0f, ratio()));
        g->addChild (std::make_unique<AudioParameterChoice> (pid (ids::levelRelease), "Level Release",
            StringArray { "Fast", "Medium", "Slow", "Program" }, 3));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::levelBelow), "Upward Below",
            NormalisableRange<float> (-60.0f, -10.0f), -30.0f, db()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::levelLift), "Upward Lift",
            NormalisableRange<float> (0.0f, 100.0f), 0.0f,
            withText ("", [] (float v) { return v < 0.5f ? String ("Off") : "1:" + String (upwardRatio (v), 2); })));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::levelRange), "Upward Range",
            NormalisableRange<float> (1.0f, 12.0f), 6.0f, db()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::levelFloor), "Upward Floor",
            NormalisableRange<float> (-80.0f, -30.0f), -60.0f, db()));
        addMastering (*g, "Level", ids::levelKnee, ids::levelMaxGr, ids::levelSide, 18.0f, 8.0f);
        addTone (*g, "Level", ids::tone1, ids::drive1, ids::asym1, ids::autoGain1, 1);   // Tape
        layout.add (std::move (g));
    }
    {
        auto g = std::make_unique<AudioProcessorParameterGroup> ("s2", "2 Peak", " | ");
        g->addChild (std::make_unique<AudioParameterBool> (pid (ids::peakOn), "Peak On", true));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::peakThreshold), "Peak Threshold",
            NormalisableRange<float> (-40.0f, 0.0f), -8.0f, db()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::peakRatio), "Peak Ratio",
            skewed (1.5f, 20.0f, 4.0f), 3.0f, ratio()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::peakAttack), "Peak Attack",
            skewed (0.1f, 50.0f, 3.0f), 15.0f, ms()));   // slow enough to let transients through (mastering)
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::peakRelease), "Peak Release",
            skewed (20.0f, 1000.0f, 150.0f), 150.0f, ms()));
        g->addChild (std::make_unique<AudioParameterBool> (pid (ids::peakAdapt), "Peak Adapt Release", true));
        addMastering (*g, "Peak", ids::peakKnee, ids::peakMaxGr, ids::peakSide, 12.0f, 3.0f);
        addTone (*g, "Peak", ids::tone2, ids::drive2, ids::asym2, ids::autoGain2, 0);
        layout.add (std::move (g));
    }
    {
        auto g = std::make_unique<AudioProcessorParameterGroup> ("sc", "Sidechain & Routing", " | ");
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::sidechainHpf), "Sidechain HPF",
            skewed (20.0f, 400.0f, 90.0f), 90.0f,   // on by default: the low end does not drive the reduction
            withText ("Hz", [] (float v) { return v <= 20.5f ? String ("Off") : String (roundToInt (v)); })));
        g->addChild (std::make_unique<AudioParameterBool> (pid (ids::sidechainListen), "Sidechain Listen", false));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::link), "Link",
            NormalisableRange<float> (0.0f, 100.0f), 100.0f, percent()));
        g->addChild (std::make_unique<AudioParameterChoice> (pid (ids::processing), "Processing",
            StringArray { "Stereo", "Mid/Side" }, 0));
        g->addChild (std::make_unique<AudioParameterChoice> (pid (ids::order), "Stage Order",
            StringArray { "Level > Peak", "Peak > Level" }, 0));
        layout.add (std::move (g));
    }
    {
        auto g = std::make_unique<AudioProcessorParameterGroup> ("out", "Output", " | ");
        g->addChild (std::make_unique<AudioParameterBool> (pid (ids::autoMakeup), "Auto Makeup", true));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::makeup), "Makeup",
            NormalisableRange<float> (0.0f, 24.0f), 0.0f, db()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::mix), "Mix",
            NormalisableRange<float> (0.0f, 100.0f), 100.0f, percent()));
        g->addChild (std::make_unique<AudioParameterFloat> (pid (ids::outputGain), "Output",
            NormalisableRange<float> (-24.0f, 24.0f), 0.0f, db()));
        // Changing it changes the latency, which hosts handle best while
        // stopped. Kept automatable so the generic editor shows it.
        g->addChild (std::make_unique<AudioParameterChoice> (pid (ids::oversampling), "Oversampling",
            StringArray { "1x", "2x", "4x" }, 2));   // 4x: J preferred it by ear (open top, width, depth)
        layout.add (std::move (g));
    }
    layout.add (std::make_unique<AudioParameterBool> (pid (ids::bypass), "Bypass", false));
    return layout;
}

} // namespace dmq
