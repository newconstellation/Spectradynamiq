#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace dmq
{

namespace
{
    constexpr double rampSeconds = 0.02;
    constexpr int stateVersion = 1;

    void storeMax (std::atomic<float>& a, float v) noexcept
    {
        auto cur = a.load (std::memory_order_relaxed);
        while (v > cur && ! a.compare_exchange_weak (cur, v, std::memory_order_relaxed)) {}
    }

    float peakOf (const float* data, int n) noexcept
    {
        const auto r = juce::FloatVectorOperations::findMinAndMax (data, n);
        return juce::jmax (r.getEnd(), -r.getStart());
    }
}

DynamiqProcessor::DynamiqProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createParameterLayout())
{
    bypassParam = dynamic_cast<juce::AudioParameterBool*> (apvts.getParameter (ids::bypass));
    using OS = juce::dsp::Oversampling<float>;
    for (size_t i = 0; i < 2; ++i)
        // Max-quality linear-phase FIR (TRANSMORPHIQ's default). Not JUCE's
        // integer-latency option: updateLatency() pads the fraction exactly.
        oversamplers[i] = std::make_unique<OS> (2, i + 1, OS::filterHalfBandFIREquiripple, true, false);
}

bool DynamiqProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void DynamiqProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;
    inputGainSmoothed.reset (sampleRate, rampSeconds);
    outputGainSmoothed.reset (sampleRate, rampSeconds);
    mixSmoothed.reset (sampleRate, rampSeconds);
    inputGainSmoothed.setCurrentAndTargetValue (juce::Decibels::decibelsToGain ((float) value (ids::inputGain)));
    outputGainSmoothed.setCurrentAndTargetValue (juce::Decibels::decibelsToGain ((float) value (ids::outputGain)));
    mixSmoothed.setCurrentAndTargetValue ((float) value (ids::mix) / 100.0f);
    bypassSwitch.prepare (sampleRate, bypassParam->get());

    const auto maxBlock = juce::jmax (1, samplesPerBlock);
    dryBuffer.setSize (2, maxBlock);
    int maxLatency = 0;
    for (auto& os : oversamplers)
    {
        os->initProcessing ((size_t) maxBlock);
        os->reset();
        maxLatency = juce::jmax (maxLatency, (int) std::ceil (os->getLatencyInSamples()));
    }
    dryDelay.prepare (maxLatency + dsp::CompressorEngine::latency (1));
    oversampledPad.prepare (4);
    oversamplingIndex = -1;
    suspended = false;

    updateFromParameters();
    updateLatency();
    engine.snap();
}

void DynamiqProcessor::updateLatency()
{
    const auto index = juce::jlimit (0, 2, choice (ids::oversampling));
    if (index == oversamplingIndex)
        return;
    oversamplingIndex = index;
    const auto factor = 1 << index;

    // The filters' latency can end in a fraction of a base-rate sample; that
    // fraction is whole oversampled samples, padded at the oversampled rate.
    int latency = 0, pad = 0;
    if (index > 0)
    {
        const auto raw = (double) oversampler().getLatencyInSamples();
        latency = (int) std::ceil (raw - 1.0e-6);
        pad = juce::roundToInt ((latency - raw) * factor);
        oversampler().reset();
    }
    oversampledPad.setDelay (pad);
    oversampledPad.reset();
    engine.prepare (currentSampleRate * factor, factor);
    updateFromParameters();
    engine.snap();
    latency += dsp::CompressorEngine::latency (factor);
    dryDelay.setDelay (latency);
    setLatencySamples (latency);
    bypassSwitch.setLatency (latency);
}

void DynamiqProcessor::reset()
{
    for (auto& os : oversamplers)
        os->reset();
    dryDelay.reset();
    oversampledPad.reset();
    engine.reset();
}

