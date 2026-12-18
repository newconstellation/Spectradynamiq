#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace dmq
{

/** Parameter IDs are permanent once a build is out: saved sessions and
    automation refer to them. Add new ones; never rename or reuse. They
    match the mockup (mockups/dynamiq-mockup.html). */
namespace ids
{
    inline constexpr auto inputGain = "in_gain";

    // Stage 1, Level
    inline constexpr auto levelOn        = "s1_on";
    inline constexpr auto levelThreshold = "s1_thr";
    inline constexpr auto levelRatio     = "s1_ratio";
    inline constexpr auto levelRelease   = "s1_rel";
    inline constexpr auto levelBelow     = "s1_below";   // upward threshold
    inline constexpr auto levelLift      = "s1_lift";    // upward amount, 0..100 % = 1:1..1:3
    inline constexpr auto levelRange     = "s1_range";   // most lift
    inline constexpr auto levelFloor     = "s1_floor";   // lift holds below this
    inline constexpr auto levelKnee      = "s1_knee";
    inline constexpr auto levelMaxGr     = "s1_max";     // most reduction; 24 = off
    inline constexpr auto levelSide      = "s1_side";    // Mid/Side: Side threshold vs Mid, dB
    inline constexpr auto tone1          = "s1_char";
    inline constexpr auto drive1         = "s1_drive";
    inline constexpr auto asym1          = "s1_asym";
    inline constexpr auto autoGain1      = "s1_ag";

    // Stage 2, Peak
    inline constexpr auto peakOn        = "s2_on";
    inline constexpr auto peakThreshold = "s2_thr";
    inline constexpr auto peakRatio     = "s2_ratio";
    inline constexpr auto peakAttack    = "s2_atk";
    inline constexpr auto peakRelease   = "s2_rel";
    inline constexpr auto peakAdapt     = "s2_adapt";
    inline constexpr auto peakKnee      = "s2_knee";
    inline constexpr auto peakMaxGr     = "s2_max";
    inline constexpr auto peakSide      = "s2_side";
    inline constexpr auto tone2         = "s2_char";
    inline constexpr auto drive2        = "s2_drive";
    inline constexpr auto asym2         = "s2_asym";
    inline constexpr auto autoGain2     = "s2_ag";

    // Sidechain and routing
    inline constexpr auto sidechainHpf    = "sc_hpf";
    inline constexpr auto sidechainListen = "sc_listen";
    inline constexpr auto link            = "link";
    inline constexpr auto processing      = "proc";
    inline constexpr auto order           = "order";

    // Output
    inline constexpr auto makeup       = "makeup";
    inline constexpr auto autoMakeup   = "auto_mu";
    inline constexpr auto mix          = "mix";
    inline constexpr auto outputGain   = "out_gain";
    inline constexpr auto oversampling = "os";
    inline constexpr auto weight       = "weight";   // low shelf, 0..100 %
    inline constexpr auto air          = "air";      // high shelf, 0..100 %
    inline constexpr auto bypass       = "bypass";
}

/** Upward amount 0..100 % to the upward ratio 1:1..1:3. */
inline double upwardRatio (double percent) { return 1.0 + 2.0 * juce::jlimit (0.0, 100.0, percent) / 100.0; }

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace dmq
