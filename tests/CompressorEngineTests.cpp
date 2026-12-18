#include "dsp/CompressorEngine.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

using namespace dmq::dsp;

namespace
{
    constexpr double fs = 48000.0;

    CompressorEngine::Settings neutral()
    {
        CompressorEngine::Settings s;
        s.level.on = false;
        s.peak.on = false;
        s.autoMakeup = false;
        return s;
    }

    /** Runs a sine (Mid amp, Side amp) for `seconds`; returns output Mid and Side RMS over the last half, in dB re input. */
    std::pair<double, double> run (CompressorEngine& e, double midAmp, double sideAmp, double seconds, double freq = 1000.0)
    {
        const int n = (int) (seconds * fs);
        std::vector<float> m ((size_t) n), s ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            const auto x = std::sin (2.0 * std::numbers::pi * freq * i / fs);
            m[(size_t) i] = (float) (midAmp * x);
            s[(size_t) i] = (float) (sideAmp * x);
        }
        auto in = m, inS = s;
        for (int i = 0; i < n; i += 256)
            e.process (m.data() + i, s.data() + i, std::min (256, n - i));
        double a = 0, b = 0, c = 0, d = 0;
        for (int i = n / 2; i < n; ++i)
        {
            a += m[(size_t) i] * m[(size_t) i]; b += in[(size_t) i] * in[(size_t) i];
            c += s[(size_t) i] * s[(size_t) i]; d += inS[(size_t) i] * inS[(size_t) i];
        }
        return { 10.0 * std::log10 ((a + 1e-20) / (b + 1e-20)), 10.0 * std::log10 ((c + 1e-20) / (d + 1e-20)) };
    }
}

TEST (CompressorEngine, NeutralIsADelayOnly)
{
    for (int factor : { 1, 2, 4 })
    {
        CompressorEngine e;
        e.prepare (fs * factor, factor);
        e.setSettings (neutral());
        e.snap();
        const int lat = CompressorEngine::latency (factor) * factor;
        std::vector<float> m (4096, 0.0f), s (4096, 0.0f);
        m[100] = 0.5f;
        s[200] = 0.25f;
        e.process (m.data(), s.data(), 4096);
        for (int i = 0; i < 4096; ++i)
        {
            EXPECT_NEAR (m[(size_t) i], i == 100 + lat ? 0.5f : 0.0f, 1e-6) << "factor " << factor << " at " << i;
            EXPECT_NEAR (s[(size_t) i], i == 200 + lat ? 0.25f : 0.0f, 1e-6) << "factor " << factor << " at " << i;
        }
    }
}

TEST (CompressorEngine, BothStagesAddUp)
{
    CompressorEngine e;
    e.prepare (fs, 1);
    auto s = neutral();
    s.level.on = true;
    s.level.thresholdDb = -20.0;
    s.level.ratio = 2.0;
    e.setSettings (s);
    const auto levelOnly = run (e, 0.5, 0.0, 3.0).first;
    EXPECT_LT (levelOnly, -4.0);

    s.peak.on = true;
    s.peak.thresholdDb = -20.0;
    s.peak.ratio = 4.0;
    CompressorEngine e2;
    e2.prepare (fs, 1);
    e2.setSettings (s);
    EXPECT_LT (run (e2, 0.5, 0.0, 3.0).first, levelOnly - 1.0);
}

TEST (CompressorEngine, MidSideCompressesTheChannelsApart)
{
    auto s = neutral();
    s.peak.on = true;
    s.peak.thresholdDb = -30.0;
    s.peak.ratio = 10.0;
    s.link = 0.0;
    s.processing = CompressorEngine::Processing::midSide;
    CompressorEngine e;
    e.prepare (fs, 1);
    e.setSettings (s);
    const auto [mid, side] = run (e, 0.5, 0.01, 2.0);   // loud Mid, quiet Side
    EXPECT_LT (mid, -10.0);
    EXPECT_NEAR (side, 0.0, 0.5);
}

