#pragma once
#include "Style.h"

namespace stsplit
{

/** What lies behind the glass: the display's live scene and the window backdrop under it. The editor implements it, so
    a pane finds it from anywhere inside the editor. */
struct GlassBackground
{
    virtual ~GlassBackground() = default;
    /** Component whose paint() draws the scene (it needn't be visible itself). */
    virtual juce::Component& getGlassScene() = 0;
    /** Draws the window backdrop below the scene, in the scene's coordinates. */
    virtual void paintGlassBackdrop (juce::Graphics&, juce::Rectangle<int> area) = 0;
};

/** The smoked, frosted glass under the plug-in racks, the band panel and the plug-in browser (st::FrostPane over the
    display's scene). Every pane in ST Split is one of these, so how glass looks is decided here and nowhere else.

    Place the glass itself with setGlassBounds(); the component is `margin` larger on every side for the shadow.
    Mouse-transparent. */
class GlassPane : public juce::Component, private juce::Timer
{
public:
    static constexpr int margin = st::FrostPane::margin;

    /** `shade` darkens the glass further (0..1): for large panes that carry a lot of text. What moves behind those is
        hardly seen, so their blur is refreshed at 20 Hz instead of every frame. */
    GlassPane (GlassBackground&, float radius, float shade = 0.0f);

    void setGlassBounds (juce::Rectangle<int> r) { setBounds (r.expanded (margin)); }
    juce::Rectangle<int> getGlassBounds() const { return getBounds().reduced (margin); }

    void paintOverChildren (juce::Graphics&) override;
    void resized() override { frost.setBounds (getLocalBounds()); }
    bool hitTest (int, int) override { return false; }

private:
    st::FrostPane frost;
    const float radius, shade;
    void timerCallback() override { frost.repaint(); }
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlassPane)
};

} // namespace stsplit
