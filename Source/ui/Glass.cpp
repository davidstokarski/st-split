#include "Glass.h"

namespace stsplit
{

GlassPane::GlassPane (GlassBackground& b, float r, float s)
    : frost (b.getGlassScene(), [&b] (juce::Graphics& g, juce::Rectangle<int> area) { b.paintGlassBackdrop (g, area); }),
      radius (r), shade (s)
{
    setInterceptsMouseClicks (false, false);
    frost.setRadius (radius);
    addAndMakeVisible (frost);
    if (shade > 0.0f)
    {
        frost.setBufferedToImage (true);
        startTimerHz (20);
    }
}

void GlassPane::paintOverChildren (juce::Graphics& g)
{
    if (shade <= 0.0f) return;
    g.setColour (st::Theme::get().bg0.withAlpha (shade));
    g.fillRoundedRectangle (getLocalBounds().reduced (margin).toFloat().reduced (1.0f), radius - 1.0f);
}

} // namespace stsplit
