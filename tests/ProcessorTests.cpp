#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

using dmq::DynamiqProcessor;

namespace
{
    constexpr double fs = 48000.0;
    constexpr int blockSize = 512;

    struct ProcessorTest : ::testing::Test
    {
        juce::ScopedJuceInitialiser_GUI init;
    };

    void setParam (DynamiqProcessor& p, const juce::String& id, float value)
    {
        auto* param = p.apvts.getParameter (id);
        ASSERT_NE (param, nullptr) << id;
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }

    void neutral (DynamiqProcessor& p)
    {
        setParam (p, "s1_on", 0.0f);
        setParam (p, "s2_on", 0.0f);
        setParam (p, "auto_mu", 0.0f);
        setParam (p, "s1_char", 0.0f);
        setParam (p, "s2_char", 0.0f);
        setParam (p, "weight", 0.0f);
        setParam (p, "air", 0.0f);
    }

    /** Feeds a stereo sine for `seconds`; returns the output and input (left) as vectors. */
    std::pair<std::vector<float>, std::vector<float>> render (DynamiqProcessor& p, double seconds, float amp = 0.25f,
                                                              double freq = 1000.0, int channels = 2)
    {
        p.prepareToPlay (fs, blockSize);
        juce::AudioBuffer<float> buffer (channels, blockSize);
        juce::MidiBuffer midi;
        const int total = (int) (seconds * fs);
        std::vector<float> out, in;
        for (int start = 0; start < total; start += blockSize)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const auto x = amp * (float) std::sin (2.0 * std::numbers::pi * freq * (start + i) / fs);
                for (int ch = 0; ch < channels; ++ch)
                    buffer.setSample (ch, i, x);
                in.push_back (x);
            }
            p.processBlock (buffer, midi);
            for (int i = 0; i < blockSize; ++i)
                out.push_back (buffer.getSample (0, i));
        }
        return { out, in };
    }

    /** Largest difference between the output and the input delayed by the reported latency, after a settle. */
    double alignmentError (DynamiqProcessor& p, const std::vector<float>& out, const std::vector<float>& in)
    {
        const auto lat = p.getLatencySamples();
        double worst = 0.0;
        for (size_t i = (size_t) fs / 4; i < out.size(); ++i)
            worst = std::max (worst, (double) std::abs (out[i] - in[i - (size_t) lat]));
        return worst;
    }
}

TEST_F (ProcessorTest, HasTheMockupsParameters)
{
    DynamiqProcessor p;
    for (auto* id : { "in_gain", "s1_on", "s1_thr", "s1_ratio", "s1_rel", "s1_below", "s1_lift", "s1_range", "s1_floor",
                      "s1_char", "s1_drive", "s1_asym", "s1_ag", "s2_on", "s2_thr", "s2_ratio", "s2_atk", "s2_rel",
                      "s2_adapt", "s2_char", "s2_drive", "s2_asym", "s2_ag", "sc_hpf", "sc_listen", "link", "proc",
                      "order", "makeup", "auto_mu", "mix", "out_gain", "os", "bypass", "weight", "air",
                      "s1_knee", "s1_max", "s1_side", "s2_knee", "s2_max", "s2_side" })
        EXPECT_NE (p.apvts.getParameter (id), nullptr) << id;
    // Every parameter is automatable, so the generic editor shows them all.
    for (auto* param : p.getParameters())
        EXPECT_TRUE (param->isAutomatable()) << param->getName (64);
}

TEST_F (ProcessorTest, NeutralIsTheInputDelayedByTheLatencyAtEveryFactor)
{
    for (int os : { 0, 1, 2 })
    {
        DynamiqProcessor p;
        neutral (p);
        setParam (p, "os", (float) os);
        auto [out, in] = render (p, 1.0);
        EXPECT_EQ (p.getLatencySamples() > 0, true);
        EXPECT_LT (alignmentError (p, out, in), os == 0 ? 1.0e-5 : 2.0e-3) << "os " << os;
    }
}

TEST_F (ProcessorTest, MixStaysTimeAligned)
{
    DynamiqProcessor p;
    neutral (p);
    setParam (p, "mix", 50.0f);
    auto [out, in] = render (p, 1.0);
    EXPECT_LT (alignmentError (p, out, in), 2.0e-3);
}

