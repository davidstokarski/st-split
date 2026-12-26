#pragma once
#include <st_shell/st_shell.h>

namespace stsplit
{

/** Keeps a component and its children as a picture until one of them repaints, like setBufferedToImage (true), but with the
    picture's pixels exactly on the window's: text stays as crisp as if it were painted directly, also in a window whose
    size puts the component between two pixels.

        component.setCachedComponentImage (new WindowPicture (component)); */
class WindowPicture : public juce::CachedComponentImage
{
public:
    explicit WindowPicture (juce::Component& c) : owner (c) {}

    void paint (juce::Graphics& g) override
    {
        const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
        const auto* top = owner.getTopLevelComponent();
        const auto origin = top->getLocalPoint (&owner, juce::Point<float>());
        const float perUnit = top->getLocalPoint (&owner, juce::Point<float> (100.0f, 0.0f)).getDistanceFrom (origin) / 100.0f;
        const auto pixel = perUnit > 0.0f ? origin * (scale / perUnit) : juce::Point<float>();
        // how far into a pixel of the window the corner lies
        auto within = [] (float v) { const float f = v - std::floor (v); return f > 0.99f ? 0.0f : f; };
        const juce::Point<float> now (within (pixel.x), within (pixel.y));
        const int w = (int) std::ceil ((float) owner.getWidth() * scale + now.x), h = (int) std::ceil ((float) owner.getHeight() * scale + now.y);
        if (w <= 0 || h <= 0) return;

        if (image.getWidth() != w || image.getHeight() != h || std::abs (scale - madeFor) > 0.001f || now.getDistanceFrom (offset) > 0.02f)
        {
            image = juce::Image (juce::Image::ARGB, w, h, true, *g.getInternalContext().getPreferredImageTypeForTemporaryImages());
            image.setBackupEnabled (false);
            madeFor = scale;
            offset = now;
            stale = owner.getLocalBounds();
        }
        // a graphics device that has gone away took the picture with it
        if (auto data = image.getPixelData())
            if (auto* backup = data->getBackupExtensions(); backup != nullptr && backup->needsBackup() && ! backup->canBackup())
                stale = owner.getLocalBounds();
        if (! stale.isEmpty())
        {
            // a part can only be renewed on its own if its edges fall between pixels
            if (std::abs (scale - std::round (scale)) > 0.001f || ! offset.isOrigin()) stale = owner.getLocalBounds();
            juce::Graphics p (image);
            p.addTransform (juce::AffineTransform::scale (scale).translated (offset));
            if (p.reduceClipRegion (stale))
            {
                p.getInternalContext().setFill (juce::Colours::transparentBlack);
                p.getInternalContext().fillRect (stale, true);
                p.getInternalContext().setFill (juce::Colours::black);
                owner.paintEntireComponent (p, true);
            }
            stale = {};
        }
        g.setOpacity (owner.getAlpha());
        g.drawImageTransformed (image, juce::AffineTransform::translation (-offset.x, -offset.y).scaled (1.0f / scale));
    }

    bool invalidateAll() override                                 { stale = owner.getLocalBounds(); return true; }
    bool invalidate (const juce::Rectangle<int>& area) override   { stale = stale.getUnion (area); return true; }
    void releaseResources() override                              { image = {}; }

private:
    juce::Component& owner;
    juce::Image image;
    juce::Rectangle<int> stale;
    juce::Point<float> offset;
    float madeFor = 0.0f;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WindowPicture)
};

} // namespace stsplit
