#include "PluginEditor.h"
#include "ui/LayoutData.h"
#include "ui/Theme.h"

namespace dmq
{

namespace ui
{

namespace
{
    namespace L = layout;

    const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));
    const juce::String middleDot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    const juce::String rightArrow (juce::CharPointer_UTF8 (" \xe2\x86\x92 "));
    const juce::String upArrow (juce::CharPointer_UTF8 (" \xe2\x86\x91"));

    struct Formats
    {
        static juce::String db (float v)    { return formatDb (v) + " dB"; }
        static juce::String pct (float v)   { return juce::String (juce::roundToInt (v)) + "%"; }
        static juce::String ratio (float v) { return juce::String (v, v >= 10.0f ? 0 : 1) + ":1"; }
        static juce::String ms (float v)    { return juce::String (v, v < 1.0f ? 2 : v < 10.0f ? 1 : 0) + " ms"; }
        static juce::String hpf (float v)   { return v <= 20.5f ? juce::String ("Off") : formatHz (v) + " Hz"; }
        static juce::String plusDb (float v) { return "+" + juce::String (v, 1) + " dB"; }
        static juce::String lift (float v)  { return v < 0.5f ? juce::String ("Off") : "1:" + juce::String (upwardRatio (v), 1) + upArrow; }
        static juce::String maxGr (float v) { return v >= 23.95f ? juce::String ("Off") : formatDb (v) + " dB"; }
        static juce::String side (float v)  { return (std::abs (v) < 0.05f ? juce::String ("0.0") : formatDb (v)) + " dB"; }
        static juce::String asym (float v)
        {
            const auto r = juce::roundToInt (v);
            return std::abs (v) < 0.5f ? juce::String ("Sym") : juce::String (std::abs (r)) + "% " + (r > 0 ? "even" : "odd");
        }
    };

    juce::String plain (float v) { return juce::String (v, std::abs (v - std::round (v)) < 0.01f ? 0 : 1).replace ("-", minus); }

    const juce::Colour drawerLabel { 0xb3ffecd6 };
    const juce::Colour drawerTitle { 0xfffff1e2 };
    const juce::Colour drawerText { 0xfff6e6d4 };
    const juce::Colour copperLine { 0xffe5a06a };

    const char* const toneNames[] { "Clean", "Tape", "Tube", "Iron", "Clip" };
    const char* const toneNotes[] {
        "Transparent. No added harmonics; Drive and Asym are off.",
        "Hysteresis and soft compression of peaks, a gentle low bump.",
        "Bias shift: the 2nd harmonic grows with level, plus gentle sag.",
        "Transformer core: lows saturate first, dense and rounded.",
        "Clean below a soft knee, then rounds into a ceiling. Odd harmonics.",
    };

    struct StageInfo { const char* prefix; const char* name; const char* sub; juce::Colour colour; };
    const StageInfo stageInfo[] {
        { "s1_", "Level", "smooth leveller", colours::stage1 },
        { "s2_", "Peak", "fast peak control", colours::stage2 },
    };

    int stageOf (const juce::String& id) { return id.startsWith ("s1_") ? 0 : id.startsWith ("s2_") ? 1 : -1; }

    void drawWrapped (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& title, juce::Font titleFont, juce::Colour titleColour,
                      const juce::String& body, juce::Font bodyFont, juce::Colour bodyColour, bool centreVertically)
    {
        juce::AttributedString s;
        s.setWordWrap (juce::AttributedString::byWord);
        if (title.isNotEmpty())
            s.append (title + "\n", titleFont, titleColour);
        s.append (body, bodyFont, bodyColour);
        juce::TextLayout layout;
        layout.createLayout (s, r.getWidth());
        layout.draw (g, centreVertically ? r.withSizeKeepingCentre (r.getWidth(), layout.getHeight()) : r.withHeight (layout.getHeight()));
    }

    void paintPlate (juce::Graphics& g, juce::Rectangle<float> plate)
    {
        juce::ColourGradient grad (juce::Colour (0x6b8a5330), 0, plate.getY(), juce::Colour (0x475a321b), 0, plate.getBottom(), false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (plate, 5.0f);
        juce::Graphics::ScopedSaveState save (g);
        juce::Path clip;
        clip.addRoundedRectangle (plate, 5.0f);
        g.reduceClipRegion (clip);
        g.setColour (juce::Colours::white.withAlpha (0.025f));
        for (auto x = plate.getX(); x < plate.getRight(); x += 4.0f)
            g.fillRect (x, plate.getY(), 1.0f, plate.getHeight());
        g.setColour (juce::Colour (0x29ffdcb4));
        g.fillRect (plate.getX(), plate.getY(), plate.getWidth(), 1.0f);
        g.setGradientFill (juce::ColourGradient (juce::Colours::transparentBlack, 0, plate.getBottom() - 3.0f, juce::Colours::black.withAlpha (0.35f), 0, plate.getBottom(), false));
        g.fillRect (plate.withTop (plate.getBottom() - 3.0f));
    }
}

// ---------------------------------------------------------------- PresetDisplay

PresetDisplay::PresetDisplay (PresetManager& p) : presets (p)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTitle ("Presets");
    setTooltip ("Browse, save and recall presets");
    refresh();
}