TEST_F (ProcessorTest, CompressesAndAutoMakeupHoldsTheLevel)
{
    DynamiqProcessor p;
    setParam (p, "s1_thr", -30.0f);
    setParam (p, "auto_mu", 0.0f);
    auto [out, in] = render (p, 2.0, 0.5f);
    double o = 0, i = 0;
    for (size_t k = out.size() / 2; k < out.size(); ++k) { o += out[k] * out[k]; i += in[k] * in[k]; }
    EXPECT_LT (10.0 * std::log10 (o / i), -6.0);
    const auto m = p.takeMeters();
    EXPECT_GT (m.levelDb, 3.0);
}

TEST_F (ProcessorTest, MonoWorks)
{
    DynamiqProcessor p;
    juce::AudioProcessor::BusesLayout mono;
    mono.inputBuses.add (juce::AudioChannelSet::mono());
    mono.outputBuses.add (juce::AudioChannelSet::mono());
    ASSERT_TRUE (p.setBusesLayout (mono));
    neutral (p);
    auto [out, in] = render (p, 0.5, 0.25f, 1000.0, 1);
    EXPECT_LT (alignmentError (p, out, in), 2.0e-3);
}

TEST_F (ProcessorTest, StateRoundTrips)
{
    DynamiqProcessor a, b;
    setParam (a, "s1_lift", 40.0f);
    setParam (a, "s2_char", 3.0f);
    juce::MemoryBlock state;
    a.getStateInformation (state);
    b.setStateInformation (state.getData(), (int) state.getSize());
    EXPECT_NEAR (b.apvts.getRawParameterValue ("s1_lift")->load(), 40.0f, 0.01f);
    EXPECT_EQ (juce::roundToInt (b.apvts.getRawParameterValue ("s2_char")->load()), 3);
}

TEST_F (ProcessorTest, BypassIsTheDelayedInput)
{
    DynamiqProcessor p;
    setParam (p, "s1_thr", -30.0f);
    setParam (p, "bypass", 1.0f);
    auto [out, in] = render (p, 1.0, 0.5f);
    EXPECT_LT (alignmentError (p, out, in), 1.0e-5);
}

namespace
{
    float valueOf (DynamiqProcessor& p, const juce::String& id) { return p.apvts.getRawParameterValue (id)->load(); }

    void loadPreset (DynamiqProcessor& p, const juce::String& name)
    {
        bool found = false;
        for (const auto& preset : p.presets.getPresets())
            if (preset.name == name)
            {
                p.presets.load (preset);
                found = true;
            }
        ASSERT_TRUE (found) << name.toStdString();
    }

    dmq::ui::Panel& panelOf (juce::AudioProcessorEditor& editor)
    {
        return dynamic_cast<dmq::DynamiqEditor&> (editor).getPanel();
    }

    /** A drum-like loop (kick, snare, hats) with a quiet bridge, so both stages
        and the upward lift move. */
    void playLoop (DynamiqProcessor& p, double seconds, std::function<void()> onTick = {})
    {
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        juce::Random random (1);
        const int perTick = (int) (fs / 30.0);
        int sinceTick = 0;
        for (int b = 0; b < (int) (seconds * fs) / blockSize; ++b)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const auto n = b * blockSize + i;
                const auto beat = n % (int) (0.25 * fs);
                const auto kick = std::exp (-beat / (0.06 * fs)) * std::sin (2.0 * std::numbers::pi * (55.0 + 80.0 * std::exp (-beat / (0.01 * fs))) * beat / fs);
                const auto hat = std::exp (-(n % (int) (0.125 * fs)) / (0.01 * fs)) * (random.nextFloat() * 2.0 - 1.0);
                const auto snare = (n / (int) (0.25 * fs)) % 2 == 1 ? std::exp (-beat / (0.05 * fs)) * (0.6 * (random.nextFloat() * 2.0 - 1.0) + 0.5 * std::sin (2.0 * std::numbers::pi * 190.0 * beat / fs)) : 0.0;
                const auto quiet = (n / (int) (1.5 * fs)) % 3 == 2 ? 0.08 : 1.0;
                const auto x = (float) (quiet * (0.5 * kick + 0.12 * hat + 0.3 * snare));
                buffer.setSample (0, i, x);
                buffer.setSample (1, i, (float) (x * 0.9 + 0.02 * (random.nextFloat() - 0.5)));
            }
            p.processBlock (buffer, midi);
            sinceTick += blockSize;
            if (sinceTick >= perTick && onTick)
            {
                sinceTick -= perTick;
                onTick();
            }
        }
    }
}