TEST (CompressorEngine, AutoMakeupRestoresTheReduction)
{
    auto s = neutral();
    s.level.on = true;
    s.level.thresholdDb = -20.0;
    s.level.ratio = 3.0;
    s.autoMakeup = true;
    CompressorEngine e;
    e.prepare (fs, 1);
    e.setSettings (s);
    EXPECT_NEAR (run (e, 0.5, 0.0, 20.0).first, 0.0, 1.0);
}

TEST (CompressorEngine, CleanToneAddsNothingAndColourAddsHarmonics)
{
    auto thd = [] (CompressorEngine::Tone tone)
    {
        auto s = neutral();
        s.tone1.tone = tone;
        s.tone1.driveDb = 18.0;
        CompressorEngine e;
        e.prepare (fs, 1);
        e.setSettings (s);
        e.snap();
        const int n = 48000;
        std::vector<float> m ((size_t) n), sd ((size_t) n, 0.0f);
        const double f = 750.0;   // 64 cycles per 4096
        for (int i = 0; i < n; ++i)
            m[(size_t) i] = (float) (0.5 * std::sin (2.0 * std::numbers::pi * f * i / fs));
        e.process (m.data(), sd.data(), n);
        // Energy outside the fundamental over the last 4096 samples (DFT bins).
        const int N = 4096, start = n - N;
        double fund = 0, rest = 0;
        for (int h = 1; h <= 9; ++h)
        {
            double re = 0, im = 0;
            for (int i = 0; i < N; ++i)
            {
                re += m[(size_t) (start + i)] * std::cos (2.0 * std::numbers::pi * 64 * h * i / N);
                im += m[(size_t) (start + i)] * std::sin (2.0 * std::numbers::pi * 64 * h * i / N);
            }
            (h == 1 ? fund : rest) += re * re + im * im;
        }
        return 10.0 * std::log10 ((rest + 1e-30) / fund);
    };
    EXPECT_LT (thd (CompressorEngine::Tone::clean), -100.0);
    EXPECT_GT (thd (CompressorEngine::Tone::tube), -60.0);
    EXPECT_GT (thd (CompressorEngine::Tone::clip), -60.0);
}

TEST (CompressorEngine, MetersReportEachStage)
{
    auto s = neutral();
    s.level.on = true;
    s.level.thresholdDb = -20.0;
    s.peak.on = true;
    s.peak.thresholdDb = -12.0;
    CompressorEngine e;
    e.prepare (fs, 1);
    e.setSettings (s);
    run (e, 0.8, 0.0, 2.0);
    const auto m = e.takeMeters();
    EXPECT_GT (m.level, 1.0);
    EXPECT_GT (m.peak, 0.1);
    EXPECT_DOUBLE_EQ (e.takeMeters().level, 0.0);
}

namespace
{
    /** Harmonic energy re the fundamental (dB) of a 750 Hz sine through the engine. */
    double distortionOf (const CompressorEngine::Settings& s, double amp)
    {
        CompressorEngine e;
        e.prepare (fs, 1);
        e.setSettings (s);
        e.snap();
        const int n = 4 * 48000;
        std::vector<float> m ((size_t) n), sd ((size_t) n, 0.0f);
        for (int i = 0; i < n; ++i)
            m[(size_t) i] = (float) (amp * std::sin (2.0 * std::numbers::pi * 750.0 * i / fs));
        for (int i = 0; i < n; i += 256)
            e.process (m.data() + i, sd.data() + i, 256);
        const int N = 4096, start = n - N;
        double fund = 0, rest = 0;
        for (int h = 1; h <= 9; ++h)
        {
            double re = 0, im = 0;
            for (int i = 0; i < N; ++i)
            {
                re += m[(size_t) (start + i)] * std::cos (2.0 * std::numbers::pi * 64 * h * i / N);
                im += m[(size_t) (start + i)] * std::sin (2.0 * std::numbers::pi * 64 * h * i / N);
            }
            (h == 1 ? fund : rest) += re * re + im * im;
        }
        return 10.0 * std::log10 ((rest + 1e-30) / fund);
    }
}

