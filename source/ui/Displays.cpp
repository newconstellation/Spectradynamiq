#include "Displays.h"
#include "Theme.h"
#include "../dsp/AnalogSaturator.h"
#include "../dsp/CompressorEngine.h"
#include "../dsp/Dynamics.h"

namespace dmq::ui
{

namespace
{
    constexpr float meterFloorDb = -60.0f, grScaleDb = 20.0f;

    const juce::Colour outputLine { 0xffe9eef4 };
    const juce::Colour scopeLine { 0xfff0b17c };
    const juce::Colour scopeInk { 0xffffecd6 };
    const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

    float raw (juce::AudioProcessorValueTreeState& apvts, const char* id)
    {
        auto* v = apvts.getRawParameterValue (id);
        return v != nullptr ? v->load() : 0.0f;
    }
    bool isOn (juce::AudioProcessorValueTreeState& apvts, const char* id) { return raw (apvts, id) > 0.5f; }

    juce::String signedDb (float v, int decimals = 1)
    {
        const auto r = std::abs (v) < 0.05f ? 0.0f : v;
        return (r > 0.0f ? "+" : r < 0.0f ? minus : juce::String()) + juce::String (std::abs (r), decimals);
    }

    /** A line with a soft glow under it (canvas shadowBlur in the mockup). */
    void strokeGlow (juce::Graphics& g, const juce::Path& path, juce::Colour colour, float width, float glow)
    {
        g.setColour (colour.withMultipliedAlpha (0.18f));
        g.strokePath (path, juce::PathStrokeType (width + glow * 1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (colour.withMultipliedAlpha (0.3f));
        g.strokePath (path, juce::PathStrokeType (width + glow * 0.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void dashedLine (juce::Graphics& g, juce::Line<float> line, float width, float dash, float gap)
    {
        juce::Path p, d;
        p.startNewSubPath (line.getStart());
        p.lineTo (line.getEnd());
        const float dashes[] { dash, gap };
        juce::PathStrokeType (width).createDashedStroke (d, p, dashes, 2);
        g.fillPath (d);
    }

    void paintScreen (juce::Graphics& g, juce::Rectangle<float> r)
    {
        g.setColour (colours::screen);
        g.fillRoundedRectangle (r, 6.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.9f), 0.0f, r.getY(), juce::Colours::transparentBlack, 0.0f, r.getY() + 10.0f, false));
        g.fillRoundedRectangle (r.withHeight (10.0f), 6.0f);
        g.setColour (juce::Colours::black);
        g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
    }

    void screenTitle (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& text, juce::Justification just = juce::Justification::centredLeft)
    {
        g.setColour (colours::inkDim);
        g.setFont (fonts::legendBold (10.0f));
        drawSpaced (g, text.toUpperCase(), { r.getX() + 10.0f, r.getY() + 6.0f, r.getWidth() - 20.0f, 12.0f }, just, 0.16f);
    }

    /** The stage (0 Level, 1 Peak) that runs first. */
    int firstStage (juce::AudioProcessorValueTreeState& apvts) { return juce::roundToInt (raw (apvts, ids::order)) == 1 ? 1 : 0; }
}

// ---------------------------------------------------------------- LiveState

void LiveState::pull (DynamiqProcessor& p)
{
    meters = p.takeMeters();
    std::array<DynamiqProcessor::HistoryPoint, 256> fresh;
    int n = 0;
    while ((n = p.readHistory (fresh.data(), (int) fresh.size())) > 0)
    {
        const auto count = juce::jmin (n, historyLength);
        std::move (history.begin() + count, history.end(), history.begin());
        std::copy (fresh.begin() + (n - count), fresh.begin() + n, history.end() - count);
    }

    const auto in = juce::Decibels::gainToDecibels (meters.inPeak, -120.0f);
    detectorDb += (in - detectorDb) * (in > detectorDb ? 0.5f : 0.12f);
    auto follow = [] (float& v, float target) { v = target > v ? target : v + (target - v) * 0.25f; };
    follow (levelGr, meters.levelDb);
    follow (peakGr, meters.peakDb);
    follow (liftDb, meters.liftDb);
    for (size_t ch = 0; ch < 2; ++ch)
    {
        follow (levelCh[ch], meters.levelCh[ch]);
        follow (peakCh[ch], meters.peakCh[ch]);
    }
    makeupDb = meters.makeupDb;
    holding = meters.holding;
}

// ---------------------------------------------------------------- LevelMeter

LevelMeter::LevelMeter (juce::String c) : caption (std::move (c))
{
    setInterceptsMouseClicks (false, false);
}

void LevelMeter::update (float left, float right)
{
    const float in[] { left, right };
    for (size_t ch = 0; ch < 2; ++ch)
    {
        const auto db = juce::Decibels::gainToDecibels (in[ch], meterFloorDb);
        auto& l = level[ch];
        l += (db - l) * (db > l ? 0.7f : 0.12f);
        auto& p = peak[ch];
        if (l > p) { p = l; hold[ch] = 40; }
        else if (--hold[ch] < 0) p = juce::jmax (meterFloorDb, p - 0.6f);
    }
    repaint();
}

void LevelMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colours::screen);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);

