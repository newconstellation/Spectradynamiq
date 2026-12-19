#include "PresetManager.h"

#include "Parameters.h"

namespace dmq
{

namespace
{
    const juce::Identifier presetNameProp { "presetName" }, presetGroupProp { "presetGroup" }, presetUserProp { "presetUser" };
    constexpr auto fileExtension = ".dmqpreset";

    bool isSessionSetting (const juce::String& id)
    {
        // Monitoring and session settings stay out of presets and A/B.
        return id == ids::bypass || id == ids::oversampling || id == ids::sidechainListen;
    }

    using Overrides = std::vector<std::pair<const char*, float>>;
}

PresetManager::PresetManager (juce::AudioProcessorValueTreeState& state)
    : apvts (state)
{
    for (auto* p : apvts.processor.getParameters())
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
            if (! isSessionSetting (ranged->getParameterID()))
                params.push_back (ranged);

    // Factory presets are changes from the parameter defaults ("Init"),
    // from the mockup's list, voiced for the Dynamic engine.
    const Overrides glueAndSheen { { "s1_thr", -18 }, { "s1_asym", 20 }, { "s2_thr", -10 }, { "air", 45 } };
    const Overrides cleanMaster { { "s1_thr", -16 }, { "s1_ratio", 1.5f }, { "s1_char", 0 }, { "s1_drive", 0 },
                                  { "s2_thr", -6 }, { "s2_atk", 10 }, { "s2_rel", 180 }, { "weight", 0 }, { "air", 0 } };
    const Overrides ironWeight { { "s1_thr", -20 }, { "s1_char", 3 }, { "s1_drive", 9 }, { "s2_thr", -8 }, { "s2_char", 2 },
                                 { "s2_drive", 4 }, { "s2_asym", 30 }, { "sc_hpf", 70 }, { "weight", 50 } };
    const Overrides wideMsPolish { { "proc", 1 }, { "link", 40 }, { "s1_thr", -22 }, { "s1_drive", 5 }, { "s1_side", 3 },
                                   { "s2_thr", -9 }, { "s2_side", 3 }, { "sc_hpf", 110 }, { "air", 50 } };
    const Overrides twoWayLeveller { { "s1_thr", -14 }, { "s1_ratio", 1.8f }, { "s1_below", -22 }, { "s1_lift", 50 }, { "s1_range", 4 },
                                     { "s1_floor", -50 }, { "s1_drive", 4 }, { "s1_max", 4 }, { "s2_thr", -7 }, { "sc_hpf", 80 } };
    const Overrides tapeBus { { "s1_thr", -22 }, { "s1_drive", 12 }, { "s1_asym", 30 }, { "s2_thr", -7 }, { "s2_char", 4 }, { "s2_drive", 3 } };
    const Overrides drumCrush { { "s1_on", 0 }, { "s2_thr", -26 }, { "s2_ratio", 12 }, { "s2_atk", 0.3f }, { "s2_rel", 70 }, { "s2_knee", 0 },
                                { "s2_char", 4 }, { "s2_drive", 14 }, { "mix", 40 }, { "makeup", 8 }, { "auto_mu", 0 } };
    const Overrides vocalLeveller { { "s1_thr", -28 }, { "s1_ratio", 3 }, { "s1_below", -36 }, { "s1_lift", 60 }, { "s1_range", 8 },
                                    { "s1_floor", -58 }, { "s1_char", 2 }, { "s1_drive", 7 }, { "s1_asym", 50 }, { "s2_thr", -12 },
                                    { "s2_ratio", 6 }, { "s2_atk", 1 }, { "s2_rel", 80 }, { "sc_hpf", 120 } };

    factory = {
        { "Glue & Sheen", "Mastering", fromOverrides (glueAndSheen) },
        { "Clean Master", "Mastering", fromOverrides (cleanMaster) },
        { "Iron Weight", "Mastering", fromOverrides (ironWeight) },
        { juce::String (juce::CharPointer_UTF8 ("Wide M\xc2\xb7S Polish")), "Mastering", fromOverrides (wideMsPolish) },
        { "Two-Way Leveller", "Mastering", fromOverrides (twoWayLeveller) },
        { "Tape Bus", "Mix Bus", fromOverrides (tapeBus) },
        { "Drum Crush (Parallel)", "Mix Bus", fromOverrides (drumCrush) },
        { "Vocal Leveller", "Vocals", fromOverrides (vocalLeveller) },
        { "Init", "Utility", fromOverrides ({}) },
    };

    base = capture();
    if (! apvts.state.hasProperty (presetNameProp))
        setCurrent ("Init", "Utility", false, base);
}

PresetManager::Snapshot PresetManager::capture() const
{
    Snapshot s;
    s.reserve (params.size());
    for (auto* p : params)
        s.push_back (p->convertFrom0to1 (p->getValue()));
    return s;
}

void PresetManager::apply (const Snapshot& values)
{
    jassert (values.size() == params.size());
    for (size_t i = 0; i < params.size() && i < values.size(); ++i)
    {
        auto* p = params[i];
        const auto normalised = p->convertTo0to1 (values[i]);
        if (std::abs (normalised - p->getValue()) < 1.0e-6f)
            continue;
        p->beginChangeGesture();
        p->setValueNotifyingHost (normalised);
        p->endChangeGesture();
    }
}

PresetManager::Snapshot PresetManager::fromOverrides (const Overrides& overrides) const
{
    Snapshot s;
    s.reserve (params.size());
    for (auto* p : params)
        s.push_back (p->convertFrom0to1 (p->getDefaultValue()));

    for (const auto& [id, value] : overrides)
    {
        bool found = false;
        for (size_t i = 0; i < params.size(); ++i)
            if (params[i]->getParameterID() == id)
            {
                s[i] = value;
                found = true;
            }
        juce::ignoreUnused (found);
        jassert (found || juce::String (id) == "drv_character");  // a typo in a factory preset
    }
    return s;
}

std::vector<PresetManager::Preset> PresetManager::getPresets() const
{
    std::vector<Preset> list;
    for (const auto& f : factory)
        list.push_back ({ f.name, f.group, false, {} });

    auto files = getUserDirectory().findChildFiles (juce::File::findFiles, false, juce::String ("*") + fileExtension);
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
               { return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension()) < 0; });
    for (const auto& file : files)
        list.push_back ({ file.getFileNameWithoutExtension(), "User", true, file });
    return list;
}