void DynamiqProcessor::updateFromParameters() noexcept
{
    using E = dsp::CompressorEngine;
    E::Settings s;
    const auto hpf = value (ids::sidechainHpf);

    s.level.on = on (ids::levelOn);
    s.level.thresholdDb = value (ids::levelThreshold);
    s.level.ratio = value (ids::levelRatio);
    s.level.release = static_cast<dsp::LevelStage::Release> (juce::jlimit (0, 3, choice (ids::levelRelease)));
    s.level.belowDb = value (ids::levelBelow);
    s.level.upRatio = upwardRatio (value (ids::levelLift));
    s.level.rangeDb = value (ids::levelRange);
    s.level.floorDb = value (ids::levelFloor);
    s.level.sidechainHz = hpf;
    s.level.kneeDb = value (ids::levelKnee);
    s.level.maxReductionDb = value (ids::levelMaxGr);
    s.levelSideOffsetDb = value (ids::levelSide);

    s.peak.on = on (ids::peakOn);
    s.peak.thresholdDb = value (ids::peakThreshold);
    s.peak.ratio = value (ids::peakRatio);
    s.peak.attackMs = value (ids::peakAttack);
    s.peak.releaseMs = value (ids::peakRelease);
    s.peak.adaptive = on (ids::peakAdapt);
    s.peak.sidechainHz = hpf;
    s.peak.kneeDb = value (ids::peakKnee);
    s.peak.maxReductionDb = value (ids::peakMaxGr);
    s.peakSideOffsetDb = value (ids::peakSide);

    auto tone = [this] (const char* t, const char* d, const char* a, const char* g)
    {
        E::ToneSettings ts;
        ts.tone = static_cast<E::Tone> (juce::jlimit (0, 4, choice (t)));
        ts.driveDb = value (d);
        ts.asymmetry = value (a) / 100.0;
        ts.autoGain = on (g);
        return ts;
    };
    s.tone1 = tone (ids::tone1, ids::drive1, ids::asym1, ids::autoGain1);
    s.tone2 = tone (ids::tone2, ids::drive2, ids::asym2, ids::autoGain2);

    s.processing = choice (ids::processing) == 1 ? E::Processing::midSide : E::Processing::stereo;
    s.order = choice (ids::order) == 1 ? E::Order::peakFirst : E::Order::levelFirst;
    s.link = value (ids::link) / 100.0;
    s.autoMakeup = on (ids::autoMakeup);
    s.makeupDb = value (ids::makeup);
    s.sidechainListen = on (ids::sidechainListen);
    s.dynamic = true;   // the v0.0.2 voicing; the v0.0.1 one stays in the engine only as a test baseline
    s.weight = value (ids::weight) / 100.0;
    s.air = value (ids::air) / 100.0;
    engine.setSettings (s);

    inputGainSmoothed.setTargetValue (juce::Decibels::decibelsToGain ((float) value (ids::inputGain)));
    outputGainSmoothed.setTargetValue (juce::Decibels::decibelsToGain ((float) value (ids::outputGain)));
    mixSmoothed.setTargetValue (s.sidechainListen ? 1.0f : (float) value (ids::mix) / 100.0f);
    bypassSwitch.setBypassed (bypassParam->get());
}

void DynamiqProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto numIn = getTotalNumInputChannels();
    for (auto ch = numIn; ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());
    const auto numChannels = juce::jmin (numIn, 2);
    if (numChannels == 0 || buffer.getNumSamples() == 0)
        return;

    updateLatency();
    updateFromParameters();
    const bool stereo = numChannels == 2;

    if (bypassSwitch.isFullyBypassed())
    {
        suspended = true;
        const auto n = buffer.getNumSamples();
        inputGainSmoothed.skip (n);
        outputGainSmoothed.skip (n);
        mixSmoothed.skip (n);
        for (int ch = 0; ch < numChannels; ++ch)
            dryDelay.process (ch, buffer.getWritePointer (ch), n);
        float level = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto pk = peakOf (buffer.getReadPointer (ch), n);
            storeMax (inCh[(size_t) ch], pk);
            storeMax (outCh[(size_t) ch], pk);
            level = juce::jmax (level, pk);
        }
        storeMax (inPeak, level);
        storeMax (outPeak, level);
        addHistory (n, level, level, {});
        return;
    }
    if (suspended)
    {
        resetProcessingPath();
        bypassSwitch.processingRestarted();
        suspended = false;
    }

    const auto chunk = dryBuffer.getNumSamples();
    for (int start = 0; start < buffer.getNumSamples();)
    {
        // Pieces end on history steps, so each point holds its own 10 ms.
        if (historyCountdown <= 0)
            historyCountdown = juce::jmax (1, juce::roundToInt (historyStepSeconds * currentSampleRate));
        const auto n = juce::jmin (chunk, buffer.getNumSamples() - start, historyCountdown);
        float* left = buffer.getWritePointer (0, start);
        float* right = stereo ? buffer.getWritePointer (1, start) : nullptr;
        for (int ch = 0; ch < numChannels; ++ch)
            dryBuffer.copyFrom (ch, 0, buffer, ch, start, n);

        float inMax = 0.0f, inL = 0.0f, inR = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const auto g = inputGainSmoothed.getNextValue();
            left[i] *= g;
            inL = juce::jmax (inL, std::abs (left[i]));
            if (stereo)
            {
                right[i] *= g;
                inR = juce::jmax (inR, std::abs (right[i]));
                const auto l = left[i], r = right[i];
                left[i] = 0.5f * (l + r);
                right[i] = 0.5f * (l - r);
            }
        }
        inMax = juce::jmax (inL, inR);
        storeMax (inPeak, inMax);
        storeMax (inCh[0], inL);
        storeMax (inCh[1], stereo ? inR : inL);

        processWet (left, right, n);

        for (int ch = 0; ch < numChannels; ++ch)
            dryDelay.process (ch, dryBuffer.getWritePointer (ch), n);
        const float* dryL = dryBuffer.getReadPointer (0);
        const float* dryR = stereo ? dryBuffer.getReadPointer (1) : nullptr;

        float outL = 0.0f, outR = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const auto amount = mixSmoothed.getNextValue();
            const auto out = outputGainSmoothed.getNextValue();
            float wet, dry;
            bypassSwitch.next (wet, dry);
            float l = left[i], r = 0.0f;
            if (stereo)
            {
                const auto m = left[i], s = right[i];
                l = m + s;
                r = m - s;
            }
            left[i] = wet * (dryL[i] + amount * (l - dryL[i])) * out + dry * dryL[i];
            outL = juce::jmax (outL, std::abs (left[i]));
            if (stereo)
            {
                right[i] = wet * (dryR[i] + amount * (r - dryR[i])) * out + dry * dryR[i];
                outR = juce::jmax (outR, std::abs (right[i]));
            }
        }
        const auto outMax = juce::jmax (outL, outR);
        storeMax (outPeak, outMax);
        storeMax (outCh[0], outL);
        storeMax (outCh[1], stereo ? outR : outL);

        const auto m = engine.takeMeters();
        storeMax (levelMeter, (float) m.level);
        storeMax (peakMeter, (float) m.peak);
        storeMax (liftMeter, (float) m.lift);
        for (size_t ch = 0; ch < 2; ++ch)
        {
            storeMax (levelCh[ch], (float) m.levelCh[ch]);
            storeMax (peakCh[ch], (float) m.peakCh[ch]);
        }
        makeupMeter.store ((float) m.makeup, std::memory_order_relaxed);
        holdingMeter.store (m.holding, std::memory_order_relaxed);
        addHistory (n, inMax, outMax, m);
        start += n;
    }
}

