#pragma once
#include "Style.h"

namespace stsplit
{

/** Something behind the glass that stands still, kept in the few pixels st::FrostPane renders of it (a quarter of the
    resolution, on the same grid of whole pixels), so that a pane renewing its blur only has to copy them. */
class GlassPicture
{
public:
    /** Draws what `paint` draws inside `area` (coordinates of the scene) into the Graphics of a FrostPane. It is painted again
        when `version` is another number. */
    template <typename Paint>
    void draw (juce::Graphics& g, juce::Rectangle<int> area, int version, Paint&& paint)
    {
        const float windowScale = g.getInternalContext().getPhysicalPixelScaleFactor();
        const auto grid = juce::Rectangle<int>::leftTopRightBottom (area.getX() & ~(down - 1), area.getY() & ~(down - 1),
                                                                    (area.getRight() + down - 1) & ~(down - 1), (area.getBottom() + down - 1) & ~(down - 1));
        if (grid.isEmpty()) return;
        if (image.isNull() || version != shown || grid != kept || std::abs (windowScale - madeFor) > 0.001f)
        {
            if (image.isNull() || grid.getWidth() != kept.getWidth() || grid.getHeight() != kept.getHeight())
                image = juce::Image (juce::Image::ARGB, grid.getWidth() / down, grid.getHeight() / down, true, juce::SoftwareImageType());
            else
                image.clear (image.getBounds());
            shown = version;
            kept = grid;
            madeFor = windowScale;
            Context context (image, windowScale);
            juce::Graphics small (context);
            small.addTransform (juce::AffineTransform::translation (-grid.getPosition().toFloat()).scaled (1.0f / (float) down));
            small.reduceClipRegion (grid);
            paint (small);
        }
        g.setOpacity (1.0f);
        g.drawImageTransformed (image, juce::AffineTransform::scale ((float) down).translated (grid.getPosition().toFloat()));
    }

private:
    static constexpr int down = 4;
    /** Small, but reports the window's pixel scale: what keeps images for that scale uses those it has (as FrostPane's does). */
    struct Context : juce::LowLevelGraphicsSoftwareRenderer
    {
        Context (const juce::Image& im, float s) : juce::LowLevelGraphicsSoftwareRenderer (im), reported (s) {}
        float getPhysicalPixelScaleFactor() const override { return reported; }
        const float reported;
    };
    juce::Image image;
    juce::Rectangle<int> kept;
    int shown = 0;
    float madeFor = 0.0f;
};

/** What lies behind the glass: the display's live scene and the window backdrop under it. The editor implements it, so
    a pane finds it from anywhere inside the editor. */
struct GlassBackground
{
    virtual ~GlassBackground() = default;
    /** Component whose paint() draws the scene (it needn't be visible itself). */
    virtual juce::Component& getGlassScene() = 0;
    /** Another number whenever the scene looks different. */
    virtual int getGlassSceneVersion() const = 0;
    /** Draws the window backdrop below the scene, in the scene's coordinates. */
    virtual void paintGlassBackdrop (juce::Graphics&, juce::Rectangle<int> area) = 0;
};

/** The smoked, frosted glass under the plug-in racks, the band panel and the plug-in browser (st::FrostPane over the
    display's scene). Every pane in ST Split is one of these, so how glass looks is decided here and nowhere else.

    Place the glass itself with setGlassBounds(); the component is `margin` larger on every side for the shadow.
    Mouse-transparent. */
class GlassPane : public juce::Component
{
public:
    static constexpr int margin = st::FrostPane::margin;

    /** `shade` darkens the glass further (0..1): for large panes that carry a lot of text. What moves behind those is
        hardly seen, so their blur is refreshed at 20 Hz instead of every frame, and only if something has moved. */
    GlassPane (GlassBackground&, float radius, float shade = 0.0f);

    void setGlassBounds (juce::Rectangle<int> r) { setBounds (r.expanded (margin)); }
    juce::Rectangle<int> getGlassBounds() const { return getBounds().reduced (margin); }

    void paintOverChildren (juce::Graphics&) override;
    void resized() override { frost.setBounds (getLocalBounds()); }
    bool hitTest (int, int) override { return false; }

private:
    GlassBackground& background;
    st::FrostPane frost;
    const float radius, shade;
    // with `shade`: what the pane looks at, and the version of the scene that is
    GlassPicture behind;
    int seen = 0;
    std::optional<st::FrameClock> clock;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlassPane)
};

} // namespace stsplit