    auto inner = r.reduced (4.0f).withTrimmedBottom (14.0f);
    const auto barW = (inner.getWidth() - 3.0f) / 2.0f;
    for (size_t ch = 0; ch < 2; ++ch)
    {
        const juce::Rectangle<float> bar { inner.getX() + (float) ch * (barW + 3.0f), inner.getY(), barW, inner.getHeight() };
        g.setColour (juce::Colour (0xff0f1114));
        g.fillRect (bar);
        const auto norm = [] (float db) { return juce::jlimit (0.0f, 1.0f, (db - meterFloorDb) / -meterFloorDb); };
        juce::ColourGradient grad (juce::Colour (0xff3a8f6a), 0, bar.getBottom(), colours::cut, 0, bar.getY(), false);
        grad.addColour (0.65, juce::Colour (0xff7fd08f));
        grad.addColour (0.85, colours::amber);
        g.setGradientFill (grad);
        const auto h = bar.getHeight() * norm (level[ch]);
        g.fillRect (bar.withTop (bar.getBottom() - h));
        g.setColour (outputLine);
        const auto py = bar.getBottom() - bar.getHeight() * norm (peak[ch]);
        g.fillRect (bar.getX(), juce::jmin (py, bar.getBottom() - 2.0f), bar.getWidth(), 2.0f);
    }
    g.setColour (colours::inkDim);
    g.setFont (fonts::legend (9.0f));
    drawSpaced (g, caption, r.removeFromBottom (15.0f), juce::Justification::centred, 0.14f);
}

// ---------------------------------------------------------------- HistoryDisplay

HistoryDisplay::HistoryDisplay (juce::AudioProcessorValueTreeState& s, const LiveState& l) : apvts (s), live (l)
{
    setTooltip ("Last 6 seconds: input (grey), output (white), gain reduction from the top (Level blue, Peak amber), upward lift in green");
}

void HistoryDisplay::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    paintScreen (g, b);
    screenTitle (g, b, "Gain reduction history");
    {
        const auto hpf = raw (apvts, ids::sidechainHpf);
        const bool listen = isOn (apvts, ids::sidechainListen);
        const auto tag = listen ? juce::String ("Listening to detector")
                                : hpf <= dsp::dyn::SidechainFilter::offHz ? juce::String ("Detector: full range")
                                                                          : "Detector HPF " + formatHz (hpf) + " Hz";
        if (listen)
        {
            g.setFont (fonts::legendBold (10.0f));
            const auto w = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), tag.toUpperCase()) * 1.16f + 12.0f;
            const juce::Rectangle<float> box { b.getRight() - 8.0f - w, b.getY() + 5.0f, w, 14.0f };
            g.setColour (colours::amber);
            g.fillRoundedRectangle (box, 2.0f);
            g.setColour (juce::Colour (0xff0b0d10));
            drawSpaced (g, tag.toUpperCase(), box, juce::Justification::centred, 0.16f);
        }
        else
            screenTitle (g, b, tag, juce::Justification::centredRight);
    }

    const auto W = b.getWidth(), H = b.getHeight();
    const auto top = 24.0f, gBot = top + (H - 56.0f) * 0.36f, lTop = gBot + 10.0f, bot = H - 32.0f;
    const auto plotW = W - 40.0f;
    auto yL = [&] (float db) { return lTop + (juce::jlimit (-48.0f, 0.0f, db) / -48.0f) * (bot - lTop); };
    auto yG = [&] (float gr) { return top + (juce::jlimit (-6.0f, 12.0f, gr) + 6.0f) / 18.0f * (gBot - top); };

    g.setFont (fonts::mono (10.0f));
    for (float gr : { -6.0f, 0.0f, 6.0f, 12.0f })
    {
        const auto y = std::round (yG (gr)) + 0.5f;
        g.setColour (colours::ink.withAlpha (std::abs (gr) < 0.01f ? 0.16f : 0.05f));
        g.fillRect (0.0f, y - 0.5f, W - 34.0f, 1.0f);
        g.setColour (gr < 0.0f ? colours::lift : colours::ink.withAlpha (0.35f));
        g.drawText (gr < 0.0f ? "+" + juce::String (-gr, 0) : gr > 0.0f ? minus + juce::String (gr, 0) : juce::String ("0"),
                    juce::Rectangle<float> (W - 40.0f, y - 6.0f, 34.0f, 12.0f), juce::Justification::centredRight, false);
    }
    g.setColour (colours::ink.withAlpha (0.08f));
    g.fillRect (0.0f, gBot + 4.0f, W, 1.0f);
    for (float d : { -12.0f, -24.0f, -36.0f, -48.0f })
    {
        const auto y = std::round (yL (d)) + 0.5f;
        g.setColour (colours::ink.withAlpha (0.06f));
        g.fillRect (0.0f, y - 0.5f, W - 34.0f, 1.0f);
        g.setColour (colours::ink.withAlpha (0.35f));
        g.drawText (minus + juce::String (-d, 0), juce::Rectangle<float> (W - 40.0f, y - 6.0f, 34.0f, 12.0f), juce::Justification::centredRight, false);
    }

    const auto& h = live.history;
    const auto n = (int) h.size();
    const auto dx = plotW / (float) (n - 1);
    auto X = [&] (int i) { return (float) i * dx; };

    // Input level (fill) and output (line), clipped to the lower part.
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (juce::Rectangle<float> (0.0f, lTop - 2.0f, plotW, H - lTop).toNearestInt());
        juce::Path fill;
        fill.startNewSubPath (X (0), bot + 30.0f);
        for (int i = 0; i < n; ++i)
            fill.lineTo (X (i), yL (h[(size_t) i].inDb));
        fill.lineTo (X (n - 1), bot + 30.0f);
        fill.closeSubPath();
        g.setGradientFill (juce::ColourGradient (colours::ink.withAlpha (0.32f), 0.0f, lTop, colours::ink.withAlpha (0.04f), 0.0f, H, false));
        g.fillPath (fill);

        // Thresholds, dashed, with their labels.
        g.setFont (fonts::mono (10.0f));
        for (int st = 0; st < 2; ++st)
        {
            if (! isOn (apvts, st == 0 ? ids::levelOn : ids::peakOn))
                continue;
            const auto thr = raw (apvts, st == 0 ? ids::levelThreshold : ids::peakThreshold);
            const auto y = std::round (yL (thr)) + 0.5f;
            const auto c = st == 0 ? colours::stage1 : colours::stage2;
            g.setColour (c.withAlpha (0.55f));
            dashedLine (g, { 0.0f, y, plotW, y }, 1.0f, 4.0f, 4.0f);
            const auto text = juce::String (st == 0 ? "LEVEL " : "PEAK ") + signedDb (thr);
            const auto tw = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), text);
            const auto tx = 8.0f + (float) st * 100.0f;
            g.setColour (juce::Colour (0xd907080a));
            g.fillRect (tx - 4.0f, y - 7.0f, tw + 8.0f, 14.0f);
            g.setColour (c);
            g.drawText (text, juce::Rectangle<float> (tx, y - 7.0f, tw + 2.0f, 14.0f), juce::Justification::centredLeft, false);
        }

        juce::Path out;
        for (int i = 0; i < n; ++i)
            i == 0 ? out.startNewSubPath (X (i), yL (h[(size_t) i].outDb)) : out.lineTo (X (i), yL (h[(size_t) i].outDb));
        g.setColour (outputLine);
        g.strokePath (out, juce::PathStrokeType (1.6f));
    }

    // Gain reduction from the zero line: the first stage, then the second under it.
    auto band = [&] (std::function<float (const DynamiqProcessor::HistoryPoint&)> a,
                     std::function<float (const DynamiqProcessor::HistoryPoint&)> bfn, juce::Colour c)
    {
        juce::Path edge, area;
        for (int i = 0; i < n; ++i)
        {
            const auto pt = juce::Point<float> (X (i), yG (bfn (h[(size_t) i])));
            i == 0 ? edge.startNewSubPath (pt) : edge.lineTo (pt);
        }
        area = edge;
        for (int i = n - 1; i >= 0; --i)
            area.lineTo (X (i), yG (a (h[(size_t) i])));
        area.closeSubPath();
        g.setColour (c.withAlpha (0.36f));
        g.fillPath (area);
        strokeGlow (g, edge, c, 2.0f, 3.0f);
    };
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (juce::Rectangle<float> (0.0f, top - 4.0f, plotW, gBot - top + 8.0f).toNearestInt());
        bool anyLift = false;
        for (const auto& p : h)
            anyLift = anyLift || p.liftDb > 0.05f;
        const auto zero = [] (const DynamiqProcessor::HistoryPoint&) { return 0.0f; };
        if (anyLift)
            band (zero, [] (const DynamiqProcessor::HistoryPoint& p) { return -p.liftDb; }, colours::lift);
        const bool peakFirst = firstStage (apvts) == 1;
        auto first = [peakFirst] (const DynamiqProcessor::HistoryPoint& p) { return peakFirst ? p.peakDb : p.levelDb; };
        auto both = [] (const DynamiqProcessor::HistoryPoint& p) { return p.levelDb + p.peakDb; };
        band (zero, first, peakFirst ? colours::stage2 : colours::stage1);
        band (first, both, peakFirst ? colours::stage1 : colours::stage2);
    }

    // Legend
    {
        const auto r = juce::Rectangle<float> (10.0f, H - 44.0f, 373.0f, 19.0f);
        g.setColour (juce::Colour (0xbf07080a));
        g.fillRoundedRectangle (r, 3.0f);
        struct Item { const char* text; juce::Colour c; float h; };
        const Item items[] { { "INPUT", colours::ink.withAlpha (0.45f), 6.0f }, { "OUTPUT", outputLine, 2.0f },
                             { "GR LEVEL", colours::stage1, 4.0f }, { "GR PEAK", colours::stage2, 4.0f }, { "LIFT", colours::lift, 4.0f } };
        auto x = r.getX() + 8.0f;
        g.setFont (fonts::legend (11.0f));
        for (const auto& it : items)
        {
            g.setColour (it.c);
            g.fillRect (x, r.getCentreY() - it.h * 0.5f, 16.0f, it.h);
            x += 22.0f;
            g.setColour (colours::inkDim);
            const auto w = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), it.text) * 1.1f + 2.0f;
            drawSpaced (g, it.text, { x, r.getY(), w + 4.0f, r.getHeight() }, juce::Justification::centredLeft, 0.1f);
            x += w + 14.0f;
        }
    }
}

