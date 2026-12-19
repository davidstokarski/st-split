#pragma once
#include "../PluginProcessor.h"

/** ST Split's look inside the ST family: the neutral graphite of ST EQ and ST Sat, warm white for the low band and
    purple for the high one, smoked glass for everything that floats over the display. */
namespace stsplit::style
{
    /** Recolours the shared ST tokens. Called once from the processor constructor. */
    void applyTheme();

    /** Window backdrop: graphite, lighter at the top, with the header strip. Static (the editor renders it once per
        scale and adds a trace of noise so the long dark gradient shows no bands). */
    void paintBackdrop (juce::Graphics&, juce::Rectangle<float> window, float headerHeight);

    /** Footer strip: flat and dark with one hairline on top. */
    void paintTray (juce::Graphics&, juce::Rectangle<float> area);

    /** A softly lifted tab (buttons and small menus on the display). `lit` tints it in that colour (= on). */
    void paintTab (juce::Graphics&, juce::Rectangle<float>, float radius, float hover = 0.0f, juce::Colour lit = {}, float alpha = 1.0f);

    /** Small filled triangle pointing down: opens a menu. */
    void paintMenuArrow (juce::Graphics&, juce::Point<float> centre, juce::Colour, float width = 7.0f);

    // Inks and faces derived from the theme
    juce::Colour captionInk();   // control captions, selected values
    juce::Colour quietInk();     // secondary values, icons
    juce::Colour wellFill();     // sunken areas: search field, meters, the well of a dial

    juce::String ellipsis();

    /** 0..1 with soft ends. */
    inline float ease (float t) noexcept { t = juce::jlimit (0.0f, 1.0f, t); return t * t * (3.0f - 2.0f * t); }
}
