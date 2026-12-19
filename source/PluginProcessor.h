#pragma once

#include "Parameters.h"
#include "PresetManager.h"
#include "dsp/BypassSwitch.h"
#include "dsp/CompressorEngine.h"
#include "dsp/LatencyDelay.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

namespace dmq
{

/** SPECTRA | DYNAMIQ, test prototype.

    Input gain, Mid/Side encode, one oversampler around the compressor
    engine (Level, Tone 1, Peak, Tone 2, makeup), decode, Mix against a
    latency-matched dry path, output trim, bypass dip.
*/
class DynamiqProcessor final : public juce::AudioProcessor
{
public:
    DynamiqProcessor();

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    juce::AudioProcessorValueTreeState apvts;
    PresetManager presets { apvts };   // message thread only

    /** Meters for the editor (largest since the last call; lock free). */
    struct Meters
    {
        float levelDb = 0.0f, peakDb = 0.0f, liftDb = 0.0f, makeupDb = 0.0f;
        bool holding = false;
        float inPeak = 0.0f, outPeak = 0.0f;   // linear
        std::array<float, 2> levelCh {}, peakCh {};   // dB per channel (L/R, or M/S in Mid/Side)
        std::array<float, 2> inCh {}, outCh {};       // linear peak per channel (L/R)
    };
    Meters takeMeters() noexcept;

    /** The gain-reduction history: one point per 10 ms, written by the audio
        thread into a lock-free queue, read by the editor (message thread). */
    struct HistoryPoint
    {
        float inDb = -120.0f, outDb = -120.0f;          // peak level over the step (L/R)
        float levelDb = 0.0f, peakDb = 0.0f, liftDb = 0.0f;   // reduction / lift, the larger channel
    };
    static constexpr double historyStepSeconds = 0.01;
    /** Copies up to `max` new points, oldest first; returns how many. */
    int readHistory (HistoryPoint* dest, int max) noexcept;

private:
    void updateFromParameters() noexcept;
    void updateLatency();
    void processWet (float* mid, float* side, int numSamples) noexcept;
    void resetProcessingPath() noexcept;

    std::atomic<float>* param (const char* id) const { return apvts.getRawParameterValue (id); }
    bool on (const char* id) const noexcept { return param (id)->load() > 0.5f; }
    int choice (const char* id) const noexcept { return juce::roundToInt (param (id)->load()); }
    double value (const char* id) const noexcept { return param (id)->load(); }

    juce::AudioParameterBool* bypassParam = nullptr;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> inputGainSmoothed, outputGainSmoothed;
    juce::SmoothedValue<float> mixSmoothed;
    dsp::BypassSwitch bypassSwitch;
    juce::AudioBuffer<float> dryBuffer;

    std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 2> oversamplers;   // 2x, 4x
    int oversamplingIndex = -1;  // 0 = 1x, 1 = 2x, 2 = 4x
    juce::dsp::Oversampling<float>& oversampler() noexcept { return *oversamplers[(size_t) oversamplingIndex - 1]; }

    dsp::LatencyDelay dryDelay;       // base rate: the dry path waits for the wet one
    dsp::LatencyDelay oversampledPad; // oversampled rate: pads the filters' fractional latency
    dsp::CompressorEngine engine;
    bool suspended = false;
    double currentSampleRate = 48000.0;

    std::atomic<float> levelMeter { 0.0f }, peakMeter { 0.0f }, liftMeter { 0.0f }, makeupMeter { 0.0f };
    std::atomic<bool> holdingMeter { false };
    std::atomic<float> inPeak { 0.0f }, outPeak { 0.0f };
    std::array<std::atomic<float>, 2> inCh {}, outCh {}, levelCh {}, peakCh {};

    void addHistory (int numSamples, float inMax, float outMax, const dsp::CompressorEngine::Meters&) noexcept;
    static constexpr int historyCapacity = 1024;
    std::array<HistoryPoint, historyCapacity> historyBuffer {};
    juce::AbstractFifo historyFifo { historyCapacity };
    HistoryPoint historyAccumulator;
    int historyCountdown = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamiqProcessor)
};

} // namespace dmq