// ---------------------------------------------------------------- CurveDisplay

CurveDisplay::CurveDisplay (juce::AudioProcessorValueTreeState& s, const LiveState& l) : apvts (s), live (l)
{
    setTooltip ("Static curve of both stages (input to output, before makeup); the dot rides the live level");
}

double CurveDisplay::staticOutput (juce::AudioProcessorValueTreeState& apvts, double v)
{
    using namespace dsp;
    if (isOn (apvts, ids::bypass))
        return v;
    auto levelStage = [&] (double x)
    {
        if (! isOn (apvts, ids::levelOn))
            return 0.0;
        auto r = dyn::limitReduction (dyn::reduction (x, raw (apvts, ids::levelThreshold), raw (apvts, ids::levelRatio), raw (apvts, ids::levelKnee)),
                                      raw (apvts, ids::levelMaxGr));
        const auto up = upwardRatio (raw (apvts, ids::levelLift));
        if (up > 1.0 && x > raw (apvts, ids::levelFloor))
            r -= dyn::lift (x, raw (apvts, ids::levelBelow), up, raw (apvts, ids::levelRange));
        return r;
    };
    auto peakStage = [&] (double x)
    {
        if (! isOn (apvts, ids::peakOn))
            return 0.0;
        return dyn::limitReduction (dyn::reduction (x, raw (apvts, ids::peakThreshold), raw (apvts, ids::peakRatio), raw (apvts, ids::peakKnee)),
                                    raw (apvts, ids::peakMaxGr));
    };
    if (firstStage (apvts) == 0)
    {
        const auto a = levelStage (v);
        return v - a - peakStage (v - a);
    }
    const auto b = peakStage (v);
    return v - b - levelStage (v - b);
}

