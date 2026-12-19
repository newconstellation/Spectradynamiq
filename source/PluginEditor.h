#pragma once

#include "PluginProcessor.h"
#include "ui/Controls.h"
#include "ui/Displays.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <map>

namespace dmq
{

namespace ui
{
/** The preset LCD: shows "Group · Name" with a dot when edited; click for the
    preset menu (load, save, delete). */
class PresetDisplay final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit PresetDisplay (PresetManager&);
    void refresh();
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void showMenu();
    void showSaveBox();

private:
    PresetManager& presets;
    juce::String text;
    bool modified = false;
    juce::String flash;
    juce::uint32 flashUntil = 0;
};

/** The 1280 x 904 panel from the mockup, drawn at design size and scaled by
    the editor. */
class Panel final : public juce::Component
{
public:
    explicit Panel (DynamiqProcessor&);
    ~Panel() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;   // a click in a stage strip focuses that stage
    void tick();   // ~30 Hz from the editor's timer

    juce::Value focusStage;   // the stage the Tone Scope shows (UI state, not saved)

    /** For tests: the control for a parameter id (nullptr if none). */
    juce::Component* findControl (const juce::String& id) const;

private:
    Knob& addKnob (const char* id, juce::Rectangle<float> bounds, juce::Rectangle<float> knob);
    void addSwitch (const char* id, juce::Rectangle<float> bounds, int count, const float* widths);
    juce::RangedAudioParameter& param (const juce::String& id) const;
    float value (const juce::String& id) const;
    bool on (const juce::String& id) const { return value (id) > 0.5f; }
    juce::String upwardNote() const;
    void paintBrand (juce::Graphics&);
    void paintDeck (juce::Graphics&);
    void paintDrawer (juce::Graphics&);

    DynamiqProcessor& processor;
    LiveState live;

    juce::OwnedArray<Knob> knobs;
    juce::OwnedArray<Switch> switches;
    std::map<juce::String, Knob*> knobById;
    std::map<juce::String, Switch*> switchById;

    LevelMeter inMeter, outMeter;
    HistoryDisplay history;
    CurveDisplay curve;
    TotalGrMeter totalGr;
    std::unique_ptr<StageGrMeter> stageGr[2];
    std::unique_ptr<ToneScope> scope;
    PresetDisplay presetDisplay;
    HeaderButton prevPreset, nextPreset, abCopy;
    Switch abSwitch;
    int ticks = 0;
    juce::String lastDeckState, lastDrawerState, lastUpNote;
};
} // namespace ui

class DynamiqEditor final : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit DynamiqEditor (DynamiqProcessor&);
    ~DynamiqEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int designWidth = 1280, designHeight = 904;

    ui::Panel& getPanel() noexcept { return panel; }

private:
    void timerCallback() override { panel.tick(); }

    ui::Panel panel;
    juce::TooltipWindow tooltips { this, 600 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamiqEditor)
};

} // namespace dmq
