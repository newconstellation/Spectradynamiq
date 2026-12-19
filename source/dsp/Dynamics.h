#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace dmq::dsp
{

/** Shared helpers for the two compressor stages. Gains are in dB; a
    reduction is a positive number, so "gain reduction" reads as it does on
    the meters. Everything runs per sample on two channels (Left/Right or
    Mid/Side, the caller decides). Plain C++, no allocation. */
namespace dyn
{
    inline double toDb (double x) noexcept { return 20.0 * std::log10 (std::max (x, 1.0e-6)); }
    inline double fromDb (double db) noexcept { return std::pow (10.0, db / 20.0); }

    /** One-pole coefficient for a time constant in seconds. */
    inline double coefficient (double seconds, double rate) noexcept
    {
        return seconds <= 0.0 ? 0.0 : std::exp (-1.0 / (seconds * rate));
    }

    /** dB over the threshold, through a quadratic soft knee of `knee` dB
        centred on it. */
    inline double overshoot (double x, double threshold, double knee) noexcept
    {
        const auto over = x - threshold;
        if (knee > 0.0 && over > -0.5 * knee && over < 0.5 * knee)
        {
            const auto t = over + 0.5 * knee;
            return t * t / (2.0 * knee);
        }
        return over <= 0.0 ? 0.0 : over;
    }

    /** Downward gain computer (feed-forward): reduction in dB for an input
        level x (dBFS). */
    inline double reduction (double x, double threshold, double ratio, double knee) noexcept
    {
        return (1.0 - 1.0 / std::max (1.0, ratio)) * overshoot (x, threshold, knee);
    }

    /** Feedback gain computer: reduction in dB from the stage's own output
        level y. A slope of (ratio - 1) on the output settles to the same
        ratio on the input: y - T = (x - T) / ratio. */
    inline double feedbackReduction (double y, double threshold, double ratio, double knee) noexcept
    {
        return (std::max (1.0, ratio) - 1.0) * overshoot (y, threshold, knee);
    }

    /** Max GR: a stage never takes off more than `maxDb`. At or above
        `maxOff` it is off. A 1 dB soft corner so the ceiling does not click. */
    inline constexpr double maxOff = 24.0;
    inline double limitReduction (double r, double maxDb) noexcept
    {
        if (maxDb >= maxOff)
            return r;
        constexpr double corner = 1.0;
        if (r <= maxDb - corner)
            return r;
        if (r >= maxDb + corner)
            return maxDb;
        const auto t = r - (maxDb - corner);   // 0..2 corner: quadratic blend from slope 1 to slope 0
        return maxDb - corner + t - t * t / (4.0 * corner);
    }

    /** Upward gain computer: lift in dB for a level x below `below`, with an
        upward ratio of 1:ratio, capped at `range` dB. */
    inline double lift (double x, double below, double ratio, double range) noexcept
    {
        const auto under = below - x;
        if (under <= 0.0 || ratio <= 1.0)
            return 0.0;
        return std::min (range, under * (1.0 - 1.0 / ratio));
    }

    /** Sidechain high-pass: a 12 dB/oct Butterworth (TPT state variable
        filter) on the detector only. At or below `offHz` it is off. */
    struct SidechainFilter
    {
        static constexpr double offHz = 20.5;

        void prepare (double sampleRate) noexcept
        {
            rate = sampleRate;
            g = 0.0;   // forces a retune: same frequency, new rate
            setFrequency (hz);
            reset();
        }
        void reset() noexcept { s1 = s2 = 0.0; }

        void setFrequency (double frequency) noexcept
        {
            if (std::abs (frequency - hz) < 1.0e-6 && g > 0.0)
                return;
            hz = frequency;
            on = frequency > offHz;
            g = std::tan (std::numbers::pi * std::clamp (frequency, 10.0, 0.45 * rate) / rate);
            k = std::numbers::sqrt2;   // Q = 0.707
            a1 = 1.0 / (1.0 + g * (g + k));
        }

        double process (double x) noexcept
        {
            const auto hp = (x - (g + k) * s1 - s2) * a1;
            const auto v1 = g * hp;
            const auto bp = v1 + s1;
            s1 = bp + v1;
            const auto v2 = g * bp;
            const auto lp = v2 + s2;
            s2 = lp + v2;
            return on ? hp : x;
        }

        double rate = 48000.0, hz = 20.0, g = 0.0, k = std::numbers::sqrt2, a1 = 1.0, s1 = 0.0, s2 = 0.0;
        bool on = false;
    };

    /** Detector link: 0 = each channel on its own, 1 = both follow the
        larger reduction (smaller lift). */
    inline void link (std::array<double, 2>& gainDb, double amount) noexcept
    {
        const auto shared = std::min (gainDb[0], gainDb[1]);   // gains are negative for reduction
        for (auto& g : gainDb)
            g = amount * shared + (1.0 - amount) * g;
    }
}

/** Stage 1, Level: a smooth, program-dependent leveller.

    RMS detector (10 ms), a soft knee (8 dB by default), an attack that softens from
    12 ms to 32 ms as the reduction becomes sustained, and a release that is
    Fast (80 ms), Medium (300 ms), Slow (1.2 s) or Program: 70 ms after short
    peaks, stretching towards 1.7 s while the reduction has been held for a
    while, which is how an optical leveller behaves.

    Upward (optional): below `below` dBFS, quiet material is lifted at
    1:upRatio, by at most `range` dB. The lift rises over 250 ms and falls
    back over 60 ms. Under `floor` dBFS it holds where it is instead of
    chasing the signal down, so fades, reverb tails and noise between songs
    are not pulled up. */
class LevelStage
{
public:
    enum class Release { fast = 0, medium, slow, program };

    struct Settings
    {
        bool on = true;
        double thresholdDb = -18.0, ratio = 2.0;
        Release release = Release::program;
        double belowDb = -30.0, upRatio = 1.0, rangeDb = 6.0, floorDb = -60.0;   // upRatio 1 = upward off
        double sidechainHz = 20.0;
        double kneeDb = 8.0;
        double maxReductionDb = dyn::maxOff;   // Max GR; maxOff = no limit
        /** Added to the threshold on the second channel only. The engine sets
            it to the Side offset in Mid/Side and to 0 in Stereo. */
        double channel1OffsetDb = 0.0;
        /** Feedback detection: the detector listens to the stage's own
            output, as classic levelling amplifiers do. The grip eases in and
            follows the programme more; the ratio still means what it says. */
        bool feedback = false;
        /** Two-stage Program release: a slow part (500 ms up, 2 s down)
            carries the average level, and a fast part (12 ms up, 90 ms
            down) takes what stands above it and lets go at once. Loud hits
            are held without the whole mix ducking after them, so the gain
            moves with the music instead of riding slowly behind it. */
        bool twoStage = false;
    };
    static constexpr double slowUp = 0.5, slowDown = 2.0, quickUp = 0.012, quickDown = 0.09;

    static constexpr double defaultKneeDb = 8.0, rmsSeconds = 0.01;
    static constexpr double attackFast = 0.012, attackSlow = 0.032;
    static constexpr double sustainSeconds = 1.5, sustainedAboveDb = 1.5;
    static constexpr double programFast = 0.07, programSlow = 1.7;
    static constexpr std::array<double, 3> fixedRelease { 0.08, 0.3, 1.2 };
    static constexpr double liftRise = 0.25, liftFall = 0.06;

    void prepare (double sampleRate) noexcept
    {
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        for (auto& f : filters)
            f.prepare (rate);
        rmsCoefficient = dyn::coefficient (rmsSeconds, rate);
        sustainCoefficient = dyn::coefficient (sustainSeconds, rate);
        riseCoefficient = dyn::coefficient (liftRise, rate);
        fallCoefficient = dyn::coefficient (liftFall, rate);
        offCoefficient = dyn::coefficient (0.05, rate);
        reset();
    }

    void reset() noexcept
    {
        channels = {};
        for (auto& f : filters)
            f.reset();
    }

    void setSettings (const Settings& s) noexcept
    {
        settings = s;
        for (auto& f : filters)
            f.setFrequency (s.sidechainHz);
    }

    /** Detects on (x0, x1) and returns each channel's gain in dB (negative =
        reduction, positive = lift), before linking. */
    std::array<double, 2> process (double x0, double x1) noexcept
    {
        const double in[2] { x0, x1 };
        std::array<double, 2> gain {};
        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& c = channels[ch];
            const auto d = filters[ch].process (in[ch]);
            c.meanSquare = d * d + rmsCoefficient * (c.meanSquare - d * d);
            const auto level = dyn::toDb (std::sqrt (2.0 * c.meanSquare));   // a sine reads its peak

            const auto threshold = settings.thresholdDb + (ch == 1 ? settings.channel1OffsetDb : 0.0);
            double target = 0.0;
            if (settings.on && settings.feedback)
            {
                // The output's level: the detector's level less the reduction in
                // use. One loop, no second lag, so it cannot overshoot; the
                // loop makes the attack and release quicker as the ratio rises,
                // as feedback levellers do.
                target = dyn::feedbackReduction (level - c.reduction, threshold, settings.ratio, settings.kneeDb);
            }
            else if (settings.on)
            {
                target = dyn::reduction (level, threshold, settings.ratio, settings.kneeDb);
            }
            target = dyn::limitReduction (target, settings.maxReductionDb);
            const auto held = target > sustainedAboveDb ? 1.0 : 0.0;
            c.sustained = held + sustainCoefficient * (c.sustained - held);

            if (settings.twoStage && settings.release == Release::program)
            {
                c.slow = target + dyn::coefficient (target > c.slow ? slowUp : slowDown, rate) * (c.slow - target);
                const auto above = std::max (0.0, target - c.slow);
                c.quick = above + dyn::coefficient (above > c.quick ? quickUp : quickDown, rate) * (c.quick - above);
                c.reduction = std::min (c.slow + c.quick, settings.maxReductionDb);   // the target is already limited
            }
            else
            {
                double release;
                if (settings.release == Release::program)
                    release = programFast + (programSlow - programFast) * c.sustained;
                else
                    release = fixedRelease[(size_t) settings.release];
                const auto attack = attackFast + (attackSlow - attackFast) * c.sustained;
                const auto k = dyn::coefficient (target > c.reduction ? attack : release, rate);
                c.reduction = target + k * (c.reduction - target);
                c.slow = c.reduction;
                c.quick = 0.0;
            }

            if (settings.on && settings.upRatio > 1.0)
            {
                if (level > settings.floorDb)
                {
                    const auto up = dyn::lift (level, settings.belowDb, settings.upRatio, settings.rangeDb);
                    const auto kl = up > c.lift ? riseCoefficient : fallCoefficient;
                    c.lift = up + kl * (c.lift - up);
                    c.holding = false;
                }
                else
                {
                    c.holding = true;   // under the floor: keep the lift where it is
                }
            }
            else
            {
                c.lift *= offCoefficient;
                c.holding = false;
            }
            gain[ch] = c.lift - c.reduction;
        }
        return gain;
    }

    double reductionDb (int ch) const noexcept { return channels[(size_t) (ch & 1)].reduction; }
    double liftDb (int ch) const noexcept { return channels[(size_t) (ch & 1)].lift; }
    bool holding() const noexcept { return channels[0].holding || channels[1].holding; }

private:
    struct Channel
    {
        double meanSquare = 0.0, sustained = 0.0, reduction = 0.0, slow = 0.0, quick = 0.0, lift = 0.0;
        bool holding = false;
    };

    double rate = 48000.0, rmsCoefficient = 0.0, sustainCoefficient = 0.0;
    double riseCoefficient = 0.0, fallCoefficient = 0.0, offCoefficient = 0.0;
    Settings settings;
    std::array<Channel, 2> channels {};
    std::array<dyn::SidechainFilter, 2> filters {};
};