void CurveDisplay::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    paintScreen (g, b);
    screenTitle (g, b, "Static curve");

    const auto pad = 22.0f, sz = juce::jmin (b.getWidth(), b.getHeight()) - pad - 14.0f;
    const auto ox = (b.getWidth() - sz) / 2.0f + 6.0f, oy = pad;
    auto px = [&] (double db) { return ox + (float) (db + 48.0) / 48.0f * sz; };
    auto py = [&] (double db) { return oy + sz - (float) (juce::jlimit (-48.0, 6.0, db) + 48.0) / 48.0f * sz; };

    g.setColour (colours::ink.withAlpha (0.08f));
    for (double d : { -36.0, -24.0, -12.0 })
    {
        g.fillRect (px (d), oy, 1.0f, sz);
        g.fillRect (ox, py (d), sz, 1.0f);
    }
    g.setColour (colours::ink.withAlpha (0.2f));
    g.drawRect (juce::Rectangle<float> (ox, oy, sz, sz).translated (0.5f, 0.5f), 1.0f);
    dashedLine (g, { px (-48), py (-48), px (0), py (0) }, 1.0f, 3.0f, 3.0f);

    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (juce::Rectangle<float> (ox, oy, sz + 1.0f, sz + 1.0f).toNearestInt());
        juce::Path curve;
        for (int i = 0; i <= 192; ++i)
        {
            const auto v = -48.0 + i * 0.25;
            const auto pt = juce::Point<float> (px (v), py (staticOutput (apvts, v)));
            i == 0 ? curve.startNewSubPath (pt) : curve.lineTo (pt);
        }
        g.setColour (outputLine);
        g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    const bool levelOn = isOn (apvts, ids::levelOn);
    if (levelOn && upwardRatio (raw (apvts, ids::levelLift)) > 1.0)
    {
        g.setColour (colours::lift);
        g.fillRect (px (raw (apvts, ids::levelBelow)) - 1.0f, oy + sz + 3.0f, 3.0f, 6.0f);
        g.setColour (colours::lift.withAlpha (0.5f));
        const auto fx = px (juce::jmax (-48.0f, raw (apvts, ids::levelFloor)));
        dashedLine (g, { fx, oy, fx, oy + sz }, 1.0f, 2.0f, 3.0f);
    }
    for (int st = 0; st < 2; ++st)
    {
        if (! isOn (apvts, st == 0 ? ids::levelOn : ids::peakOn))
            continue;
        g.setColour (st == 0 ? colours::stage1 : colours::stage2);
        g.fillRect (px (raw (apvts, st == 0 ? ids::levelThreshold : ids::peakThreshold)) - 1.0f, oy + sz + 3.0f, 3.0f, 6.0f);
    }

    if (! isOn (apvts, ids::bypass) && live.detectorDb > -60.0f)
    {
        const auto v = juce::jlimit (-48.0f, 0.0f, live.detectorDb);
        const auto o = v - live.levelGr - live.peakGr + live.liftDb;
        const auto c = juce::Point<float> (px (v), py (juce::jmax (-48.0f, o)));
        g.setColour (colours::mid.withAlpha (0.25f));
        g.fillEllipse (juce::Rectangle<float> (16.0f, 16.0f).withCentre (c));
        g.setColour (colours::mid);
        g.fillEllipse (juce::Rectangle<float> (8.0f, 8.0f).withCentre (c));
    }
    g.setColour (colours::ink.withAlpha (0.4f));
    g.setFont (fonts::mono (9.0f));
    g.drawText ("IN dB", juce::Rectangle<float> (ox, oy + sz + 10.0f, sz, 11.0f), juce::Justification::centredTop, false);
}

