#pragma once

#include "PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace dmq
{

/** Test-prototype editor: a meter strip (input, Level and Peak gain
    reduction, upward lift, makeup, output) over JUCE's generic parameter
    editor. The designed panel from the mockup comes later. */
class DynamiqEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit DynamiqEditor (DynamiqProcessor&);
    ~DynamiqEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    DynamiqProcessor& processor;
    juce::GenericAudioProcessorEditor generic;

    struct Display { float in = -60.0f, out = -60.0f, level = 0.0f, peak = 0.0f, lift = 0.0f, makeup = 0.0f; bool holding = false; };
    Display shown;
    std::array<float, 3> holds {};   // level, peak, lift peak-hold
    std::array<int, 3> holdAge {};

    static constexpr int meterHeight = 118;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamiqEditor)
};

} // namespace dmq