TEST_F (ProcessorTest, EditorOpensAndRenders)
{
    DynamiqProcessor p;
    loadPreset (p, "Glue & Sheen");
    setParam (p, "s1_lift", 40.0f);
    p.prepareToPlay (fs, blockSize);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    ASSERT_NE (editor, nullptr);
    editor->setSize (dmq::DynamiqEditor::designWidth, dmq::DynamiqEditor::designHeight);
    auto& panel = panelOf (*editor);
    playLoop (p, 4.0, [&panel] { panel.tick(); });

    auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
    EXPECT_EQ (image.getWidth(), 1280);
    EXPECT_EQ (image.getHeight(), 904);

    // Set SH_SNAPSHOT=/path/to/file.png to look at the result.
    if (auto path = juce::SystemStats::getEnvironmentVariable ("SH_SNAPSHOT", {}); path.isNotEmpty())
    {
        juce::File file (path);
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (image, out);
    }
}

TEST_F (ProcessorTest, EveryParameterHasAControlInsideThePanel)
{
    DynamiqProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto& panel = panelOf (*editor);
    const auto area = panel.getLocalBounds();
    for (auto* param : p.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param);
        ASSERT_NE (ranged, nullptr);
        auto* c = panel.findControl (ranged->getParameterID());
        ASSERT_NE (c, nullptr) << ranged->getParameterID().toStdString();
        EXPECT_TRUE (area.contains (c->getBounds())) << ranged->getParameterID().toStdString();
    }
}

TEST_F (ProcessorTest, StageOffDimsItsControlsAndCleanDimsTheTone)
{
    DynamiqProcessor p;
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    auto& panel = panelOf (*editor);
    setParam (p, "s2_char", 0.0f);
    setParam (p, "s2_on", 0.0f);
    panel.tick();
    EXPECT_LT (panel.findControl ("s2_thr")->getAlpha(), 0.5f);
    EXPECT_FLOAT_EQ (panel.findControl ("s2_on")->getAlpha(), 1.0f);   // still reachable
    EXPECT_FALSE (panel.findControl ("s2_drive")->isEnabled());
    setParam (p, "s2_char", 2.0f);
    EXPECT_TRUE (panel.findControl ("s2_drive")->isEnabled());

    // Side threshold only in Mid/Side; manual makeup only without Auto.
    EXPECT_FALSE (panel.findControl ("s1_side")->isEnabled());
    setParam (p, "proc", 1.0f);
    EXPECT_TRUE (panel.findControl ("s1_side")->isEnabled());
    EXPECT_FALSE (panel.findControl ("makeup")->isEnabled());
    setParam (p, "auto_mu", 0.0f);
    EXPECT_TRUE (panel.findControl ("makeup")->isEnabled());
}

TEST_F (ProcessorTest, HistoryRecordsOnePointEveryTenMilliseconds)
{
    DynamiqProcessor p;
    p.prepareToPlay (fs, blockSize);
    playLoop (p, 1.0);
    std::array<DynamiqProcessor::HistoryPoint, 256> points;
    const auto n = p.readHistory (points.data(), (int) points.size());
    EXPECT_NEAR (n, 99, 2);
    float most = 0.0f, loudest = -120.0f;
    for (int i = 0; i < n; ++i)
    {
        most = std::max (most, points[(size_t) i].levelDb + points[(size_t) i].peakDb);
        loudest = std::max (loudest, points[(size_t) i].inDb);
    }
    EXPECT_GT (most, 1.0f);      // the loop is compressed
    EXPECT_GT (loudest, -12.0f);
    EXPECT_EQ (p.readHistory (points.data(), (int) points.size()), 0);   // read once
}