// ---------------------------------------------------------------- TotalGrMeter

TotalGrMeter::TotalGrMeter (const LiveState& l) : live (l)
{
    setTooltip ("Gain reduction: Level (blue) and Peak (amber); below, the net change including upward lift");
}

void TotalGrMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (colours::screen);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);

    const auto inner = juce::Rectangle<float> (r.getX() + 4.0f, r.getY() + 18.0f, r.getWidth() - 8.0f, r.getHeight() - 38.0f);
    const auto barW = (inner.getWidth() - 3.0f) / 2.0f;
    const float values[] { live.levelGr, live.peakGr };
    const juce::Colour tops[] { juce::Colour (0xffc9dcff), juce::Colour (0xffffe0a8) };
    const juce::Colour ends[] { colours::stage1, colours::stage2 };
    for (int i = 0; i < 2; ++i)
    {
        const juce::Rectangle<float> bar { inner.getX() + (float) i * (barW + 3.0f), inner.getY(), barW, inner.getHeight() };
        g.setColour (juce::Colour (0xff0f1114));
        g.fillRect (bar);
        const auto h = juce::jmin (1.0f, values[i] / grScaleDb) * bar.getHeight();
        g.setGradientFill (juce::ColourGradient (tops[i], 0.0f, bar.getY(), ends[i], 0.0f, bar.getY() + juce::jmax (1.0f, h), false));
        g.fillRect (bar.withHeight (h));
    }
    g.setColour (colours::ink.withAlpha (0.12f));
    for (float d : { 3.0f, 6.0f, 10.0f, 15.0f })
        g.fillRect (inner.getX(), inner.getY() + d / grScaleDb * inner.getHeight(), inner.getWidth(), 1.0f);

    g.setColour (colours::inkDim);
    g.setFont (fonts::legend (9.0f));
    drawSpaced (g, "GR", { r.getX(), r.getY() + 3.0f, r.getWidth(), 11.0f }, juce::Justification::centred, 0.14f);
    const auto net = live.levelGr + live.peakGr - live.liftDb;
    g.setColour (colours::ink);
    g.setFont (fonts::mono (10.0f));
    g.drawText ((net < -0.05f ? "+" : net > 0.05f ? minus : juce::String()) + juce::String (std::abs (net), 1),
                juce::Rectangle<float> (r.getX(), r.getBottom() - 17.0f, r.getWidth(), 13.0f), juce::Justification::centred, false);
}

// ---------------------------------------------------------------- StageGrMeter

StageGrMeter::StageGrMeter (juce::AudioProcessorValueTreeState& s, const LiveState& l, int st,
                            juce::Rectangle<float> t, juce::Rectangle<float> b, juce::Rectangle<float> ro)
    : apvts (s), live (l), stage (st)
{
    const auto all = t.getUnion (b).getUnion (ro);
    setBounds (all.getSmallestIntegerContainer());
    const auto origin = getBounds().getPosition().toFloat();
    ticks = t - origin;
    bars = b - origin;
    readout = ro - origin;
    setInterceptsMouseClicks (false, false);
}

void StageGrMeter::update()
{
    const auto g = stage == 0 ? live.levelGr : live.peakGr;
    if (g >= held) { held = g; holdFrames = 45; }
    else if (--holdFrames < 0) held = juce::jmax (g, held - 0.15f);
    repaint();
}

