#include "dsp/Dynamics.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace dmq::dsp;

namespace
{
    constexpr double fs = 48000.0;

    /** Runs a stage on a sine of `amp` (both channels) for `seconds`, returns the last gain (dB). */
    template <typename Stage>
    double settle (Stage& st, double amp, double seconds, double freq = 1000.0)
    {
        std::array<double, 2> g {};
        const int n = (int) (seconds * fs);
        for (int i = 0; i < n; ++i)
        {
            const auto x = amp * std::sin (2.0 * std::numbers::pi * freq * i / fs);
            g = st.process (x, x);
        }
        return g[0];
    }
}

TEST (GainComputer, MatchesTheRatioAboveTheKnee)
{
    EXPECT_DOUBLE_EQ (dyn::reduction (-30.0, -20.0, 4.0, 0.0), 0.0);
    EXPECT_NEAR (dyn::reduction (-8.0, -20.0, 4.0, 0.0), 9.0, 1e-12);       // 12 over at 4:1
    EXPECT_NEAR (dyn::reduction (-8.0, -20.0, 4.0, 6.0), 9.0, 1e-12);       // above the knee: the same
    EXPECT_GT (dyn::reduction (-20.0, -20.0, 4.0, 6.0), 0.0);               // inside the knee: some
    EXPECT_DOUBLE_EQ (dyn::reduction (-23.1, -20.0, 4.0, 6.0), 0.0);        // below it: none
}

TEST (GainComputer, LiftIsCappedByRange)
{
    EXPECT_DOUBLE_EQ (dyn::lift (-20.0, -30.0, 2.0, 6.0), 0.0);
    EXPECT_NEAR (dyn::lift (-36.0, -30.0, 2.0, 6.0), 3.0, 1e-12);          // 6 under at 1:2
    EXPECT_NEAR (dyn::lift (-60.0, -30.0, 3.0, 6.0), 6.0, 1e-12);          // capped
    EXPECT_DOUBLE_EQ (dyn::lift (-60.0, -30.0, 1.0, 6.0), 0.0);            // 1:1 is off
}

TEST (LevelStage, SettlesToTheStaticCurve)
{
    LevelStage st;
    st.prepare (fs);
    LevelStage::Settings s;
    s.thresholdDb = -20.0;
    s.ratio = 3.0;
    st.setSettings (s);
    // A 0 dBFS-peak sine reads 0 dB: 20 over at 3:1 = 13.3 dB down.
    EXPECT_NEAR (settle (st, 1.0, 4.0), -40.0 / 3.0, 0.4);
}

TEST (LevelStage, ProgramReleaseIsFastAfterAShortPeakAndSlowAfterALongOne)
{
    auto recoveryAfter = [] (double burstSeconds)
    {
        LevelStage st;
        st.prepare (fs);
        LevelStage::Settings s;
        s.thresholdDb = -20.0;
        s.ratio = 4.0;
        st.setSettings (s);
        settle (st, 1.0, burstSeconds);
        return settle (st, 0.01, 0.3);   // gain 300 ms after the burst ends
    };
    const auto afterShort = recoveryAfter (0.05), afterLong = recoveryAfter (4.0);
    EXPECT_GT (afterShort, -4.0);        // mostly recovered (from 15 dB)
    EXPECT_LT (afterLong, afterShort - 3.0);
}

TEST (LevelStage, UpwardLiftsQuietMaterialWithinRange)
{
    LevelStage st;
    st.prepare (fs);
    LevelStage::Settings s;
    s.thresholdDb = -10.0;
    s.belowDb = -30.0;
    s.upRatio = 2.0;
    s.rangeDb = 6.0;
    s.floorDb = -70.0;
    st.setSettings (s);
    EXPECT_NEAR (settle (st, std::pow (10.0, -36.0 / 20.0), 3.0), 3.0, 0.3);   // 6 under at 1:2
    EXPECT_NEAR (settle (st, std::pow (10.0, -60.0 / 20.0), 3.0), 6.0, 0.3);   // capped at Range
    EXPECT_NEAR (settle (st, std::pow (10.0, -20.0 / 20.0), 1.0), 0.0, 0.2);   // between: neither
}

TEST (LevelStage, LiftHoldsUnderTheFloor)
{
    LevelStage st;
    st.prepare (fs);
    LevelStage::Settings s;
    s.thresholdDb = -10.0;
    s.belowDb = -30.0;
    s.upRatio = 3.0;
    s.rangeDb = 12.0;
    s.floorDb = -45.0;
    st.setSettings (s);
    const auto lifted = settle (st, std::pow (10.0, -40.0 / 20.0), 3.0);    // 10 under at 1:3: +6.7
    EXPECT_NEAR (lifted, 20.0 / 3.0, 0.4);
    const auto held = settle (st, 0.0, 2.0);                                // silence: below the floor
    EXPECT_NEAR (held, lifted, 0.5);
    EXPECT_TRUE (st.holding());
}