void PresetDisplay::refresh()
{
    text = presets.getCurrentGroup() + middleDot + presets.getCurrentName();
    modified = presets.isModified();
    if (flash.isNotEmpty() && juce::Time::getMillisecondCounter() > flashUntil)
        flash.clear();
    repaint();
}

void PresetDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff07090b));
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (isMouseOver() ? juce::Colour (0xff2a3442) : juce::Colours::black);
    g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);

    auto inner = r.reduced (10.0f, 0.0f);
    auto caret = inner.removeFromRight (10.0f);
    juce::Path tri;
    tri.addTriangle (caret.getCentreX() - 3.5f, caret.getCentreY() - 2.0f, caret.getCentreX() + 3.5f, caret.getCentreY() - 2.0f,
                     caret.getCentreX(), caret.getCentreY() + 2.5f);
    g.setColour (colours::inkFaint);
    g.fillPath (tri);

    if (modified && flash.isEmpty())
    {
        auto dot = inner.removeFromRight (14.0f);
        g.setColour (colours::copperHi);
        g.fillEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre (dot.getCentre()));
    }
    setTooltip (modified ? "Edited since loaded" : "Browse, save and recall presets");

    g.setColour (colours::mid);
    g.setFont (fonts::mono (12.0f));
    g.drawText (flash.isNotEmpty() ? flash : text, inner, juce::Justification::centredLeft, true);
}

void PresetDisplay::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked())
        showMenu();
}

void PresetDisplay::showMenu()
{
    juce::PopupMenu menu;
    const auto list = presets.getPresets();
    juce::String group;
    int id = 1;
    bool anyUser = false;
    for (const auto& p : list)
    {
        if (p.group != group)
        {
            group = p.group;
            menu.addSectionHeader (group.toUpperCase());
        }
        anyUser = anyUser || p.user;
        const auto current = p.name == presets.getCurrentName() && p.group == presets.getCurrentGroup();
        menu.addItem (id++, p.name, true, current);
    }
    if (! anyUser)
    {
        menu.addSectionHeader ("USER");
        menu.addItem (-1, "No saved presets yet", false);
    }

    menu.addSeparator();
    constexpr int saveId = 10000, deleteId = 10001;
    menu.addItem (saveId, presets.isCurrentUser() ? "Save \"" + presets.getCurrentName() + "\" / Save as..." : "Save as...");
    if (presets.isCurrentUser())
        menu.addItem (deleteId, "Delete \"" + presets.getCurrentName() + "\"");

    juce::Component::SafePointer<PresetDisplay> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMinimumWidth (getWidth()),
                        [safe, list] (int result)
    {
        if (safe == nullptr || result == 0)
            return;
        if (result == saveId)
            safe->showSaveBox();
        else if (result == deleteId)
        {
            for (const auto& p : list)
                if (p.user && p.name == safe->presets.getCurrentName())
                    safe->presets.deleteUser (p);
        }
        else if (result > 0 && result <= (int) list.size())
            safe->presets.load (list[(size_t) result - 1]);
        safe->refresh();
    });
}

void PresetDisplay::showSaveBox()
{
    // A small call-out with a name field and a Save button (no modal dialogs).
    struct SaveBox final : public juce::Component
    {
        explicit SaveBox (PresetDisplay& o) : owner (o)
        {
            name.setText (owner.presets.isCurrentUser() ? owner.presets.getCurrentName() : juce::String(), false);
            name.setTextToShowWhenEmpty ("Name this setting", colours::inkFaint);
            name.setFont (fonts::mono (12.0f));
            name.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff05070a));
            name.setColour (juce::TextEditor::textColourId, juce::Colour (0xffe7eaee));
            name.setColour (juce::TextEditor::outlineColourId, juce::Colour (0xff222a35));
            name.setColour (juce::TextEditor::focusedOutlineColourId, colours::mid);
            name.onReturnKey = [this] { save(); };
            addAndMakeVisible (name);
            addAndMakeVisible (saveButton);
            setSize (280, 40);
        }
        void resized() override
        {
            auto r = getLocalBounds().reduced (6);
            saveButton.setBounds (r.removeFromRight (56));
            r.removeFromRight (6);
            name.setBounds (r);
        }
        void visibilityChanged() override { if (isVisible()) name.grabKeyboardFocus(); }
        void save()
        {
            const auto n = name.getText().trim();
            if (n.isEmpty())
                return;
            if (owner.presets.saveUser (n))
            {
                owner.flash = juce::String (juce::CharPointer_UTF8 ("Saved \xe2\x80\x9c")) + n + juce::String (juce::CharPointer_UTF8 ("\xe2\x80\x9d"));
                owner.flashUntil = juce::Time::getMillisecondCounter() + 1400;
            }
            owner.refresh();
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
        }
        PresetDisplay& owner;
        juce::TextEditor name;
        HeaderButton saveButton { "Save", [this] { save(); } };
    };

    juce::CallOutBox::launchAsynchronously (std::make_unique<SaveBox> (*this), getScreenBounds(), nullptr);
}

// ---------------------------------------------------------------- Panel