void StageGrMeter::paint (juce::Graphics& g)
{
    const bool on = isOn (apvts, stage == 0 ? ids::levelOn : ids::peakOn);
    const bool midSide = juce::roundToInt (raw (apvts, ids::processing)) == 1;
    const auto colour = stage == 0 ? colours::stage1 : colours::stage2;

    g.setColour (colours::inkFaint);
    g.setFont (fonts::mono (8.5f));
    for (float d : { 0.0f, 3.0f, 6.0f, 10.0f, 15.0f, 20.0f })
    {
        const auto y = ticks.getY() + 2.0f + d / grScaleDb * 152.0f;
        g.drawText (juce::String (d, 0), juce::Rectangle<float> (ticks.getX() - 6.0f, y - 5.0f, ticks.getWidth() + 6.0f, 10.0f), juce::Justification::centredRight, false);
    }

    g.setColour (colours::screen);
    g.fillRoundedRectangle (bars, 2.0f);
    g.setColour (juce::Colours::black);
    g.drawRoundedRectangle (bars.reduced (0.5f), 2.0f, 1.0f);
    const auto inner = bars.reduced (2.0f);
    const int count = midSide ? 2 : 1;
    const auto w = (inner.getWidth() - (float) (count - 1) * 2.0f) / (float) count;
    const auto& ch = stage == 0 ? live.levelCh : live.peakCh;
    for (int i = 0; i < count; ++i)
    {
        const juce::Rectangle<float> bar { inner.getX() + (float) i * (w + 2.0f), inner.getY(), w, inner.getHeight() };
        g.setColour (juce::Colour (0xff0f1114));
        g.fillRect (bar);
        const auto v = midSide ? ch[(size_t) i] : (stage == 0 ? live.levelGr : live.peakGr);
        g.setColour ((i == 1 ? colours::side : colour).withAlpha (on ? 1.0f : 0.35f));
        g.fillRect (bar.withHeight (juce::jmin (1.0f, v / grScaleDb) * bar.getHeight()));
    }

    juce::String text = "GR ";
    if (midSide)
        text << "M " << minus << juce::String (ch[0], 1) << " S " << minus << juce::String (ch[1], 1);
    else
        text << minus << juce::String (held, 1) << " dB";
    const bool lifting = stage == 0 && on && upwardRatio (raw (apvts, ids::levelLift)) > 1.0;
    g.setFont (fonts::mono (10.0f));
    auto ro = readout;
    if (lifting)
    {
        const auto lift = juce::String (juce::CharPointer_UTF8 (" \xe2\x86\x91+")) + juce::String (live.liftDb, 1);
        const auto lw = juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), lift) + 1.0f;
        g.setColour (colours::lift);
        g.drawText (lift, ro.removeFromRight (lw), juce::Justification::centredRight, false);
    }
    g.setColour (colours::ink.withAlpha (on ? 1.0f : 0.35f));
    g.drawText (text, ro.expanded (40.0f, 0.0f).withRight (ro.getRight()), juce::Justification::centredRight, false);
}

// ---------------------------------------------------------------- ToneScope

namespace
{
    const char* toneNames[] { "Clean", "Tape", "Tube", "Iron", "Clip" };
}

ToneScope::ToneScope (juce::AudioProcessorValueTreeState& s, const LiveState& l, juce::Value& focusStage,
                      juce::Rectangle<float> c, juce::Rectangle<float> h, juce::Rectangle<float> n)
    : apvts (s), live (l)
{
    focus.referTo (focusStage);
    const auto all = c.getUnion (h).getUnion (n);
    setBounds (all.getSmallestIntegerContainer());
    const auto origin = getBounds().getPosition().toFloat();
    curveArea = c - origin;
    harmonicsArea = h - origin;
    noteArea = n - origin;
    setInterceptsMouseClicks (false, false);
}

float ToneScope::value (const juce::String& id) const
{
    auto* v = apvts.getRawParameterValue (id);
    return v != nullptr ? v->load() : 0.0f;
}

ToneScope::Key ToneScope::currentKey() const
{
    Key k;
    k.stage = juce::jlimit (0, 1, (int) focus.getValue());
    const juce::String p = k.stage == 0 ? "s1_" : "s2_";
    k.tone = juce::jlimit (0, 4, juce::roundToInt (value (p + "char")));
    // The saturator's drive: the panel's Drive, the engine's offset and what
    // the compression adds (Dynamic voicing), rounded so it isn't re-run every frame.
    const auto gr = k.stage == 0 ? live.levelGr : live.peakGr;
    const auto follow = (float) juce::jmin (dsp::CompressorEngine::driveFollowMaxDb, dsp::CompressorEngine::driveFollow * gr);
    k.driveDb = std::round ((value (p + "drive") + (float) dsp::CompressorEngine::dynamicDriveOffsetDb + follow) * 2.0f) / 2.0f;
    k.asymmetry = std::round (value (p + "asym"));
    return k;
}