TEST (LevelStage, OffDoesNothing)
{
    LevelStage st;
    st.prepare (fs);
    LevelStage::Settings s;
    s.on = false;
    s.upRatio = 3.0;
    st.setSettings (s);
    EXPECT_NEAR (settle (st, 1.0, 1.0), 0.0, 1e-9);
    EXPECT_NEAR (settle (st, 0.001, 1.0), 0.0, 1e-6);
}

TEST (LevelStage, SidechainHighPassIgnoresTheLows)
{
    auto reductionAt = [] (double hpf)
    {
        LevelStage st;
        st.prepare (fs);
        LevelStage::Settings s;
        s.thresholdDb = -20.0;
        s.ratio = 4.0;
        s.sidechainHz = hpf;
        st.setSettings (s);
        return settle (st, 0.5, 3.0, 40.0);
    };
    EXPECT_LT (reductionAt (20.0), -8.0);
    EXPECT_GT (reductionAt (300.0), reductionAt (20.0) + 6.0);
}

TEST (PeakStage, AttackTimeShapesTheOnset)
{
    auto gainAfter = [] (double attackMs)
    {
        PeakStage st;
        st.prepare (fs);
        PeakStage::Settings s;
        s.thresholdDb = -20.0;
        s.ratio = 10.0;
        s.attackMs = attackMs;
        st.setSettings (s);
        return settle (st, 1.0, 0.002);   // 2 ms into a loud burst
    };
    EXPECT_LT (gainAfter (0.1), gainAfter (20.0) - 6.0);
}

TEST (PeakStage, AdaptRecoversFasterAfterATransient)
{
    auto recovery = [] (bool adapt)
    {
        PeakStage st;
        st.prepare (fs);
        PeakStage::Settings s;
        s.thresholdDb = -20.0;
        s.ratio = 10.0;
        s.attackMs = 0.5;
        s.releaseMs = 300.0;
        s.adaptive = adapt;
        st.setSettings (s);
        settle (st, 0.05, 1.0);    // quiet bed
        settle (st, 1.0, 0.01);    // a 10 ms hit
        return settle (st, 0.05, 0.1);
    };
    EXPECT_GT (recovery (true), recovery (false) + 2.0);
}

TEST (Link, FollowsTheLargerReduction)
{
    std::array<double, 2> g { -6.0, 0.0 };
    dyn::link (g, 1.0);
    EXPECT_DOUBLE_EQ (g[0], -6.0);
    EXPECT_DOUBLE_EQ (g[1], -6.0);
    std::array<double, 2> h { -6.0, 0.0 };
    dyn::link (h, 0.0);
    EXPECT_DOUBLE_EQ (h[1], 0.0);
}

TEST (LevelStage, FeedbackSettlesToTheSameRatio)
{
    for (double ratio : { 2.0, 4.0, 6.0 })
    {
        LevelStage st;
        st.prepare (fs);
        LevelStage::Settings s;
        s.thresholdDb = -20.0;
        s.ratio = ratio;
        s.feedback = true;
        st.setSettings (s);
        // 0 dBFS in, 20 over: the output sits 20 / ratio over, so the reduction is 20 (1 - 1 / ratio).
        EXPECT_NEAR (settle (st, 1.0, 5.0), -20.0 * (1.0 - 1.0 / ratio), 0.5) << "ratio " << ratio;
    }
}

TEST (LevelStage, FeedbackStaysStableOnAStep)
{
    LevelStage st;
    st.prepare (fs);
    LevelStage::Settings s;
    s.thresholdDb = -30.0;
    s.ratio = 6.0;
    s.feedback = true;
    s.release = LevelStage::Release::fast;
    st.setSettings (s);
    double lowest = 0.0;
    for (int i = 0; i < (int) fs; ++i)
    {
        const auto x = std::sin (2.0 * std::numbers::pi * 1000.0 * i / fs);
        lowest = std::min (lowest, st.process (x, x)[0]);
    }
    // Settles at 25 dB; the onset may overshoot a little, never run away.
    EXPECT_GT (lowest, -25.0 * 1.25);
}

TEST (LevelStage, TwoStageLetsGoOfAHitWhileHoldingTheAverage)
{
    auto run = [] (bool twoStage)
    {
        LevelStage st;
        st.prepare (fs);
        LevelStage::Settings s;
        s.thresholdDb = -30.0;
        s.ratio = 3.0;
        s.twoStage = twoStage;
        st.setSettings (s);
        settle (st, 0.1, 6.0);                          // a steady bed, 10 dB over
        const auto bed = settle (st, 0.1, 0.01);
        settle (st, 0.8, 0.05);                         // a 50 ms hit, 18 dB louder
        const auto after = settle (st, 0.1, 0.25);      // 250 ms later
        return std::pair { bed, after };
    };
    const auto [bed2, after2] = run (true);
    const auto [bed1, after1] = run (false);
    EXPECT_NEAR (bed2, bed1, 0.3);                      // same static curve
    EXPECT_NEAR (after2, bed2, 2.5);                    // two-stage: nearly back at the bed's gain
    EXPECT_GT (after2, after1 + 1.0);                   // and well ahead of the single release
    EXPECT_LT (after1, bed1 - 2.0);                     // single slow release: still ducked
}

