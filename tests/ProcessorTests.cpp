#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <gtest/gtest.h>

#include <cmath>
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

TEST_F (ProcessorTest, EditorOpens)
{
    DynamiqProcessor p;
    p.prepareToPlay (fs, blockSize);
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    ASSERT_NE (editor, nullptr);
    juce::Image img (juce::Image::ARGB, editor->getWidth(), editor->getHeight(), true);
    juce::Graphics g (img);
    editor->paintEntireComponent (g, false);
}

TEST_F (ProcessorTest, DefaultsToFourTimesOversampling)
{
    DynamiqProcessor p;
    auto* os = dynamic_cast<juce::AudioParameterChoice*> (p.apvts.getParameter ("os"));
    ASSERT_NE (os, nullptr);
    EXPECT_EQ (os->getIndex(), 2);
}
