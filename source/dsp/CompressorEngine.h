#pragma once

#include "BandSaturator.h"
#include "Dynamics.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace dmq::dsp
{

/** The wet path of SPECTRA | DYNAMIQ, on a Mid/Side pair at the processing
    (oversampled) rate:

        Level -> Tone 1 -> Peak -> Tone 2 -> makeup       (or Peak first)

    - Stereo: the stages detect and act on Left and Right; the tone stages
      saturate Left and Right. Mid/Side: both work on Mid and Side.
    - Link (0..1) blends each channel's gain towards the shared one.
    - Each tone stage is a BandSaturator (from TRANSMORPHIQ): Clean is its
      padded clean path (no colour at all), Tape/Tube/Iron/Clip saturate with
      Drive, Asymmetry and per-stage Auto-gain. Both always pad, so the
      latency never changes.
    - Makeup: manual, or Auto: follows the average downward reduction (3 s),
      not the upward lift, so lift is heard as lift.
    - Sidechain listen: the output is what the first stage's detector hears
      (after the sidechain high-pass), as Mid/Side. Monitoring only.

    Plain C++, no allocation. Not thread safe: run on the audio thread. */
class CompressorEngine
{
public:
    enum class Processing { stereo = 0, midSide };
    enum class Order { levelFirst = 0, peakFirst };
    enum class Tone { clean = 0, tape, tube, iron, clip };

    struct ToneSettings
    {
        Tone tone = Tone::clean;
        double driveDb = 0.0;     // 0..24 on the panel
        double asymmetry = 0.0;   // -1..+1
        bool autoGain = true;
    };

    struct Settings
    {
        LevelStage::Settings level;
        PeakStage::Settings peak;
        ToneSettings tone1, tone2;
        Processing processing = Processing::stereo;
        Order order = Order::levelFirst;
        double link = 1.0;
        bool autoMakeup = true;
        double makeupDb = 0.0;
        bool sidechainListen = false;
    };

    /** The panel's Drive 0..24 dB maps to the saturator's -12..+12 dB: at 0 a
        mastering-level signal is only just touched, at 24 it is pushed hard. */
    static constexpr double driveOffsetDb = -12.0;
    static constexpr double autoMakeupSeconds = 3.0;

    /** Base-rate samples the two tone stages add. */
    static constexpr int latency (int factor) noexcept { return 2 * BandSaturator::latency (factor); }

    void prepare (double processingRate, int oversamplingFactor) noexcept
    {
        rate = processingRate > 0.0 ? processingRate : 48000.0;
        level.prepare (rate);
        peak.prepare (rate);
        for (auto& t : tones)
            t.prepare (rate, oversamplingFactor, AntiAlias::adaa2);
        for (auto& pair : listenFilters)
            for (auto& f : pair)
                f.prepare (rate);
        makeupCoefficient = dyn::coefficient (autoMakeupSeconds, rate);
        gainCoefficient = dyn::coefficient (0.02, rate);
        reset();
    }

    void reset() noexcept
    {
        level.reset();
        peak.reset();
        for (auto& t : tones)
            t.reset();
        for (auto& pair : listenFilters)
            for (auto& f : pair)
                f.reset();
        averageReduction = 0.0;
        makeup = targetMakeup();
        clearMeters();
    }

    void setSettings (const Settings& s) noexcept
    {
        settings = s;
        level.setSettings (s.level);
        peak.setSettings (s.peak);
        tones[0].setSettings (toneSettings (s.tone1));
        tones[1].setSettings (toneSettings (s.tone2));
    }

    /** Jumps smoothed values to their targets (after prepare or a preset load). */
    void snap() noexcept
    {
        for (auto& t : tones)
            t.snap();
        makeup = targetMakeup();
    }

    void process (float* mid, float* side, int numSamples) noexcept
    {
        const bool stereo = settings.processing == Processing::stereo;
        const bool peakFirst = settings.order == Order::peakFirst;
        for (int i = 0; i < numSamples; ++i)
        {
            double m = mid[i], s = side != nullptr ? side[i] : 0.0;
            double listen[2] { 0.0, 0.0 };
            if (settings.sidechainListen)
            {
                // What the first stage's detector hears, as Mid/Side.
                auto& f = peakFirst ? listenFilters[1] : listenFilters[0];
                f[0].setFrequency (peakFirst ? settings.peak.sidechainHz : settings.level.sidechainHz);
                f[1].setFrequency (peakFirst ? settings.peak.sidechainHz : settings.level.sidechainHz);
                const auto a = f[0].process (stereo ? m + s : m), b = f[1].process (stereo ? m - s : s);
                listen[0] = stereo ? 0.5 * (a + b) : a;
                listen[1] = stereo ? 0.5 * (a - b) : b;
            }

            for (int k = 0; k < 2; ++k)
            {
                const bool isLevel = (k == 0) != peakFirst;
                const auto a = stereo ? m + s : m, b = stereo ? m - s : s;
                auto g = isLevel ? level.process (a, b) : peak.process (a, b);
                dyn::link (g, settings.link);
                const auto ga = dyn::fromDb (g[0]) * a, gb = dyn::fromDb (g[1]) * b;
                m = stereo ? 0.5 * (ga + gb) : ga;
                s = stereo ? 0.5 * (ga - gb) : gb;

                // Tone 1 always follows the Level stage, Tone 2 the Peak stage.
                auto& tone = tones[isLevel ? 0 : 1];
                float tm = static_cast<float> (m), ts = static_cast<float> (s);
                tone.process (tm, ts);
                m = tm;
                s = ts;
            }

            // Auto makeup follows the average downward reduction, not the lift.
            const auto reduction = std::max (level.reductionDb (0), level.reductionDb (1))
                                 + std::max (peak.reductionDb (0), peak.reductionDb (1));
            averageReduction = reduction + makeupCoefficient * (averageReduction - reduction);
            const auto target = targetMakeup();
            makeup = target + gainCoefficient * (makeup - target);
            const auto gain = dyn::fromDb (makeup);

            if (settings.sidechainListen)
            {
                m = listen[0];
                s = listen[1];
            }
            else
            {
                m *= gain;
                s *= gain;
            }
            mid[i] = static_cast<float> (m);
            if (side != nullptr)
                side[i] = static_cast<float> (s);

            meters.level = std::max (meters.level, std::max (level.reductionDb (0), level.reductionDb (1)));
            meters.peak = std::max (meters.peak, std::max (peak.reductionDb (0), peak.reductionDb (1)));
            meters.lift = std::max (meters.lift, std::max (level.liftDb (0), level.liftDb (1)));
        }
        meters.makeup = makeup;
        meters.holding = level.holding();
    }

    struct Meters
    {
        double level = 0.0, peak = 0.0, lift = 0.0;   // dB, largest since the last take
        double makeup = 0.0;
        bool holding = false;                          // upward lift held under the Floor
    };

    /** The meters since the last call, then starts them over. */
    Meters takeMeters() noexcept
    {
        const auto m = meters;
        clearMeters();
        return m;
    }

    const BandSaturator& toneStage (int index) const noexcept { return tones[(size_t) (index & 1)]; }

private:
    using AntiAlias = AnalogSaturator::AntiAlias;

    BandSaturator::Settings toneSettings (const ToneSettings& t) const noexcept
    {
        BandSaturator::Settings b;
        const bool clean = t.tone == Tone::clean;
        b.character = static_cast<BandSaturator::Character> (clean ? 0 : static_cast<int> (t.tone) - 1);
        b.driveDb = t.driveDb + driveOffsetDb;
        b.asymmetry = t.asymmetry;
        b.harmonicsOnly = false;
        b.mix = clean ? 0.0 : 1.0;
        b.autoGain = t.autoGain;
        b.domain = settings.processing == Processing::stereo ? BandSaturator::Domain::leftRight : BandSaturator::Domain::midSide;
        b.applies = { true, true };
        return b;
    }

    double targetMakeup() const noexcept { return settings.autoMakeup ? averageReduction : settings.makeupDb; }

    void clearMeters() noexcept
    {
        meters.level = meters.peak = meters.lift = 0.0;
    }

    double rate = 48000.0, makeupCoefficient = 0.0, gainCoefficient = 0.0;
    double averageReduction = 0.0, makeup = 0.0;
    Settings settings;
    LevelStage level;
    PeakStage peak;
    std::array<BandSaturator, 2> tones;
    std::array<std::array<dyn::SidechainFilter, 2>, 2> listenFilters {};
    Meters meters;
};

} // namespace dmq::dsp
