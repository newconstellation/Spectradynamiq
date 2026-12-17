#include "PluginEditor.h"

namespace dmq
{

namespace
{
    const juce::Colour background (0xff141a25), groove (0xff07080a), ink (0xffc9cdd4), dim (0xff7d838d);
    const juce::Colour levelColour (0xff8fb8ff), peakColour (0xffffb648), liftColour (0xff7fd08f), copper (0xffe5a06a);
}

DynamiqEditor::DynamiqEditor (DynamiqProcessor& p)
    : AudioProcessorEditor (p), processor (p), generic (p)
{
    addAndMakeVisible (generic);
    setResizable (true, true);
    setResizeLimits (520, 480, 1400, 1600);
    setSize (640, 900);
    startTimerHz (30);
}

DynamiqEditor::~DynamiqEditor() { stopTimer(); }

void DynamiqEditor::resized()
{
    generic.setBounds (getLocalBounds().withTrimmedTop (meterHeight));
}

void DynamiqEditor::timerCallback()
{
    const auto m = processor.takeMeters();
    auto ballistics = [] (float& v, float target, float fall) { v = target > v ? target : v + fall * (target - v); };
    ballistics (shown.in, juce::Decibels::gainToDecibels (m.inPeak, -60.0f), 0.15f);
    ballistics (shown.out, juce::Decibels::gainToDecibels (m.outPeak, -60.0f), 0.15f);
    ballistics (shown.level, m.levelDb, 0.25f);
    ballistics (shown.peak, m.peakDb, 0.25f);
    ballistics (shown.lift, m.liftDb, 0.25f);
    shown.makeup = m.makeupDb;
    shown.holding = m.holding;
    const float now[3] { shown.level, shown.peak, shown.lift };
    for (size_t i = 0; i < 3; ++i)
    {
        if (now[i] >= holds[i]) { holds[i] = now[i]; holdAge[i] = 45; }
        else if (--holdAge[i] < 0) holds[i] = juce::jmax (now[i], holds[i] - 0.15f);
    }
    repaint (0, 0, getWidth(), meterHeight);
}

void DynamiqEditor::paint (juce::Graphics& g)
{
    g.fillAll (background);
    auto area = getLocalBounds().removeFromTop (meterHeight).reduced (12, 8);

    g.setColour (ink);
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    auto title = area.removeFromTop (20);
    g.drawText ("SPECTRA | DYNAMIQ", title, juce::Justification::centredLeft);
    g.setColour (dim);
    g.setFont (juce::FontOptions (12.0f));
    g.drawText ("Test prototype " JucePlugin_VersionString, title, juce::Justification::centredRight);
    area.removeFromTop (6);

    // Horizontal bars: label, bar, readout.
    struct Row { const char* label; float value, hold, maxDb; juce::Colour colour; bool level; };
    const Row rows[] {
        { "IN",       shown.in,    0.0f,     60.0f, ink,         true  },
        { "1 LEVEL",  shown.level, holds[0], 20.0f, levelColour, false },
        { "2 PEAK",   shown.peak,  holds[1], 20.0f, peakColour,  false },
        { "LIFT",     shown.lift,  holds[2], 12.0f, liftColour,  false },
        { "OUT",      shown.out,   0.0f,     60.0f, ink,         true  },
    };
    const auto rowH = area.getHeight() / 5;
    for (const auto& r : rows)
    {
        auto row = area.removeFromTop (rowH).reduced (0, 2);
        g.setColour (dim);
        g.setFont (juce::FontOptions (11.0f, juce::Font::bold));
        g.drawText (r.label, row.removeFromLeft (64), juce::Justification::centredLeft);
        auto text = row.removeFromRight (150);
        auto bar = row.toFloat();
        g.setColour (groove);
        g.fillRoundedRectangle (bar, 2.0f);
        const auto frac = r.level ? juce::jlimit (0.0f, 1.0f, (r.value + 60.0f) / 60.0f)
                                  : juce::jlimit (0.0f, 1.0f, r.value / r.maxDb);
        g.setColour (r.colour.withAlpha (0.85f));
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * frac), 2.0f);
        if (! r.level && r.hold > 0.05f)
        {
            g.setColour (r.colour);
            g.fillRect (bar.getX() + bar.getWidth() * juce::jlimit (0.0f, 1.0f, r.hold / r.maxDb) - 1.0f, bar.getY(), 2.0f, bar.getHeight());
        }
        g.setColour (ink);
        g.setFont (juce::FontOptions (12.0f));
        juce::String s;
        if (r.level) s = juce::String (r.value, 1) + " dBFS";
        else if (r.colour == liftColour) s = "+" + juce::String (r.hold, 1) + " dB" + (shown.holding ? "  holding" : "");
        else s = "-" + juce::String (r.hold, 1) + " dB";
        if (r.colour == peakColour)
        {
            g.setColour (copper);
            s += "  mu " + juce::String (shown.makeup, 1);
        }
        g.drawText (s, text.withTrimmedLeft (8), juce::Justification::centredLeft);
    }
}

} // namespace dmq