ToneScope::Cycle ToneScope::simulate (int character, double driveDb, double asymmetry, double amplitude)
{
    // The saturator at 128 samples per cycle of a 1 kHz sine: run long
    // enough for its level followers to settle, then take one cycle.
    constexpr int perCycle = 128;
    constexpr double hz = 1000.0, rate = hz * perCycle;
    dsp::AnalogSaturator sat;
    sat.prepare (rate, dsp::AnalogSaturator::AntiAlias::off);
    sat.setAsymmetry (asymmetry / 100.0);
    const auto drive = std::pow (10.0, driveDb / 20.0);
    const auto c = static_cast<dsp::AnalogSaturator::Character> (juce::jlimit (0, 3, character));
    constexpr int settle = 32 * perCycle;
    for (int n = 0; n < settle; ++n)
        sat.process (drive * amplitude * std::sin (juce::MathConstants<double>::twoPi * n / perCycle), c);

    Cycle cycle;
    cycle.in.resize (perCycle);
    cycle.out.resize (perCycle);
    std::vector<double> y (perCycle);
    double mean = 0.0;
    for (int n = 0; n < perCycle; ++n)
    {
        const auto x = amplitude * std::sin (juce::MathConstants<double>::twoPi * n / perCycle);
        y[(size_t) n] = sat.process (drive * x, c) / drive;
        cycle.in[(size_t) n] = (float) x;
        mean += y[(size_t) n] / perCycle;
    }
    std::array<double, 9> mag {};
    for (int k = 1; k <= 9; ++k)
    {
        double re = 0.0, im = 0.0;
        for (int n = 0; n < perCycle; ++n)
        {
            const auto a = juce::MathConstants<double>::twoPi * k * n / perCycle;
            re += y[(size_t) n] * std::cos (a);
            im += y[(size_t) n] * std::sin (a);
        }
        mag[(size_t) k - 1] = std::hypot (re, im) * 2.0 / perCycle;
    }
    for (int n = 0; n < perCycle; ++n)
        cycle.out[(size_t) n] = (float) (y[(size_t) n] - mean);
    for (size_t k = 0; k < 9; ++k)
        cycle.harmonicsDb[k] = mag[0] > 1.0e-9 ? (float) (20.0 * std::log10 (std::max (mag[k] / mag[0], 1.0e-6))) : -120.0f;
    return cycle;
}

void ToneScope::update()
{
    const auto k = currentKey();
    const bool stageChanged = k.stage != key.stage;

    // The level where the signal enters this stage's tone: the input less
    // the reduction of the stages before it (and this one).
    const bool peakFirst = firstStage (apvts) == 1;
    float reductionBefore = k.stage == 0 ? live.levelGr + (peakFirst ? live.peakGr : 0.0f)
                                         : live.peakGr + (peakFirst ? 0.0f : live.levelGr);
    float a = juce::Decibels::decibelsToGain (live.detectorDb - reductionBefore + live.liftDb * (k.stage == 0 ? 1.0f : 0.0f), -120.0f);
    const bool heard = value (k.stage == 0 ? ids::levelOn : ids::peakOn) > 0.5f && value (ids::bypass) < 0.5f && k.tone > 0;
    if (! heard)
        a = 0.0f;
    a = juce::jmin (1.5f, a);
    if (stageChanged)
    {
        level = a;
        barsValid = false;
    }
    level = a > level ? a : level * 0.93f + a * 0.07f;

    if (k.tone > 0 && ! (k == fullKey))
    {
        full = simulate (k.tone - 1, k.driveDb, k.asymmetry, 1.0);
        fullKey = k;
        simulatedLevel = -1.0f;
    }
    if (k.tone == 0)
    {
        full = {};
        fullKey = {};
    }
    key = k;

    const auto shown = juce::jmin (1.0f, level);
    if (k.tone > 0 && shown > 0.002f)
    {
        const auto ratioDb = simulatedLevel > 0.0f ? std::abs (20.0f * std::log10 (shown / simulatedLevel)) : 100.0f;
        if (ratioDb > 0.25f || simulatedLevel < 0.0f)
        {
            current = simulate (k.tone - 1, k.driveDb, k.asymmetry, shown);
            simulatedLevel = shown;
        }
    }
    else
    {
        current = {};
        simulatedLevel = -1.0f;
    }

    for (size_t i = 0; i < bars.size(); ++i)
    {
        const auto v = current.in.empty() ? -120.0f : current.harmonicsDb[i + 1];
        bars[i] = ! barsValid || v > bars[i] ? v : juce::jmax (v, bars[i] - 1.5f);
    }
    barsValid = true;
    repaint();
}