TEST (CompressorEngine, DynamicColourGrowsWithTheReduction)
{
    auto s = neutral();
    s.level.on = true;
    s.level.thresholdDb = -24.0;
    s.level.ratio = 3.0;
    s.tone1.tone = CompressorEngine::Tone::tube;
    s.tone1.driveDb = 12.0;

    // The v0.0.1 voicing: the tone sits after the compressor, so compressing takes colour away.
    const auto classic = distortionOf (s, 0.7);
    s.dynamic = true;
    const auto dynamic = distortionOf (s, 0.7);
    EXPECT_GT (dynamic, classic + 6.0);

    // Dynamic: a loud passage (more reduction) carries more colour than a quiet one.
    EXPECT_GT (dynamic, distortionOf (s, 0.05) + 6.0);
}

TEST (CompressorEngine, WeightAndAirAreShelvesInDynamicOnly)
{
    auto s = neutral();
    s.weight = 1.0;
    s.air = 1.0;
    {
        CompressorEngine e;
        e.prepare (fs, 1);
        e.setSettings (s);
        e.snap();
        EXPECT_NEAR (run (e, 0.1, 0.0, 1.0, 40.0).first, 0.0, 0.01);     // v0.0.1 voicing: off
    }
    s.dynamic = true;
    auto gainAt = [&s] (double freq)
    {
        CompressorEngine e;
        e.prepare (fs, 1);
        e.setSettings (s);
        e.snap();
        return run (e, 0.1, 0.0, 1.0, freq).first;
    };
    EXPECT_NEAR (gainAt (30.0), CompressorEngine::weightMaxDb, 0.5);
    EXPECT_NEAR (gainAt (1000.0), 0.0, 0.35);
    EXPECT_GT (gainAt (18000.0), CompressorEngine::airMaxDb - 1.0);
}

TEST (CompressorEngine, DynamicNeutralIsStillADelayOnly)
{
    auto s = neutral();
    s.dynamic = true;
    CompressorEngine e;
    e.prepare (fs, 1);
    e.setSettings (s);
    e.snap();
    std::vector<float> m (1024, 0.0f), sd (1024, 0.0f);
    m[100] = 0.5f;
    e.process (m.data(), sd.data(), 1024);
    const int lat = CompressorEngine::latency (1);
    for (int i = 0; i < 1024; ++i)
        EXPECT_NEAR (m[(size_t) i], i == 100 + lat ? 0.5f : 0.0f, 1e-6) << i;
}

TEST (CompressorEngine, DynamicMakeupBringsLoudPassagesBackToLevel)
{
    auto s = neutral();
    s.level.on = true;
    s.level.thresholdDb = -20.0;
    s.level.ratio = 3.0;
    s.autoMakeup = true;
    s.dynamic = true;
    CompressorEngine e;
    e.prepare (fs, 1);
    e.setSettings (s);
    EXPECT_NEAR (run (e, 0.5, 0.0, 12.0).first, 0.0, 1.0);    // the loud passage is back where it was
    EXPECT_GT (run (e, 0.02, 0.0, 2.0).first, 4.0);           // a quiet one after it comes up with the held makeup
}

TEST (CompressorEngine, SideThresholdAppliesInMidSideOnly)
{
    auto sideGain = [] (CompressorEngine::Processing proc, double sideOffset)
    {
        auto s = neutral();
        s.peak.on = true;
        s.peak.thresholdDb = -30.0;
        s.peak.ratio = 10.0;
        s.link = 0.0;
        s.processing = proc;
        s.peakSideOffsetDb = sideOffset;
        CompressorEngine e;
        e.prepare (fs, 1);
        e.setSettings (s);
        return run (e, 0.1, 0.1, 2.0);
    };
    using P = CompressorEngine::Processing;
    const auto [mid0, side0] = sideGain (P::midSide, 0.0);
    const auto [mid1, side1] = sideGain (P::midSide, 12.0);
    EXPECT_NEAR (mid1, mid0, 0.1);           // the Mid is unchanged
    EXPECT_GT (side1, side0 + 8.0);          // the Side is compressed 12 dB later
    const auto [l0, r0] = sideGain (P::stereo, 0.0);
    const auto [l1, r1] = sideGain (P::stereo, 12.0);
    EXPECT_NEAR (l1, l0, 0.01);              // Stereo ignores it
    EXPECT_NEAR (r1, r0, 0.01);
}
