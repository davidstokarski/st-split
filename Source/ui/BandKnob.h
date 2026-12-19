#pragma once
#include "Style.h"

namespace stsplit
{

/** A band panel knob: st::Knob's gestures (drag, fine drag, wheel, reset, typed value, host menu) with the family's
    glass face and the value written inside it.

    arc   = thin open outline with the value arc just inside it (Mix)
    ticks = a ring of 57 ticks in a dark well, lit up to the value, with a white mark at it; the middle of the range
            points straight up (Level: 0 dB) */
class BandKnob : public st::Knob
{
public:
    enum class Style { arc, ticks };
    BandKnob (juce::RangedAudioParameter&, juce::UndoManager*, const juce::String& caption, Style, juce::Colour,
              const juce::String& unit, std::function<juce::String (float plain)> format);

    /** Where the dial's centre sits (local coordinates); the caption takes the bottom 20 px. */
    void setDialCentre (juce::Point<float> c) { centre = c; repaint(); }

    void paint (juce::Graphics&) override;

private:
    const juce::String caption, unit;
    const Style style;
    const juce::Colour colour;
    std::function<juce::String (float)> format;
    juce::Point<float> centre;
};

/** The band's power button: a lifted tab lit in the band's colour while the band's plug-ins run. */
class PowerTab : public st::ToggleChip
{
public:
    PowerTab (juce::RangedAudioParameter& bypass, juce::UndoManager*, juce::Colour);
    void paint (juce::Graphics&) override;

private:
    const juce::Colour colour;
};

} // namespace stsplit
