#include "Glass.h"

namespace stsplit
{

GlassPane::GlassPane (GlassBackground& b, float r, float s)
    : background (b), frost (b.getGlassScene(), [&b, s] (juce::Graphics& g, juce::Rectangle<int> area) { if (s <= 0.0f) b.paintGlassBackdrop (g, area); }),
      radius (r), shade (s)
{
    setInterceptsMouseClicks (false, false);
    frost.setRadius (radius);
    addAndMakeVisible (frost);
    if (shade > 0.0f)
    {
        seen = background.getGlassSceneVersion();
        frost.setBehindPainter ([this] (juce::Graphics& g)
        {
            auto& scene = background.getGlassScene();
            behind.draw (g, scene.getLocalArea (&frost, frost.getLocalBounds()), seen, [this, &scene] (juce::Graphics& small)
            {
                {
                    const juce::Graphics::ScopedSaveState state (small);
                    background.paintGlassBackdrop (small, small.getClipBounds());
                }
                scene.paint (small);
            });
        });
        clock.emplace (*this, [this] (double)
        {
            const int now = background.getGlassSceneVersion();
            if (now == seen) return;
            seen = now;
            frost.repaint();
        }, 20.0);
    }
}

void GlassPane::paintOverChildren (juce::Graphics& g)
{
    if (shade <= 0.0f) return;
    g.setColour (st::Theme::get().bg0.withAlpha (shade));
    g.fillRoundedRectangle (getLocalBounds().reduced (margin).toFloat().reduced (1.0f), radius - 1.0f);
}

} // namespace stsplit