Panel::Panel (DynamiqProcessor& p)
    : processor (p),
      inMeter ("IN"),
      outMeter ("OUT"),
      history (p.apvts, live),
      curve (p.apvts, live),
      totalGr (live),
      presetDisplay (p.presets),
      prevPreset ("prev", [&p] { p.presets.step (-1); }),
      nextPreset ("next", [&p] { p.presets.step (1); }),
      abCopy (juce::String (juce::CharPointer_UTF8 ("A\xe2\x86\x92" "B")), [this] { processor.presets.copyActiveToOther(); }),
      abSwitch ({ "A", "B" }, { 22.0f, 23.8f })
{
    setSize (L::width, L::height);
    focusStage = 0;

    for (const auto& k : L::knobs)
        addKnob (k.id, k.bounds, k.knob);
    for (const auto& s : L::segs)
        addSwitch (s.id, s.bounds, s.count, s.widths);

    {
        const auto r = L::find ("bypassBtn");
        auto* bypass = switches.add (new Switch ({ "Bypass" }, { r.getWidth() }, Switch::Style::bypass));
        addAndMakeVisible (bypass);
        bypass->setBounds (r.toNearestInt());
        bypass->bindToggle (param (ids::bypass));
        bypass->setTooltip ("Bypass (level matched by the host's latency compensation)");
        switchById[ids::bypass] = bypass;
    }

    addAndMakeVisible (inMeter);
    inMeter.setBounds (L::find ("meter:in").toNearestInt());
    addAndMakeVisible (outMeter);
    outMeter.setBounds (L::find ("meter:out").toNearestInt());
    addAndMakeVisible (history);
    history.setBounds (L::find ("history").toNearestInt());
    addAndMakeVisible (curve);
    curve.setBounds (L::find ("curve").toNearestInt());
    addAndMakeVisible (totalGr);
    totalGr.setBounds (L::find ("grbig").toNearestInt());

    for (int i = 0; i < 2; ++i)
    {
        const auto n = juce::String (i + 1);
        stageGr[i] = std::make_unique<StageGrMeter> (p.apvts, live, i, L::find ("sgrTicks:" + n), L::find ("sgrBars:" + n), L::find ("sgrRo:" + n));
        addAndMakeVisible (*stageGr[i]);
    }

    scope = std::make_unique<ToneScope> (p.apvts, live, focusStage, L::find ("xfer"), L::find ("harm"), L::find ("charNote"));
    addAndMakeVisible (*scope);

    addAndMakeVisible (presetDisplay);
    presetDisplay.setBounds (L::find ("presetLcd").toNearestInt());
    addAndMakeVisible (prevPreset);
    prevPreset.setBounds (L::find ("prevPreset").toNearestInt());
    addAndMakeVisible (nextPreset);
    nextPreset.setBounds (L::find ("nextPreset").toNearestInt());
    addAndMakeVisible (abSwitch);
    abSwitch.setBounds (L::find ("abSeg").toNearestInt());
    abSwitch.bindCustom ([this] { return processor.presets.getActiveSlot(); },
                         [this] (int i) { processor.presets.switchToSlot (i); });
    abSwitch.setTooltip ("Compare two complete settings");
    addAndMakeVisible (abCopy);
    abCopy.setBounds (L::find ("abCopy").toNearestInt());
    abCopy.setTooltip ("Copy the active setting into the other slot");
    prevPreset.setTooltip ("Previous preset");
    nextPreset.setTooltip ("Next preset");

    // Any click in a stage strip (on a control or the strip itself) focuses that stage.
    addMouseListener (this, true);

    tick();   // so the first frame already shows the right dimming
}

Panel::~Panel()
{
    removeMouseListener (this);
}

juce::RangedAudioParameter& Panel::param (const juce::String& id) const
{
    auto* p = processor.apvts.getParameter (id);
    jassert (p != nullptr);
    return *p;
}

float Panel::value (const juce::String& id) const
{
    auto* v = processor.apvts.getRawParameterValue (id);
    return v != nullptr ? v->load() : 0.0f;
}

juce::Component* Panel::findControl (const juce::String& id) const
{
    if (auto k = knobById.find (id); k != knobById.end())
        return k->second;
    if (auto s = switchById.find (id); s != switchById.end())
        return s->second;
    return nullptr;
}

