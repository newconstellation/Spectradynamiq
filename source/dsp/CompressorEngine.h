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
    - Voicing (Settings::dynamic). The plugin always runs Dynamic; off is the
      v0.0.1 voicing (feed-forward Level, a tone stage at a fixed drive,
      300 ms auto-gain), kept as a baseline for the tests and dmq_render.
      Dynamic: the Level stage detects on its own output (feedback); each
      tone stage is driven harder as its compressor works (the reduction is
      given back as drive, and a quarter more, up to +12 dB), so the colour
      swells on loud passages instead of thinning when the gain comes down;
      the tone's auto-gain matches over 2 s, holding the average level but
      letting that swell through; Drive starts 6 dB hotter; and two gentle
      first-order shelves follow the stages: Weight (lows, 90 Hz, up to
      +3 dB) and Air (highs, 9 kHz, up to +4 dB).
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
        /** Mid/Side only: the Side threshold relative to the Mid's, per stage. */
        double levelSideOffsetDb = 0.0, peakSideOffsetDb = 0.0;
        Order order = Order::levelFirst;
        double link = 1.0;
        bool autoMakeup = true;
        double makeupDb = 0.0;
        bool sidechainListen = false;
        bool dynamic = false;          // the plugin sets true; false = the v0.0.1 voicing (test baseline)
        double weight = 0.0, air = 0.0; // 0..1
    };

    /** The panel's Drive 0..24 dB maps to the saturator's -12..+12 dB: at 0 a
        mastering-level signal is only just touched, at 24 it is pushed hard. */
    static constexpr double driveOffsetDb = -12.0, dynamicDriveOffsetDb = -6.0;
    /** Dynamic: dB of extra drive per dB of the stage's reduction, and its cap. */
    static constexpr double driveFollow = 1.25, driveFollowMaxDb = 12.0;
    static constexpr double classicAutoGainSeconds = 0.3, dynamicAutoGainSeconds = 2.0;
    static constexpr double weightHz = 90.0, weightMaxDb = 3.0, airHz = 9000.0, airMaxDb = 4.0;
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
        for (auto& f : weightFilters)
            f.setCoefficients (weightHz, rate);
        for (auto& f : airFilters)
            f.setCoefficients (airHz, rate);
        makeupCoefficient = dyn::coefficient (autoMakeupSeconds, rate);
        peakRelease = dyn::coefficient (3.0, rate);
        allowedCoefficient = dyn::coefficient (0.5, rate);
        heldUp = dyn::coefficient (1.0, rate);
        heldDown = dyn::coefficient (15.0, rate);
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
        for (auto& f : weightFilters)
            f.reset();
        for (auto& f : airFilters)
            f.reset();
        averageReduction = heldReduction = 0.0;
        inputPeak = outputPeak = allowedMakeup = 0.0;
        makeup = targetMakeup();
        weightGain = targetWeight();
        airGain = targetAir();
        clearMeters();
    }

    void setSettings (const Settings& s) noexcept
    {
        settings = s;
        auto l = s.level;
        l.feedback = s.dynamic;
        l.twoStage = s.dynamic;
        const bool midSide = s.processing == Processing::midSide;
        l.channel1OffsetDb = midSide ? s.levelSideOffsetDb : 0.0;
        level.setSettings (l);
        auto p = s.peak;
        p.channel1OffsetDb = midSide ? s.peakSideOffsetDb : 0.0;
        peak.setSettings (p);
        tones[0].setSettings (toneSettings (s.tone1));
        tones[1].setSettings (toneSettings (s.tone2));
        for (auto& t : tones)
        {
            t.setAutoGainSeconds (s.dynamic ? dynamicAutoGainSeconds : classicAutoGainSeconds);
            if (! s.dynamic)
                t.setDriveModulation (1.0);
        }
    }

    /** Jumps smoothed values to their targets (after prepare or a preset load). */
    void snap() noexcept
    {
        for (auto& t : tones)
            t.snap();
        makeup = targetMakeup();
        weightGain = targetWeight();
        airGain = targetAir();
    }

    void process (float* mid, float* side, int numSamples) noexcept
    {
        const bool stereo = settings.processing == Processing::stereo;
        const bool peakFirst = settings.order == Order::peakFirst;
        for (int i = 0; i < numSamples; ++i)
        {
            double m = mid[i], s = side != nullptr ? side[i] : 0.0;
            // The input's peak level (Left/Right), held for 3 s: the auto makeup never lifts peaks past it.
            inputPeak = std::max (std::max (std::abs (m + s), std::abs (m - s)), inputPeak * peakRelease);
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
                if (settings.dynamic)
                {
                    // The colour follows the compression: what the stage takes off, and a little more, goes back in as drive.
                    const auto reduced = isLevel ? std::max (level.reductionDb (0), level.reductionDb (1))
                                                 : std::max (peak.reductionDb (0), peak.reductionDb (1));
                    tone.setDriveModulation (dyn::fromDb (std::min (driveFollowMaxDb, driveFollow * reduced)));
                }
                float tm = static_cast<float> (m), ts = static_cast<float> (s);
                tone.process (tm, ts);
                m = tm;
                s = ts;
            }

            // Weight and Air (Dynamic): first-order shelves, x + (g - 1) * band. At g = 1 exactly x.
            weightGain = glide (weightGain, targetWeight());
            airGain = glide (airGain, targetAir());
            {
                const auto lowM = weightFilters[0].processLowPass (m), lowS = weightFilters[1].processLowPass (s);
                const auto highM = m - airFilters[0].processLowPass (m), highS = s - airFilters[1].processLowPass (s);
                m += (weightGain - 1.0) * lowM + (airGain - 1.0) * highM;
                s += (weightGain - 1.0) * lowS + (airGain - 1.0) * highS;
            }

            // Auto makeup follows the average downward reduction, not the lift.
            const auto reduction = std::max (level.reductionDb (0), level.reductionDb (1))
                                 + std::max (peak.reductionDb (0), peak.reductionDb (1));
            averageReduction = reduction + makeupCoefficient * (averageReduction - reduction);
            // Dynamic: the makeup holds on to the reduction of the loud passages (1 s up, 15 s down),
            // as an engineer sets it: loud parts come back to where they were and quiet ones come up.
            heldReduction = reduction + (reduction > heldReduction ? heldUp : heldDown) * (heldReduction - reduction);
            // ...and the same for the processed signal (shelves included) before makeup. Dynamic's makeup is capped so that
            // the loudest peaks come back to where the input's were, never above (no surprise overs).
            outputPeak = std::max (std::max (std::abs (m + s), std::abs (m - s)), outputPeak * peakRelease);
            const auto room = inputPeak > 1.0e-5 && outputPeak > 1.0e-5 ? dyn::toDb (inputPeak / outputPeak) : 24.0;
            allowedMakeup = room + allowedCoefficient * (allowedMakeup - room);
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
            for (int ch = 0; ch < 2; ++ch)
            {
                meters.levelCh[(size_t) ch] = std::max (meters.levelCh[(size_t) ch], level.reductionDb (ch));
                meters.peakCh[(size_t) ch] = std::max (meters.peakCh[(size_t) ch], peak.reductionDb (ch));
            }
        }
        meters.makeup = makeup;
        meters.holding = level.holding();
    }

    struct Meters
    {
        double level = 0.0, peak = 0.0, lift = 0.0;   // dB, largest since the last take
        std::array<double, 2> levelCh {}, peakCh {};   // per channel (L/R or M/S)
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
        b.driveDb = t.driveDb + (settings.dynamic ? dynamicDriveOffsetDb : driveOffsetDb);
        b.asymmetry = t.asymmetry;
        b.harmonicsOnly = false;
        b.mix = clean ? 0.0 : 1.0;
        b.autoGain = t.autoGain;
        b.domain = settings.processing == Processing::stereo ? BandSaturator::Domain::leftRight : BandSaturator::Domain::midSide;
        b.applies = { true, true };
        return b;
    }

    double targetMakeup() const noexcept
    {
        if (! settings.autoMakeup)
            return settings.makeupDb;
        return settings.dynamic ? std::clamp (std::min (heldReduction, allowedMakeup), 0.0, 24.0) : averageReduction;
    }
    double targetWeight() const noexcept { return settings.dynamic ? dyn::fromDb (weightMaxDb * std::clamp (settings.weight, 0.0, 1.0)) : 1.0; }
    double targetAir() const noexcept { return settings.dynamic ? dyn::fromDb (airMaxDb * std::clamp (settings.air, 0.0, 1.0)) : 1.0; }
    double glide (double value, double target) const noexcept
    {
        return std::abs (target - value) < 1.0e-9 ? target : target + gainCoefficient * (value - target);
    }

    void clearMeters() noexcept
    {
        meters.level = meters.peak = meters.lift = 0.0;
        meters.levelCh = meters.peakCh = {};
    }

    double rate = 48000.0, makeupCoefficient = 0.0, gainCoefficient = 0.0;
    double averageReduction = 0.0, heldReduction = 0.0, heldUp = 0.0, heldDown = 0.0, makeup = 0.0,
           inputPeak = 0.0, outputPeak = 0.0, allowedMakeup = 0.0, peakRelease = 0.0, allowedCoefficient = 0.0, weightGain = 1.0, airGain = 1.0;
    std::array<AnalogSaturator::OnePole, 2> weightFilters {}, airFilters {};
    Settings settings;
    LevelStage level;
    PeakStage peak;
    std::array<BandSaturator, 2> tones;
    std::array<std::array<dyn::SidechainFilter, 2>, 2> listenFilters {};
    Meters meters;
};

} // namespace dmq::dsp