void ToneScope::paint (juce::Graphics& g)
{
    auto frame = [&g] (juce::Rectangle<float> r)
    {
        g.setColour (juce::Colour (0x1fffdcb4));
        g.drawRoundedRectangle (r.translated (0.0f, 1.0f), 4.0f, 1.0f);
        g.setColour (juce::Colour (0xff0c0805));
        g.fillRoundedRectangle (r, 4.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colours::black.withAlpha (0.7f), 0.0f, r.getY(), juce::Colours::transparentBlack, 0.0f, r.getY() + 8.0f, false));
        g.fillRect (r.reduced (1.0f).withHeight (8.0f));
        g.setColour (juce::Colour (0xff1c0f07));
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
    };
    auto caption = [&g] (juce::Rectangle<float> r, const juce::String& text)
    {
        g.setColour (scopeInk.withAlpha (0.55f));
        g.setFont (fonts::legendBold (9.0f));
        drawSpaced (g, text.toUpperCase(), { r.getX() + 6.0f, r.getY() + 3.0f, r.getWidth(), 11.0f }, juce::Justification::centredLeft, 0.14f);
    };

    // ---- Transfer curve ----
    {
        const auto r = curveArea;
        frame (r);
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (r.reduced (1.0f).toNearestInt());
        const auto W = r.getWidth(), H = r.getHeight();
        g.setColour (scopeInk.withAlpha (0.12f));
        g.fillRect (r.getX() + W * 0.5f, r.getY(), 0.5f, H);
        g.fillRect (r.getX(), r.getY() + H * 0.5f, W, 0.5f);
        dashedLine (g, { r.getX(), r.getBottom(), r.getRight(), r.getY() }, 0.5f, 1.5f, 1.5f);

        auto pointOf = [&] (float in, float out, float pk)
        {
            return juce::Point<float> (r.getX() + (in + 1.0f) * 0.5f * W, r.getCentreY() - out / pk * H * 0.5f * 0.8f);
        };
        auto pathOf = [&] (const Cycle& c, float pk)
        {
            juce::Path p;
            for (size_t n = 0; n <= c.in.size(); ++n)
            {
                const auto i = n % c.in.size();
                const auto pt = pointOf (c.in[i], c.out[i], pk);
                n == 0 ? p.startNewSubPath (pt) : p.lineTo (pt);
            }
            return p;
        };
        if (key.tone == 0)
        {
            juce::Path line;
            line.startNewSubPath (r.getX(), r.getCentreY() + H * 0.4f);
            line.lineTo (r.getRight(), r.getCentreY() - H * 0.4f);
            g.setColour (scopeLine.withAlpha (0.3f));
            g.strokePath (line, juce::PathStrokeType (1.0f));
        }
        else if (! full.in.empty())
        {
            float pk = 1.0e-6f;
            for (auto v : full.out)
                pk = juce::jmax (pk, std::abs (v));
            g.setColour (scopeLine.withAlpha (0.3f));
            g.strokePath (pathOf (full, pk), juce::PathStrokeType (1.0f));
            const auto ul = juce::jmin (1.0f, level);
            if (ul > 0.002f && ! current.in.empty())
            {
                g.setColour (scopeLine.withAlpha (0.08f));
                g.fillRect (r.getX() + (1.0f - ul) * 0.5f * W, r.getY(), ul * W, H);
                strokeGlow (g, pathOf (current, pk), scopeLine, 1.75f, 4.0f);
            }
        }
    }
    {
        const auto db = level > 1.0e-4f ? 20.0f * std::log10 (level) : -1000.0f;
        juce::String text = "Curve";
        text << juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "));
        if (db > -999.0f)
            text << (db > -0.5f ? "+" : minus) << juce::String (std::abs (juce::roundToInt (db))) << " dBFS";
        else
            text << "no signal";
        caption (curveArea, text);
    }

    // ---- Harmonics H2..H9 ----
    {
        const auto r = harmonicsArea;
        frame (r);
        const auto W = r.getWidth(), H = r.getHeight();
        const auto bw = W / (float) bars.size();
        g.setFont (fonts::get (fonts::Face::monoMedium, 8.0f));
        for (size_t i = 0; i < bars.size(); ++i)
        {
            const auto n = (int) i + 2;
            const bool even = n % 2 == 0;
            const auto hgt = juce::jmax (0.0f, (bars[i] + 80.0f) / 80.0f) * (H - 25.0f);
            g.setColour (even ? juce::Colour (0xffffd2a8) : juce::Colour (0xffc0703a));
            g.fillRect (r.getX() + (float) i * bw + bw * 0.22f, r.getBottom() - 11.0f - hgt, bw * 0.56f, hgt);
            g.setColour (scopeInk.withAlpha (0.5f));
            g.drawText ("H" + juce::String (n), juce::Rectangle<float> (r.getX() + (float) i * bw, r.getBottom() - 10.0f, bw, 9.0f), juce::Justification::centred, false);
        }
        if (*std::max_element (bars.begin(), bars.end()) < -79.0f)
        {
            g.setColour (scopeInk.withAlpha (0.75f));
            g.setFont (fonts::legendBold (9.0f));
            g.drawText (key.tone == 0 ? "Clean: no harmonics added" : level > 0.002f ? "Signal stays below the knee" : "No signal", r, juce::Justification::centred, false);
        }
        caption (r, "Harmonics");
    }

    // ---- Note ----
    {
        const auto stage = juce::jlimit (0, 1, key.stage);
        const auto tone = juce::jlimit (0, 4, key.tone);
        juce::AttributedString s;
        s.setWordWrap (juce::AttributedString::byWord);
        s.setLineSpacing (1.5f);
        auto title = fonts::legendBold (11.0f);
        title.setExtraKerningFactor (0.14f);
        s.append ((juce::String (stage + 1) + (stage == 0 ? " Level" : " Peak") + juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 ")) + toneNames[tone]).toUpperCase() + "\n",
                  title, juce::Colour (0xfffff1e2));
        s.append (tone > 0 ? "Light bars are even harmonics, dark are odd. Follows the live level into this stage, drive included."
                           : "The stage compresses with no colour at all.",
                  fonts::legend (12.0f), juce::Colour (0xfff6e6d4));
        juce::TextLayout layout;
        layout.createLayout (s, noteArea.getWidth());
        layout.draw (g, noteArea.withSizeKeepingCentre (noteArea.getWidth(), juce::jmin (noteArea.getHeight() + 14.0f, layout.getHeight())));
    }
}

} // namespace dmq::ui