void DynamiqProcessor::addHistory (int numSamples, float inMax, float outMax, const dsp::CompressorEngine::Meters& m) noexcept
{
    auto& a = historyAccumulator;
    const auto toDb = [] (float x) { return juce::Decibels::gainToDecibels (x, -120.0f); };
    a.inDb = juce::jmax (a.inDb, toDb (inMax));
    a.outDb = juce::jmax (a.outDb, toDb (outMax));
    a.levelDb = juce::jmax (a.levelDb, (float) m.level);
    a.peakDb = juce::jmax (a.peakDb, (float) m.peak);
    a.liftDb = juce::jmax (a.liftDb, (float) m.lift);
    if (historyCountdown <= 0)
        historyCountdown = juce::jmax (1, juce::roundToInt (historyStepSeconds * currentSampleRate));
    historyCountdown -= numSamples;
    if (historyCountdown > 0)
        return;
    const auto scope = historyFifo.write (1);   // full (editor closed): the point is dropped
    if (scope.blockSize1 > 0)
        historyBuffer[(size_t) scope.startIndex1] = a;
    a = {};
}

int DynamiqProcessor::readHistory (HistoryPoint* dest, int max) noexcept
{
    const auto scope = historyFifo.read (juce::jmin (max, historyFifo.getNumReady()));
    int n = 0;
    for (int i = 0; i < scope.blockSize1; ++i)
        dest[n++] = historyBuffer[(size_t) (scope.startIndex1 + i)];
    for (int i = 0; i < scope.blockSize2; ++i)
        dest[n++] = historyBuffer[(size_t) (scope.startIndex2 + i)];
    return n;
}

void DynamiqProcessor::processWet (float* mid, float* side, int numSamples) noexcept
{
    if (oversamplingIndex == 0)
    {
        engine.process (mid, side, numSamples);
        return;
    }
    float* channels[2] = { mid, side };
    juce::dsp::AudioBlock<float> block (channels, side != nullptr ? 2u : 1u, (size_t) numSamples);
    auto& os = oversampler();
    auto up = os.processSamplesUp (block);
    for (size_t ch = 0; ch < up.getNumChannels(); ++ch)
        oversampledPad.process ((int) ch, up.getChannelPointer (ch), (int) up.getNumSamples());
    engine.process (up.getChannelPointer (0), up.getNumChannels() > 1 ? up.getChannelPointer (1) : nullptr,
                    (int) up.getNumSamples());
    os.processSamplesDown (block);
}

void DynamiqProcessor::resetProcessingPath() noexcept
{
    if (oversamplingIndex > 0)
        oversampler().reset();
    oversampledPad.reset();
    engine.reset();
    engine.snap();
}

DynamiqProcessor::Meters DynamiqProcessor::takeMeters() noexcept
{
    Meters m;
    m.levelDb = levelMeter.exchange (0.0f);
    m.peakDb = peakMeter.exchange (0.0f);
    m.liftDb = liftMeter.exchange (0.0f);
    m.makeupDb = makeupMeter.load();
    m.holding = holdingMeter.load();
    m.inPeak = inPeak.exchange (0.0f);
    m.outPeak = outPeak.exchange (0.0f);
    for (size_t ch = 0; ch < 2; ++ch)
    {
        m.levelCh[ch] = levelCh[ch].exchange (0.0f);
        m.peakCh[ch] = peakCh[ch].exchange (0.0f);
        m.inCh[ch] = inCh[ch].exchange (0.0f);
        m.outCh[ch] = outCh[ch].exchange (0.0f);
    }
    return m;
}

juce::AudioProcessorEditor* DynamiqProcessor::createEditor() { return new DynamiqEditor (*this); }

void DynamiqProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("stateVersion", stateVersion, nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void DynamiqProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

} // namespace dmq

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new dmq::DynamiqProcessor();
}