Knob& Panel::addKnob (const char* rawId, juce::Rectangle<float> bounds, juce::Rectangle<float> knobRect)
{
    const juce::String id (rawId);
    const auto suffix = id.fromFirstOccurrenceOf ("_", false, false);
    const auto stage = stageOf (id);

    Knob::Style s;
    s.format = Formats::db;
    s.onCopper = bounds.getY() > L::find ("plate:1").getY() - 2.0f;
    juce::String tip;
    using R = Knob::Ring;

    if (stage >= 0)
    {
        if (suffix == "thr")
        {
            s.label = "Threshold"; s.scale = { -40.0f, -20.0f, 0.0f }; s.scaleFormat = plain;
        }
        else if (suffix == "ratio")
        {
            s.label = "Ratio"; s.format = Formats::ratio; s.scaleFormat = plain;
            s.scale = stage == 0 ? std::vector<float> { 1.2f, 6.0f } : std::vector<float> { 1.5f, 20.0f };
        }
        else if (suffix == "knee")  { s.label = "Knee"; s.format = Formats::plusDb; tip = "Knee width: how gradually the compression starts around the threshold"; }
        else if (suffix == "max")   { s.label = "Max GR"; s.format = Formats::maxGr; tip = "The most this stage will reduce, with a soft corner (fully right = no limit)"; }
        else if (suffix == "side")  { s.label = "Side"; s.ring = R::bipolar; s.format = Formats::side; tip = "Side threshold relative to Mid (Mid/Side processing only)"; }
        else if (suffix == "below") { s.label = "Below"; tip = "Upward threshold: material under this level is lifted"; }
        else if (suffix == "lift")  { s.label = "Lift"; s.format = Formats::lift; tip = "Upward compression amount, 1:1 (off) to 1:3"; }
        else if (suffix == "range") { s.label = "Range"; s.format = Formats::plusDb; tip = "The most lift"; }
        else if (suffix == "floor") { s.label = "Floor"; tip = "Below the floor the lift holds still, so noise and fades are not pulled up"; }
        else if (suffix == "atk")   { s.label = "Attack"; s.format = Formats::ms; }
        else if (suffix == "rel")   { s.label = "Release"; s.format = Formats::ms; }
        else if (suffix == "drive") { s.label = "Drive"; s.ring = R::copper; s.format = Formats::plusDb; tip = "Tone drive (rises with the gain reduction)"; }
        else if (suffix == "asym")
        {
            s.label = "Asym"; s.ring = R::copperBi; s.format = Formats::asym; s.scale = { -100.0f, 100.0f };
            s.scaleFormat = [] (float v) { return v < 0.0f ? juce::String ("odd") : juce::String ("even"); };
            tip = "Asymmetry: odd to even harmonics";
        }
    }
    else if (id == ids::inputGain) { s.label = "Gain"; s.ring = R::bipolar; }
    else if (id == ids::makeup)
    {
        s.label = "Makeup";
        s.readoutLitWhenDisabled = true;
        s.format = [this] (float v) { return on (ids::autoMakeup) ? "Auto " + formatDb (live.makeupDb) + " dB" : formatDb (v) + " dB"; };
    }
    else if (id == ids::mix)      { s.label = "Mix"; s.format = Formats::pct; tip = "Parallel mix of the compressed and dry signal"; }
    else if (id == ids::outputGain) { s.label = "Trim"; s.ring = R::bipolar; }
    else if (id == ids::weight)   { s.label = "Weight"; s.format = Formats::pct; tip = "Low shelf at 90 Hz after the stages (up to +3 dB)"; }
    else if (id == ids::air)      { s.label = "Air"; s.format = Formats::pct; tip = "High shelf at 9 kHz after the stages (up to +4 dB)"; }
    else if (id == ids::sidechainHpf)
    {
        s.label = "HPF"; s.ring = R::copper; s.format = Formats::hpf; s.scale = { 20.0f, 400.0f };
        s.scaleFormat = [] (float v) { return v < 100.0f ? juce::String ("off") : juce::String ("400"); };
        tip = "Sidechain high-pass: keeps the low end from driving the compression";
    }
    else if (id == ids::link)
    {
        s.label = "Link"; s.ring = R::copper; s.format = Formats::pct; s.scale = { 0.0f, 100.0f }; s.scaleFormat = plain;
        tip = "How much the two channels share one gain reduction";
    }
    else
        jassertfalse;

    if (id == ids::makeup)
        bounds = bounds.expanded (16.0f, 0.0f);   // room for "Auto +2.1 dB"
    auto* k = knobs.add (new Knob (param (id), s, knobRect - bounds.getPosition()));
    addAndMakeVisible (k);
    k->setBounds (bounds.toNearestInt());
    if (tip.isNotEmpty())
        k->setTooltip (tip);
    knobById[id] = k;

    if (stage >= 0 && (suffix == "drive" || suffix == "asym"))
    {
        auto& tone = param (juce::String (stageInfo[stage].prefix) + "char");
        k->setDimmedWhen (tone, [&tone] { return juce::roundToInt (tone.convertFrom0to1 (tone.getValue())) == 0; },
                          "Off while the tone is Clean");
    }
    else if (stage >= 0 && suffix == "side")
    {
        auto& proc = param (ids::processing);
        k->setDimmedWhen (proc, [&proc] { return juce::roundToInt (proc.convertFrom0to1 (proc.getValue())) != 1; },
                          "Side threshold applies in Mid / Side processing");
    }
    else if (id == ids::makeup)
    {
        auto& autoMu = param (ids::autoMakeup);
        k->setDimmedWhen (autoMu, [&autoMu] { return autoMu.getValue() > 0.5f; },
                          "Automatic makeup is on (turn off Auto to set it by hand)");
    }
    return *k;
}

