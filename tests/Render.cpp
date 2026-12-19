// Offline render and measurement tool (not run by ctest).
//   dmq_render in.raw [out.raw] [id=value ...]
// in.raw / out.raw: 48 kHz stereo interleaved 32-bit float. Prints level,
// crest factor, the spread of short-term loudness and each stage's
// gain reduction, so two settings (or the two engines) can be compared in
// numbers before anyone listens.
#include "PluginProcessor.h"

#include <chrono>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    struct Stats { double peak = 0, rms = 0, crest = 0, spread = 0, fast = 0; };

    /** spread: 10th..95th percentile of 3 s RMS windows (how much the level
        moves over the song). fast: mean of (50 ms peak - 400 ms RMS), how far
        transients stand over the body (punch). */
    Stats measure (const std::vector<float>& x)
    {
        Stats s;
        const size_t frames = x.size() / 2;
        double sum = 0;
        for (auto v : x) { s.peak = std::max (s.peak, (double) std::abs (v)); sum += (double) v * v; }
        s.rms = 10.0 * std::log10 (sum / (double) x.size() + 1e-20);
        s.peak = 20.0 * std::log10 (s.peak + 1e-10);
        s.crest = s.peak - s.rms;

        std::vector<double> windows;
        const size_t win = 3 * 48000, hop = 48000;
        for (size_t start = 0; start + win <= frames; start += hop)
        {
            double a = 0;
            for (size_t i = start * 2; i < (start + win) * 2; ++i) a += (double) x[i] * x[i];
            const auto db = 10.0 * std::log10 (a / (double) (win * 2) + 1e-20);
            if (db > -60.0) windows.push_back (db);
        }
        if (windows.size() > 4)
        {
            std::sort (windows.begin(), windows.end());
            s.spread = windows[(size_t) (0.95 * (double) (windows.size() - 1))] - windows[(size_t) (0.10 * (double) (windows.size() - 1))];
        }

        const size_t body = 19200, hit = 2400;
        double acc = 0; int count = 0;
        for (size_t start = 0; start + body <= frames; start += body)
        {
            double a = 0, pk = 0;
            for (size_t i = start * 2; i < (start + body) * 2; ++i) a += (double) x[i] * x[i];
            for (size_t h = start; h + hit <= start + body; h += hit)
            {
                double p = 0;
                for (size_t i = h * 2; i < (h + hit) * 2; ++i) p = std::max (p, (double) std::abs (x[i]));
                pk = std::max (pk, p);
            }
            const auto db = 10.0 * std::log10 (a / (double) (body * 2) + 1e-20);
            if (db > -50.0) { acc += 20.0 * std::log10 (pk + 1e-10) - db; ++count; }
        }
        s.fast = count > 0 ? acc / count : 0.0;
        return s;
    }
}

int main (int argc, char** argv)
{
    if (argc < 2) { std::puts ("usage: dmq_render in.raw [out.raw] [id=value ...]"); return 1; }
    juce::ScopedJuceInitialiser_GUI init;
    dmq::DynamiqProcessor p;
    std::string outPath;
    for (int a = 2; a < argc; ++a)
    {
        const std::string arg (argv[a]);
        const auto eq = arg.find ('=');
        if (eq == std::string::npos) { outPath = arg; continue; }
        auto* param = p.apvts.getParameter (arg.substr (0, eq));
        if (param == nullptr) { std::printf ("unknown parameter %s\n", arg.c_str()); return 1; }
        param->setValueNotifyingHost (param->convertTo0to1 (std::stof (arg.substr (eq + 1))));
    }

    std::vector<float> in;
    if (auto* f = std::fopen (argv[1], "rb"))
    {
        std::fseek (f, 0, SEEK_END);
        in.resize ((size_t) std::ftell (f) / sizeof (float));
        std::fseek (f, 0, SEEK_SET);
        if (std::fread (in.data(), sizeof (float), in.size(), f) != in.size()) return 1;
        std::fclose (f);
    }
    else { std::puts ("cannot open input"); return 1; }

    const int block = 512;
    p.prepareToPlay (48000.0, block);
    const auto frames = (int) (in.size() / 2);
    std::vector<float> out (in.size(), 0.0f);
    juce::AudioBuffer<float> buffer (2, block);
    juce::MidiBuffer midi;
    const auto latency = p.getLatencySamples();
    double levelSum = 0, peakSum = 0, liftSum = 0, levelMax = 0, peakMax = 0, liftMax = 0;
    int blocks = 0;
    double processSeconds = 0.0;
    for (int start = 0; start < frames + latency; start += block)
    {
        for (int i = 0; i < block; ++i)
            for (int ch = 0; ch < 2; ++ch)
                buffer.setSample (ch, i, start + i < frames ? in[(size_t) (2 * (start + i) + ch)] : 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        p.processBlock (buffer, midi);
        processSeconds += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        for (int i = 0; i < block; ++i)
        {
            const auto t = start + i - latency;
            if (t >= 0 && t < frames)
                for (int ch = 0; ch < 2; ++ch)
                    out[(size_t) (2 * t + ch)] = buffer.getSample (ch, i);
        }
        const auto m = p.takeMeters();
        levelSum += m.levelDb; peakSum += m.peakDb; liftSum += m.liftDb; ++blocks;
        levelMax = std::max (levelMax, (double) m.levelDb);
        peakMax = std::max (peakMax, (double) m.peakDb);
        liftMax = std::max (liftMax, (double) m.liftDb);
    }

    const auto a = measure (in), b = measure (out);
    std::printf ("cpu       %.2f %% of one core in real time; latency %d samples (%.2f ms at 48 kHz)\n",
                 100.0 * processSeconds / ((frames + latency) / 48000.0), latency, latency / 48.0);
    std::printf ("          peak dBFS   RMS dB   crest dB   level spread dB   punch dB\n");
    std::printf ("input     %8.2f %8.2f %9.2f %15.2f %10.2f\n", a.peak, a.rms, a.crest, a.spread, a.fast);
    std::printf ("output    %8.2f %8.2f %9.2f %15.2f %10.2f\n", b.peak, b.rms, b.crest, b.spread, b.fast);
    std::printf ("Level GR  mean %.2f  max %.2f dB\nPeak GR   mean %.2f  max %.2f dB\nLift      mean %.2f  max %.2f dB\n",
                 levelSum / blocks, levelMax, peakSum / blocks, peakMax, liftSum / blocks, liftMax);

    if (! outPath.empty())
        if (auto* f = std::fopen (outPath.c_str(), "wb"))
        {
            std::fwrite (out.data(), sizeof (float), out.size(), f);
            std::fclose (f);
        }
    return 0;
}