void PresetManager::load (const Preset& preset)
{
    if (preset.user)
    {
        if (auto values = readFile (preset.file))
        {
            apply (*values);
            setCurrent (preset.name, "User", true, *values);
        }
        return;
    }

    for (const auto& f : factory)
        if (f.name == preset.name)
        {
            apply (f.values);
            setCurrent (f.name, f.group, false, f.values);
            return;
        }
}

void PresetManager::step (int delta)
{
    const auto list = getPresets();
    if (list.empty())
        return;

    int index = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].name == getCurrentName() && list[i].group == getCurrentGroup())
            index = static_cast<int> (i);

    const auto size = static_cast<int> (list.size());
    load (list[static_cast<size_t> (((index + delta) % size + size) % size)]);
}

bool PresetManager::saveUser (const juce::String& rawName)
{
    const auto name = juce::File::createLegalFileName (rawName.trim());
    if (name.isEmpty())
        return false;

    auto dir = getUserDirectory();
    if (! dir.createDirectory())
        return false;

    juce::XmlElement xml ("SpectraDynamiqPreset");
    xml.setAttribute ("name", name);
    xml.setAttribute ("version", 1);
    const auto values = capture();
    for (size_t i = 0; i < params.size(); ++i)
    {
        auto* e = xml.createNewChildElement ("PARAM");
        e->setAttribute ("id", params[i]->getParameterID());
        e->setAttribute ("value", values[i]);
    }

    if (! xml.writeTo (dir.getChildFile (name + fileExtension)))
        return false;

    setCurrent (name, "User", true, values);
    return true;
}

bool PresetManager::deleteUser (const Preset& preset)
{
    if (! preset.user || ! preset.file.deleteFile())
        return false;
    if (currentUser && getCurrentName() == preset.name)
        setCurrent (preset.name, "User", false, base);  // keep the settings, drop the link to the file
    return true;
}

std::optional<PresetManager::Snapshot> PresetManager::readFile (const juce::File& file) const
{
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("SpectraDynamiqPreset"))
        return std::nullopt;

    // Start from the defaults, so a preset saved before a parameter existed still loads.
    auto values = fromOverrides ({});
    for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
    {
        const auto id = e->getStringAttribute ("id");
        for (size_t i = 0; i < params.size(); ++i)
            if (params[i]->getParameterID() == id)
                values[i] = params[i]->getNormalisableRange().snapToLegalValue (static_cast<float> (e->getDoubleAttribute ("value")));
    }

    return values;
}

void PresetManager::setCurrent (const juce::String& name, const juce::String& group, bool user, const Snapshot& newBase)
{
    base = newBase;
    currentUser = user;
    apvts.state.setProperty (presetNameProp, name, nullptr);
    apvts.state.setProperty (presetGroupProp, group, nullptr);
    apvts.state.setProperty (presetUserProp, user, nullptr);
}

juce::String PresetManager::getCurrentName() const  { return apvts.state.getProperty (presetNameProp, "Init").toString(); }
juce::String PresetManager::getCurrentGroup() const { return apvts.state.getProperty (presetGroupProp, "Utility").toString(); }

bool PresetManager::isModified() const
{
    const auto now = capture();
    if (now.size() != base.size())
        return true;
    for (size_t i = 0; i < now.size(); ++i)
        if (std::abs (now[i] - base[i]) > 1.0e-4f * juce::jmax (1.0f, std::abs (base[i])))
            return true;
    return false;
}

void PresetManager::switchToSlot (int slot)
{
    slot = juce::jlimit (0, 1, slot);
    if (slot == activeSlot)
        return;

    const Slot current { capture(), base, getCurrentName(), getCurrentGroup(), currentUser };
    slots[static_cast<size_t> (activeSlot)] = current;
    auto& target = slots[static_cast<size_t> (slot)];
    if (! target.has_value())
        target = current;

    activeSlot = slot;
    apply (target->values);
    setCurrent (target->name, target->group, target->user, target->base);
}

void PresetManager::copyActiveToOther()
{
    slots[static_cast<size_t> (1 - activeSlot)] = Slot { capture(), base, getCurrentName(), getCurrentGroup(), currentUser };
}

juce::File PresetManager::getUserDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
#if JUCE_MAC
        .getChildFile ("Application Support")
#endif
        .getChildFile ("SPECTRA").getChildFile ("SPECTRA DYNAMIQ").getChildFile ("Presets");
}

} // namespace dmq