void Panel::addSwitch (const char* rawId, juce::Rectangle<float> bounds, int count, const float* widthsIn)
{
    const juce::String id (rawId);
    const auto suffix = id.fromFirstOccurrenceOf ("_", false, false);
    std::vector<float> widths (widthsIn, widthsIn + count);
    const bool copperArea = bounds.getY() > L::find ("plate:1").getY();

    juce::StringArray labels;
    auto style = copperArea ? Switch::Style::copper : Switch::Style::normal;
    enum class Bind { choice, toggle, focus } bind = Bind::choice;
    juce::String tip;

    if (id == ids::oversampling)          { labels = { "1x", "2x", "4x" }; tip = "Oversampling for the tones (4x sounds most open; more latency and CPU)"; }
    else if (id == ids::levelRelease)     labels = { "Fast", "Med", "Slow", "Prog" };
    else if (suffix == "char")            labels = { "Clean", "Tape", "Tube", "Iron", "Clip" };
    else if (id == ids::processing)       labels = { "Stereo", "Mid" + middleDot.trim().replace (juce::String (juce::CharPointer_UTF8 ("\xc2\xb7")), juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "))) + "Side" };
    else if (id == ids::order)            { labels = { "Level" + rightArrow + "Peak", "Peak" + rightArrow + "Level" }; tip = "Which stage comes first"; }
    else if (suffix == "on")              { labels = { "On" }; bind = Bind::toggle; }
    else if (suffix == "ag")              { labels = { "Auto-\ngain" }; bind = Bind::toggle; tip = "Keeps this stage's tone from changing the level"; }
    else if (id == ids::peakAdapt)        { labels = { "Adapt release" }; bind = Bind::toggle; tip = "Release lengthens on sustained material and shortens on short peaks"; }
    else if (id == ids::autoMakeup)       { labels = { "Auto" }; bind = Bind::toggle; tip = "Automatic makeup gain, held steady and kept under the input's peaks"; }
    else if (id == ids::sidechainListen)  { labels = { "Listen" }; bind = Bind::toggle; tip = "Hear what the detector hears (monitoring, not saved)"; }
    else if (id == "focus")               { labels = { "1 Level", "2 Peak" }; bind = Bind::focus; tip = "The stage the Tone Scope shows"; }
    else { jassertfalse; return; }

    auto* s = switches.add (new Switch (labels, widths, style));
    addAndMakeVisible (s);
    s->setBounds (bounds.toNearestInt());
    if (tip.isNotEmpty())
        s->setTooltip (tip);
    switchById[id] = s;

    switch (bind)
    {
        case Bind::choice: s->bindChoice (param (id)); break;
        case Bind::toggle: s->bindToggle (param (id)); break;
        case Bind::focus:  s->bindValue (focusStage); break;
    }
}

void Panel::mouseDown (const juce::MouseEvent& e)
{
    const auto pos = e.getEventRelativeTo (this).position;
    for (int i = 0; i < 2; ++i)
        if (L::find ("strip:" + juce::String (i + 1)).contains (pos) && (int) focusStage.getValue() != i)
            focusStage = i;
}

juce::String Panel::upwardNote() const
{
    if (! (value (ids::levelLift) > 0.5f && on (ids::levelOn)))
        return "Off. Turn up Lift to raise quiet passages.";
    if (live.holding)
        return "Holding: signal is under the Floor";
    if (live.liftDb > 0.1f)
        return "Lifting quiet material +" + juce::String (live.liftDb, 1) + " dB";
    return "Ready: nothing below the threshold";
}

void Panel::tick()
{
    live.pull (processor);
    const auto& m = live.meters;
    inMeter.update (m.inCh[0], m.inCh[1]);
    outMeter.update (m.outCh[0], m.outCh[1]);
    history.repaint();
    curve.repaint();
    totalGr.repaint();
    for (auto& s : stageGr)
        s->update();
    scope->update();

    const bool autoMu = on (ids::autoMakeup);
    if (autoMu)
        if (auto* k = knobById[ids::makeup])
            k->repaint();

    juce::String deckState;
    for (int i = 0; i < 2; ++i)
    {
        const juce::String prefix (stageInfo[i].prefix);
        const bool stageOn = on (prefix + "on");
        const auto alpha = stageOn ? 1.0f : 0.35f;
        for (auto& [id, k] : knobById)
            if (id.startsWith (prefix))
                k->setAlpha (alpha);
        for (auto& [id, s] : switchById)
            if (id.startsWith (prefix) && id != prefix + "on")
                s->setAlpha (alpha);
        stageGr[i]->setAlpha (alpha);
        deckState << (stageOn ? 1 : 0) << juce::roundToInt (value (prefix + "char")) << "|";
    }

    // Upward: Below, Range and Floor wait at half strength until Lift is up.
    const bool lifting = value (ids::levelLift) > 0.5f;
    if (on (ids::levelOn))
        for (const char* id : { ids::levelBelow, ids::levelRange, ids::levelFloor })
            knobById[id]->setAlpha (lifting ? 1.0f : 0.55f);

    deckState << (int) focusStage.getValue() << "|" << juce::roundToInt (value (ids::levelRelease)) << (lifting ? 1 : 0)
              << "|" << juce::roundToInt (value (ids::oversampling));
    if (deckState != lastDeckState)
    {
        lastDeckState = deckState;
        repaint (L::find ("deck").expanded (3.0f).toNearestInt());
    }

    const auto note = upwardNote();
    if (note != lastUpNote)
    {
        lastUpNote = note;
        repaint (L::find ("upNote").expanded (2.0f, 4.0f).toNearestInt());
    }

    juce::String drawerState;
    drawerState << juce::roundToInt (value (ids::order)) << juce::roundToInt (value (ids::tone1)) << juce::roundToInt (value (ids::tone2))
                << "|" << juce::roundToInt (value (ids::mix)) << "|" << juce::roundToInt (value (ids::sidechainHpf))
                << "|" << (on (ids::bypass) ? 1 : 0);
    if (drawerState != lastDrawerState)
    {
        const bool bypassChanged = lastDrawerState.getLastCharacter() != drawerState.getLastCharacter();
        lastDrawerState = drawerState;
        if (bypassChanged)
            repaint();
        else
            repaint (L::find ("drawer").toNearestInt());
    }

    for (auto* s : switches)
        s->refresh();
    abSwitch.refresh();
    abCopy.setText (processor.presets.getActiveSlot() == 0 ? juce::String (juce::CharPointer_UTF8 ("A\xe2\x86\x92" "B"))
                                                           : juce::String (juce::CharPointer_UTF8 ("B\xe2\x86\x92" "A")));
    if (++ticks % 6 == 0)
        presetDisplay.refresh();
}

void Panel::paintBrand (juce::Graphics& g)
{
    const auto r = L::find ("brand");
    auto x = r.getX();
    auto piece = [&] (const juce::String& text, juce::Font font, float tracking, juce::Colour colour, float baselineNudge)
    {
        font.setExtraKerningFactor (tracking);
        g.setFont (font);
        g.setColour (colour);
        const auto w = juce::GlyphArrangement::getStringWidth (font, text);
        g.drawText (text, juce::Rectangle<float> (x, r.getY() + baselineNudge, w + 4.0f, r.getHeight()), juce::Justification::centredLeft, false);
        x += w;
    };
    piece ("SPECTRA", fonts::display (15.0f), 0.16f, juce::Colour (0xffe7eaee), 0.0f);
    x += 6.0f;
    piece ("|", fonts::display (15.0f), 0.0f, colours::copperHi, 0.0f);
    x += 6.0f;
    piece ("DYNAMIQ", fonts::display (15.0f), 0.16f, juce::Colour (0xffe7eaee), 0.0f);
    x += 12.0f;
    piece ("HARMONIC COMPRESSOR", fonts::legend (11.0f), 0.22f, colours::inkDim, 1.5f);

    g.setColour (colours::inkDim);
    g.setFont (fonts::legendBold (10.0f));
    drawSpaced (g, "OVERSAMPLE", L::find ("osLabel"), juce::Justification::centredLeft, 0.14f);
}

void Panel::paintDeck (juce::Graphics& g)
{
    const auto deck = L::find ("deck");
    g.setColour (colours::groove);
    g.fillRect (deck.getX(), deck.getY(), deck.getWidth(), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.03f));
    g.fillRect (deck.getX(), deck.getY() + 1.0f, deck.getWidth(), 1.0f);

    const auto focus = (int) focusStage.getValue();
    auto titleFont = fonts::legendBold (13.0f);
    titleFont.setExtraKerningFactor (0.16f);

    for (int i = 0; i < 4; ++i)
    {
        const auto r = L::find ("strip:" + juce::String (i));
        if (i < 3)
        {
            g.setColour (colours::groove);
            g.fillRect (r.getRight() - 1.0f, r.getY(), 1.0f, r.getHeight());
            g.setColour (juce::Colours::white.withAlpha (0.025f));
            g.fillRect (r.getRight(), r.getY(), 1.0f, r.getHeight());
        }

        const auto title = L::find ("strip:" + juce::String (i) + ":title");
        if (i == 0 || i == 3)
        {
            g.setColour (colours::title);
            g.setFont (titleFont);
            g.drawText (i == 0 ? "INPUT" : "OUTPUT", title.expanded (8.0f, 0.0f), juce::Justification::centred, false);
            continue;
        }

        const auto stage = i - 1;
        const auto& info = stageInfo[stage];
        const juce::String prefix (info.prefix);
        const bool stageOn = on (prefix + "on");
        const auto alpha = stageOn ? 1.0f : 0.45f;

        if (focus == stage)
        {
            const auto line = juce::Rectangle<float> (r.getX(), r.getY() - 1.0f, r.getWidth() - 1.0f, 2.0f);
            g.setColour (copperLine.withAlpha (0.25f));
            g.fillRect (line.withHeight (5.0f));
            g.setColour (copperLine);
            g.fillRect (line);
        }

        const auto swatch = L::find ("swatch:" + juce::String (i));
        g.setColour (info.colour.withMultipliedAlpha (alpha));
        g.fillRoundedRectangle (swatch, 2.0f);
        const auto num = L::find ("stripNum:" + juce::String (i));
        const auto sub = L::find ("stripSub:" + juce::String (i));
        g.setColour (colours::inkFaint);
        g.setFont (fonts::get (fonts::Face::monoMedium, 10.0f));
        g.drawText (juce::String (i), num.expanded (2.0f, 0.0f), juce::Justification::centredLeft, false);
        g.setColour (colours::title.withMultipliedAlpha (alpha));
        g.setFont (titleFont);
        g.drawText (juce::String (info.name).toUpperCase(), juce::Rectangle<float> (num.getRight() + 7.0f, title.getY(), sub.getX() - num.getRight() - 4.0f, title.getHeight()),
                    juce::Justification::centredLeft, false);
        g.setColour (colours::inkDim.withMultipliedAlpha (alpha));
        g.setFont (fonts::mono (10.0f));
        g.drawText (info.sub, sub.withWidth (sub.getWidth() + 30.0f), juce::Justification::centredLeft, false);

        // The copper tone plate: everything that adds harmonics is copper.
        const auto plate = L::find ("plate:" + juce::String (i));
        paintPlate (g, plate);
        g.setColour (drawerLabel.withMultipliedAlpha (alpha));
        g.setFont (fonts::legendBold (10.0f));
        drawSpaced (g, "TONE", L::find ("toneLabel:" + juce::String (i)), juce::Justification::centredLeft, 0.14f);
        const auto tone = juce::jlimit (0, 4, juce::roundToInt (value (prefix + "char")));
        drawWrapped (g, L::find ("hint:" + juce::String (i)).withWidth (232.0f), {}, fonts::legend (12.0f), {},
                     toneNotes[tone], fonts::legend (12.0f), drawerText.withMultipliedAlpha (alpha), false);
    }

    // Level: Release label and the time it stands for.
    {
        const auto level = on (ids::levelOn) ? 1.0f : 0.45f;
        g.setColour (colours::inkDim.withMultipliedAlpha (level));
        g.setFont (fonts::legend (10.0f));
        drawSpaced (g, "RELEASE", L::find ("relLabel"), juce::Justification::centred, 0.14f);
        const char* notes[] { "80 ms", "300 ms", "1.2 s", "follows the material" };
        g.setColour (colours::ink.withMultipliedAlpha (level));
        g.setFont (fonts::mono (10.5f));
        g.drawText (notes[juce::jlimit (0, 3, juce::roundToInt (value (ids::levelRelease)))], L::find ("relNote").expanded (20.0f, 0.0f),
                    juce::Justification::centred, false);

        // The upward panel inside the Level strip.
        const auto up = L::find ("up");
        const bool lifting = value (ids::levelLift) > 0.5f;
        g.setColour (juce::Colours::black.withAlpha (0.22f));
        g.fillRoundedRectangle (up, 5.0f);
        g.setColour (colours::lift.withAlpha (lifting ? 0.28f : 0.12f));
        g.drawRoundedRectangle (up.reduced (0.5f), 5.0f, 1.0f);
        g.setColour (colours::lift.withMultipliedAlpha (level * (lifting ? 1.0f : 0.6f)));
        g.setFont (fonts::legendBold (11.0f));
        drawSpaced (g, "UPWARD", L::find ("upTitle"), juce::Justification::centredLeft, 0.16f);
    }
}

void Panel::paintDrawer (juce::Graphics& g)
{
    const auto d = L::find ("drawer");
    juce::ColourGradient grad (juce::Colour (0xff8a5330), 0, d.getY(), juce::Colour (0xff5a321b), 0, d.getBottom(), false);
    grad.addColour (0.55, juce::Colour (0xff6d3f22));
    g.setColour (juce::Colours::black.withAlpha (0.5f));
    g.fillRoundedRectangle (d.translated (0, 2.0f).expanded (1.0f), 7.0f);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (d, 6.0f);
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (d.toNearestInt());
        g.setColour (juce::Colours::white.withAlpha (0.035f));
        for (auto x = d.getX(); x < d.getRight(); x += 4.0f)
            g.fillRect (x, d.getY(), 1.0f, d.getHeight());
    }
    g.setColour (juce::Colour (0x40ffdcb4));
    g.fillRect (d.getX() + 4.0f, d.getY(), d.getWidth() - 8.0f, 1.0f);

    const char* titles[] { "SIDECHAIN", "ROUTING", "TONE SCOPE" };
    for (int i = 0; i < 3; ++i)
    {
        const auto grp = L::find ("grp:" + juce::String (i));
        if (i < 2)
        {
            g.setColour (juce::Colours::black.withAlpha (0.35f));
            g.fillRect (grp.getRight() - 1.0f, grp.getY(), 1.0f, grp.getHeight());
            g.setColour (juce::Colour (0x1fffdcb4));
            g.fillRect (grp.getRight(), grp.getY(), 1.0f, grp.getHeight());
        }
        g.setColour (drawerTitle);
        g.setFont (fonts::legendBold (12.0f));
        drawSpaced (g, titles[i], L::find ("grpTitle:" + juce::String (i)), juce::Justification::centredLeft, 0.18f);
    }

    g.setColour (drawerLabel);
    g.setFont (fonts::legendBold (10.0f));
    drawSpaced (g, "PROCESS", L::find ("rowLabel:0"), juce::Justification::centredLeft, 0.14f);
    g.setFont (fonts::legendBold (10.0f));
    drawSpaced (g, "ORDER", L::find ("rowLabel:1"), juce::Justification::centredLeft, 0.14f);

    // Signal path: follows the Order switch; a stage's tone is copper when it colours.
    {
        const bool peakFirst = juce::roundToInt (value (ids::order)) == 1;
        juce::StringArray steps { "In" };
        juce::Array<bool> hot { false };
        for (int k = 0; k < 2; ++k)
        {
            const auto stage = peakFirst ? 1 - k : k;
            const auto tone = juce::jlimit (0, 4, juce::roundToInt (value (juce::String (stageInfo[stage].prefix) + "char")));
            steps.add (stageInfo[stage].name);
            hot.add (false);
            steps.add (toneNames[tone]);
            hot.add (tone > 0);
        }
        steps.add ("Mix " + juce::String (juce::roundToInt (value (ids::mix))) + "%");
        hot.add (false);

        const auto chain = L::find ("chain");
        const auto font = fonts::mono (10.0f);
        g.setFont (font);
        auto x = chain.getX();
        for (int i = 0; i < steps.size(); ++i)
        {
            const auto w = juce::GlyphArrangement::getStringWidth (font, steps[i]) + 12.0f;
            const juce::Rectangle<float> box { x, chain.getY(), w, chain.getHeight() };
            if (hot[i])
                g.setGradientFill (juce::ColourGradient (juce::Colour (0xffffe2c4), 0, box.getY(), juce::Colour (0xfff0b17c), 0, box.getBottom(), false));
            else
                g.setColour (juce::Colours::black.withAlpha (0.28f));
            g.fillRoundedRectangle (box, 3.0f);
            g.setColour (hot[i] ? juce::Colour (0xff1a0d05) : juce::Colour (0xbfffecd6));
            g.drawText (steps[i], box, juce::Justification::centred, false);
            x = box.getRight() + 3.0f;
            if (i < steps.size() - 1)
            {
                g.setColour (juce::Colour (0x73ffecd6));
                g.drawText (juce::String (juce::CharPointer_UTF8 ("\xe2\x96\xb8")), juce::Rectangle<float> (x, box.getY(), 7.0f, box.getHeight()), juce::Justification::centred, false);
                x += 10.0f;
            }
        }
    }

    // What the detector hears.
    {
        const auto hpf = value (ids::sidechainHpf);
        auto title = fonts::legendBold (11.0f);
        title.setExtraKerningFactor (0.14f);
        drawWrapped (g, L::find ("scNote"), "DETECTOR", title, drawerTitle,
                     hpf <= 20.5f ? juce::String ("Full range: low end drives the compression.") : "Ignores lows under " + formatHz (hpf) + " Hz.",
                     fonts::legend (12.0f), drawerText, false);
    }
}