TEST (GainComputer, MaxGrCapsSmoothly)
{
    EXPECT_DOUBLE_EQ (dyn::limitReduction (30.0, dyn::maxOff), 30.0);     // off
    EXPECT_DOUBLE_EQ (dyn::limitReduction (1.5, 3.0), 1.5);               // below the corner: untouched
    EXPECT_DOUBLE_EQ (dyn::limitReduction (10.0, 3.0), 3.0);              // above it: the ceiling
    double last = 0.0;
    for (double r = 0.0; r < 6.0; r += 0.01)                              // continuous and never falls
    {
        const auto y = dyn::limitReduction (r, 3.0);
        EXPECT_GE (y, last - 1e-12);
        EXPECT_LT (y - last, 0.0101);
        last = y;
    }
}

TEST (LevelStage, MaxGrHoldsTheReductionDown)
{
    for (bool feedback : { false, true })
    {
        LevelStage st;
        st.prepare (fs);
        LevelStage::Settings s;
        s.thresholdDb = -30.0;
        s.ratio = 6.0;
        s.maxReductionDb = 3.0;
        s.feedback = feedback;
        s.twoStage = feedback;
        st.setSettings (s);
        EXPECT_NEAR (settle (st, 1.0, 4.0), -3.0, 0.05) << feedback;
    }
}

TEST (PeakStage, MaxGrHoldsTheReductionDown)
{
    PeakStage st;
    st.prepare (fs);
    PeakStage::Settings s;
    s.thresholdDb = -30.0;
    s.ratio = 20.0;
    s.maxReductionDb = 4.0;
    st.setSettings (s);
    settle (st, 1.0, 1.0);
    EXPECT_LE (st.reductionDb (0), 4.0 + 1e-9);
    EXPECT_GT (st.reductionDb (0), 3.5);
}

TEST (PeakStage, KneeSoftensTheThreshold)
{
    auto atThreshold = [] (double knee)
    {
        PeakStage st;
        st.prepare (fs);
        PeakStage::Settings s;
        s.thresholdDb = -6.0;   // a 0.5 peak sine sits right on it
        s.ratio = 4.0;
        s.kneeDb = knee;
        st.setSettings (s);
        settle (st, 0.5, 0.5);
        return st.reductionDb (0);
    };
    EXPECT_LT (atThreshold (0.0), 0.05);   // hard knee: nothing yet at the threshold
    EXPECT_GT (atThreshold (12.0), 0.8);   // 12 dB knee: already working
}

TEST (LevelStage, KneeSoftensTheThreshold)
{
    auto atThreshold = [] (double knee)
    {
        LevelStage st;
        st.prepare (fs);
        LevelStage::Settings s;
        s.thresholdDb = -6.0;
        s.ratio = 4.0;
        s.kneeDb = knee;
        st.setSettings (s);
        return -settle (st, 0.5, 3.0);
    };
    EXPECT_LT (atThreshold (0.0), 0.15);
    EXPECT_GT (atThreshold (18.0), 1.5);
}

TEST (PeakStage, ChannelOffsetMovesOnlyTheSecondThreshold)
{
    PeakStage st;
    st.prepare (fs);
    PeakStage::Settings s;
    s.thresholdDb = -20.0;
    s.ratio = 4.0;
    s.channel1OffsetDb = 12.0;
    st.setSettings (s);
    settle (st, 0.5, 1.0);   // -6 dB: 14 over on channel 0, 2 over on channel 1
    // Static curve: 10.5 and 1.5 dB; the peak detector rides the waveform, so a little less.
    EXPECT_NEAR (st.reductionDb (0), 10.2, 0.4);
    EXPECT_NEAR (st.reductionDb (1), 1.3, 0.4);
}

TEST (LevelStage, SidechainHighPassRetunesWhenTheRateChanges)
{
    // Changing oversampling re-prepares the stage at a new rate with the same
    // HPF setting; the filter must stay at 90 Hz, not slide up with the rate.
    auto reductionAt = [] (double rate, bool preparedAt48kFirst)
    {
        LevelStage st;
        LevelStage::Settings s;
        s.thresholdDb = -20.0;
        s.ratio = 3.0;
        s.sidechainHz = 90.0;
        if (preparedAt48kFirst)
        {
            st.prepare (48000.0);
            st.setSettings (s);
        }
        st.prepare (rate);
        st.setSettings (s);
        double g = 0.0;
        const int n = (int) (3.0 * rate);
        for (int i = 0; i < n; ++i)
        {
            const auto x = 0.5 * std::sin (2.0 * std::numbers::pi * 110.0 * i / rate);
            g = st.process (x, x)[0];
        }
        return g;
    };
    const auto at48 = reductionAt (48000.0, false);
    EXPECT_LT (at48, -2.0);   // a 110 Hz tone still drives it through a 90 Hz HPF
    for (double rate : { 96000.0, 192000.0 })
    {
        EXPECT_NEAR (reductionAt (rate, true), at48, 0.3) << rate;
        EXPECT_NEAR (reductionAt (rate, false), at48, 0.3) << rate;
    }
}
