#pragma once
#include <st_shell/st_shell.h>

/** Lines y = f(x) drawn straight into an image, column by column. For curves as wide as the window this costs a small
    part of stroking a path, and every column can have its own colour and every row its own fade. The images are
    premultiplied ARGB in JUCE's pixel layout. */
namespace stsplit::raster
{

inline juce::PixelARGB& pixel (juce::Image::BitmapData& bd, int x, int y) noexcept
{
    return *reinterpret_cast<juce::PixelARGB*> (bd.getPixelPointer (x, y));
}

/** Colour at alpha `a` over a premultiplied pixel. */
inline void blend (juce::PixelARGB& p, float r, float g, float b, float a) noexcept
{
    const float keep = 1.0f - a;
    auto mix = [keep] (juce::uint8 old, float add) { return (juce::uint8) juce::jmin (255.0f, (float) old * keep + add * 255.0f + 0.5f); };
    p.setARGB (mix (p.getAlpha(), a), mix (p.getRed(), r * a), mix (p.getGreen(), g * a), mix (p.getBlue(), b * a));
}

/** `y` (pixels) has a value per column; `width` in pixels. colourAt (x, r, g, b, a) sets the column's colour,
    fadeAt (y) returns a factor for the row's alpha. */
template <typename ColourAt, typename FadeAt>
void strokeColumns (juce::Image::BitmapData& bd, const std::vector<float>& y, float width, ColourAt&& colourAt, FadeAt&& fadeAt)
{
    const int w = juce::jmin (bd.width, (int) y.size()), h = bd.height;
    const float half = 0.5f * width;
    for (int x = 0; x < w; ++x)
    {
        float r, g, b, a;
        colourAt (x, r, g, b, a);
        if (a < 0.004f) continue;
        const float yc = y[(size_t) x], slope = 0.5f * (y[(size_t) juce::jmin (w - 1, x + 1)] - y[(size_t) juce::jmax (0, x - 1)]);
        const float stretch = std::sqrt (1.0f + slope * slope), reach = (half + 0.5f) * stretch;
        const int y0 = juce::jmax (0, (int) std::floor (yc - reach - 0.5f)), y1 = juce::jmin (h - 1, (int) std::ceil (yc + reach - 0.5f));
        for (int yy = y0; yy <= y1; ++yy)
        {
            const float cover = juce::jlimit (0.0f, juce::jmin (1.0f, 2.0f * half), half + 0.5f - std::abs ((float) yy + 0.5f - yc) / stretch);
            if (cover > 0.0f) blend (pixel (bd, x, yy), r, g, b, a * cover * fadeAt ((float) yy));
        }
    }
}

} // namespace stsplit::raster