/** Stage 2, Peak: a fast feed-forward compressor for peaks.

    Peak detector, soft knee (3 dB by default), attack 0.1..50 ms and release 20..1000 ms
    on the gain. Adapt release: a transient detector (a fast envelope more
    than 6 dB over a slow one) shortens the release to 0.35x right after a
    transient, and lengthens it to 1.4x on sustained material, so the stage
    catches peaks without pumping what follows them. */
class PeakStage
{
public:
    struct Settings
    {
        bool on = true;
        double thresholdDb = -8.0, ratio = 4.0, attackMs = 3.0, releaseMs = 150.0;
        bool adaptive = false;
        double sidechainHz = 20.0;
        double kneeDb = 3.0;
        double maxReductionDb = dyn::maxOff;   // Max GR; maxOff = no limit
        double channel1OffsetDb = 0.0;         // see LevelStage::Settings
    };

    static constexpr double defaultKneeDb = 3.0;
    static constexpr double transientOverDb = 6.0, transientHold = 0.12;
    static constexpr double adaptShort = 0.35, adaptLong = 1.4;

    void prepare (double sampleRate) noexcept
    {
        rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        for (auto& f : filters)
            f.prepare (rate);
        fastAttack = dyn::coefficient (0.001, rate);
        fastRelease = dyn::coefficient (0.03, rate);
        slowCoefficient = dyn::coefficient (0.25, rate);
        holdCoefficient = dyn::coefficient (transientHold, rate);
        setSettings (settings);
        reset();
    }