TEST_F (ProcessorTest, StaticCurveFollowsThresholdRatioAndLift)
{
    DynamiqProcessor p;
    setParam (p, "s1_knee", 0.0f);
    setParam (p, "s2_on", 0.0f);
    setParam (p, "s1_thr", -20.0f);
    setParam (p, "s1_ratio", 2.0f);
    using dmq::ui::CurveDisplay;
    EXPECT_NEAR (CurveDisplay::staticOutput (p.apvts, -30.0), -30.0, 0.01);
    EXPECT_NEAR (CurveDisplay::staticOutput (p.apvts, -10.0), -15.0, 0.05);
    setParam (p, "s1_lift", 50.0f);   // 1:2 upward under -30 dB
    setParam (p, "s1_below", -30.0f);
    setParam (p, "s1_range", 12.0f);
    setParam (p, "s1_floor", -80.0f);
    EXPECT_NEAR (CurveDisplay::staticOutput (p.apvts, -40.0), -35.0, 0.3);
}

TEST_F (ProcessorTest, ToneScopeRunsTheRealSaturator)
{
    using dmq::ui::ToneScope;
    const auto quiet = ToneScope::simulate (0, 6.0, 0.0, 0.05);   // Tape
    const auto loud = ToneScope::simulate (0, 6.0, 0.0, 1.0);
    ASSERT_FALSE (loud.in.empty());
    EXPECT_GT (loud.harmonicsDb[2], quiet.harmonicsDb[2] + 10.0f);   // H3 grows with level
    const auto even = ToneScope::simulate (1, 12.0, 80.0, 1.0);      // Tube, biased to even
    EXPECT_GT (even.harmonicsDb[1], even.harmonicsDb[2]);
}

TEST_F (ProcessorTest, FactoryPresetsLoadAndTrackEdits)
{
    DynamiqProcessor p;
    int count = 0;
    for (const auto& preset : p.presets.getPresets())
        if (! preset.user)
        {
            p.presets.load (preset);
            EXPECT_EQ (p.presets.getCurrentName(), preset.name);
            EXPECT_FALSE (p.presets.isModified()) << preset.name.toStdString();
            ++count;
        }
    EXPECT_GE (count, 8);
    loadPreset (p, "Init");
    EXPECT_FLOAT_EQ (valueOf (p, "s1_thr"), -18.0f);
    setParam (p, "s1_thr", -25.0f);
    EXPECT_TRUE (p.presets.isModified());

    const auto dir = dmq::PresetManager::getUserDirectory();
    EXPECT_EQ (dir.getParentDirectory().getFileName(), "SPECTRA DYNAMIQ");
}

TEST_F (ProcessorTest, ABKeepsTwoSettingsButNotTheSessionOnes)
{
    DynamiqProcessor p;
    setParam (p, "s1_thr", -20.0f);
    p.presets.switchToSlot (1);   // B starts as a copy of A
    EXPECT_NEAR (valueOf (p, "s1_thr"), -20.0f, 1e-3f);
    setParam (p, "s1_thr", -30.0f);
    p.presets.switchToSlot (0);
    EXPECT_NEAR (valueOf (p, "s1_thr"), -20.0f, 1e-3f);
    p.presets.switchToSlot (1);
    EXPECT_NEAR (valueOf (p, "s1_thr"), -30.0f, 1e-3f);

    setParam (p, "os", 0.0f);
    setParam (p, "bypass", 1.0f);
    p.presets.switchToSlot (0);
    EXPECT_NEAR (valueOf (p, "os"), 0.0f, 1e-3f);
    EXPECT_NEAR (valueOf (p, "bypass"), 1.0f, 1e-3f);
}

TEST_F (ProcessorTest, PresetNameComesBackWithTheSession)
{
    DynamiqProcessor p;
    loadPreset (p, "Tape Bus");
    juce::MemoryBlock state;
    p.getStateInformation (state);
    DynamiqProcessor other;
    other.setStateInformation (state.getData(), (int) state.getSize());
    EXPECT_EQ (other.presets.getCurrentName(), "Tape Bus");
}

TEST_F (ProcessorTest, DefaultsToFourTimesOversampling)
{
    DynamiqProcessor p;
    auto* os = dynamic_cast<juce::AudioParameterChoice*> (p.apvts.getParameter ("os"));
    ASSERT_NE (os, nullptr);
    EXPECT_EQ (os->getIndex(), 2);
}