void Panel::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    juce::ColourGradient bg (colours::chassisHi, b.getCentreX(), 0.0f, colours::chassisLo, b.getCentreX(), b.getHeight() * 1.1f, true);
    bg.addColour (0.55, colours::chassis);
    g.setGradientFill (bg);
    g.fillAll();

    g.setColour (juce::Colours::white.withAlpha (0.012f));
    for (float x = 0.0f; x < b.getWidth(); x += 3.0f)
        g.fillRect (x, 0.0f, 1.0f, b.getHeight());

    for (auto p : { juce::Point<float> { 6, 6 }, { b.getRight() - 6, 6 }, { 6, b.getBottom() - 6 }, { b.getRight() - 6, b.getBottom() - 6 } })
    {
        const auto r = juce::Rectangle<float> (7.0f, 7.0f).withCentre (p);
        g.setGradientFill (juce::ColourGradient (juce::Colour (0xff565b63), r.getX() + 2.5f, r.getY() + 2.5f, juce::Colour (0xff1d2025), r.getRight(), r.getBottom(), true));
        g.fillEllipse (r);
    }

    const auto head = L::find ("head");
    g.setColour (colours::groove);
    g.fillRect (0.0f, head.getBottom() - 1.0f, b.getWidth(), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.03f));
    g.fillRect (0.0f, head.getBottom(), b.getWidth(), 1.0f);

    // The displays and meters repaint 30 times a second and the panel paints
    // behind them each time: skip the sections they don't touch.
    auto needs = [&g] (const char* area) { return g.clipRegionIntersects (L::find (area).expanded (4.0f).getSmallestIntegerContainer()); };
    if (needs ("head"))
        paintBrand (g);
    if (needs ("deck"))
        paintDeck (g);
    if (needs ("upNote"))
    {
        const auto level = on (ids::levelOn) ? 1.0f : 0.45f;
        drawWrapped (g, L::find ("upNote").withHeight (40.0f), {}, fonts::legend (11.0f), {}, lastUpNote, fonts::legend (11.0f), colours::inkDim.withMultipliedAlpha (level), false);
    }
    if (needs ("drawer"))
        paintDrawer (g);

    // Bypassed: the whole panel greys a little, as on the mockup.
    if (on (ids::bypass))
    {
        g.setColour (juce::Colours::black.withAlpha (0.12f));
        g.fillAll();
    }
}

} // namespace ui

// ---------------------------------------------------------------- Editor

DynamiqEditor::DynamiqEditor (DynamiqProcessor& p)
    : AudioProcessorEditor (p), panel (p)
{
    addAndMakeVisible (panel);
    setResizable (true, true);
    if (auto* c = getConstrainer())
        c->setFixedAspectRatio ((double) designWidth / designHeight);
    setResizeLimits (designWidth / 2, designHeight / 2, designWidth * 3 / 2, designHeight * 3 / 2);
    setSize (designWidth * 9 / 10, designHeight * 9 / 10);
    startTimerHz (30);
}

DynamiqEditor::~DynamiqEditor()
{
    stopTimer();
}

void DynamiqEditor::paint (juce::Graphics& g)
{
    g.fillAll (ui::colours::room);
}

void DynamiqEditor::resized()
{
    const auto scale = (float) getWidth() / (float) designWidth;
    panel.setTransform (juce::AffineTransform::scale (scale));
}

} // namespace dmq