    void reset() noexcept
    {
        channels = {};
        for (auto& f : filters)
            f.reset();
    }

    void setSettings (const Settings& s) noexcept
    {
        settings = s;
        for (auto& f : filters)
            f.setFrequency (s.sidechainHz);
        attackCoefficient = dyn::coefficient (std::max (0.00005, s.attackMs * 0.001), rate);
    }

    std::array<double, 2> process (double x0, double x1) noexcept
    {
        const double in[2] { x0, x1 };
        std::array<double, 2> gain {};
        for (size_t ch = 0; ch < 2; ++ch)
        {
            auto& c = channels[ch];
            const auto level = dyn::toDb (std::abs (filters[ch].process (in[ch])));

            // Transient detector for Adapt.
            c.fast = level + (level > c.fast ? fastAttack : fastRelease) * (c.fast - level);
            c.slow = level + slowCoefficient * (c.slow - level);
            c.transient = std::max (c.transient * holdCoefficient, c.fast - c.slow > transientOverDb ? 1.0 : 0.0);

            const auto threshold = settings.thresholdDb + (ch == 1 ? settings.channel1OffsetDb : 0.0);
            const auto target = settings.on ? dyn::limitReduction (dyn::reduction (level, threshold, settings.ratio, settings.kneeDb),
                                                                   settings.maxReductionDb)
                                            : 0.0;
            auto release = settings.releaseMs * 0.001;
            if (settings.adaptive)
                release *= adaptLong - (adaptLong - adaptShort) * c.transient;
            const auto k = target > c.reduction ? attackCoefficient : dyn::coefficient (release, rate);
            c.reduction = target + k * (c.reduction - target);
            gain[ch] = -c.reduction;
        }
        return gain;
    }

    double reductionDb (int ch) const noexcept { return channels[(size_t) (ch & 1)].reduction; }

private:
    struct Channel { double fast = -120.0, slow = -120.0, transient = 0.0, reduction = 0.0; };

    double rate = 48000.0, attackCoefficient = 0.0, fastAttack = 0.0, fastRelease = 0.0;
    double slowCoefficient = 0.0, holdCoefficient = 0.0;
    Settings settings;
    std::array<Channel, 2> channels {};
    std::array<dyn::SidechainFilter, 2> filters {};
};

} // namespace dmq::dsp
