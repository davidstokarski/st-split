// The analyser picture written the plain way: every pixel of every row worked out on its own, in floating point. What
// Source/ui/SpectrumRaster.cpp draws with a fraction of the work has to look exactly like this (tests/DisplayTests.cpp).
#pragma once
#include "ui/ChangesAnalyzer.h"
#include "ui/SpectrumRaster.h"
#include "ui/Style.h"

namespace stsplit::plain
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


class SpectrumRaster
{
public:
    using Look = stsplit::SpectrumRaster::Look;

    /** The picture covers `area` (component coordinates): 0 dB at its top, `floorDb` at its bottom, loHz to hiHz. */
    void setGeometry (juce::Rectangle<float> area, float loHz, float hiHz, float floorDb);
    void markDirty() noexcept { dirty = true; }

    /** Levels hold ChangesAnalyzer::numPoints points. `changed`: compare `level` with it. `ghost`: faint extra line. */
    void draw (juce::Graphics&, const Look&, const std::vector<float>& level, const std::vector<float>* changed, const std::vector<float>* ghost);

private:
    juce::Rectangle<float> area;
    float loHz = 20.0f, hiHz = 20000.0f, floorDb = -84.0f, scale = 0.0f;
    bool dirty = true;
    juce::Image image;

    struct Column { int point; float w0, w1, w2; };
    std::vector<Column> columns;
    std::vector<float> in, out, upper, lower, softUpper, softLower, between, red, green, blue, added, removed, line;

    void prepare (float newScale);
    void render (const Look&, const std::vector<float>& level, const std::vector<float>* changed, const std::vector<float>* ghost);
    void sample (const std::vector<float>& db, std::vector<float>& y) const;
    void colourColumns (const Look&);
    void glow (juce::Image::BitmapData&) const;
    void dots (juce::Image::BitmapData&) const;
    template <typename ColourAt> void stroke (juce::Image::BitmapData&, const std::vector<float>& y, float width, ColourAt&&) const;
    float fadeAt (float y) const noexcept;
};

namespace
{
    constexpr float blendWidth = 21.0f;    // the bands' colours mix over this distance either side of a split

}

inline void SpectrumRaster::setGeometry (juce::Rectangle<float> a, float lo, float hi, float floor)
{
    if (a == area && juce::approximatelyEqual (lo, loHz) && juce::approximatelyEqual (hi, hiHz) && juce::approximatelyEqual (floor, floorDb)) return;
    area = a;
    loHz = lo;
    hiHz = hi;
    floorDb = floor;
    scale = 0.0f;
}

inline void SpectrumRaster::prepare (float newScale)
{
    scale = newScale;
    const int w = juce::jmax (1, juce::roundToInt (area.getWidth() * scale)), h = juce::jmax (1, juce::roundToInt (area.getHeight() * scale));
    image = juce::Image (juce::Image::ARGB, w, h, false);
    columns.resize ((size_t) w);
    for (auto* v : { &in, &out, &upper, &lower, &softUpper, &softLower, &between, &red, &green, &blue, &added, &removed, &line })
        v->assign ((size_t) w, 0.0f);

    constexpr int n = ChangesAnalyzer::numPoints;
    auto pointFor = [] (float hz) { return (float) (n - 1) * std::log (hz / ChangesAnalyzer::minHz) / std::log (ChangesAnalyzer::maxHz / ChangesAnalyzer::minHz); };
    const float p0 = pointFor (loHz), p1 = pointFor (hiHz);
    for (int x = 0; x < w; ++x)
    {
        // quadratic B-spline through the points: the soft line st::SpectrumAnalyzer::createPath draws
        const float p = juce::jlimit (1.0f, (float) n - 2.001f, p0 + (p1 - p0) * ((float) x + 0.5f) / (float) w);
        const int c = (int) (p + 0.5f);
        const float t = p - (float) c;
        columns[(size_t) x] = { c, 0.5f * juce::square (0.5f - t), 0.75f - t * t, 0.5f * juce::square (0.5f + t) };
    }
    dirty = true;
}

inline void SpectrumRaster::sample (const std::vector<float>& db, std::vector<float>& y) const
{
    const float perDb = (float) image.getHeight() / floorDb, lowest = floorDb - 8.0f;
    for (size_t x = 0; x < columns.size(); ++x)
    {
        const auto& c = columns[x];
        auto at = [&] (int i) { return juce::jlimit (lowest, 0.0f, db[(size_t) i]); };
        y[x] = (c.w0 * at (c.point - 1) + c.w1 * at (c.point) + c.w2 * at (c.point + 1)) * perDb;
    }
}

inline float SpectrumRaster::fadeAt (float y) const noexcept
{
    // full down to about three quarters, gone just below the floor
    return juce::jlimit (0.0f, 1.0f, (1.012f - y / (float) image.getHeight()) / 0.266f);
}

inline void SpectrumRaster::colourColumns (const Look& look)
{
    const int w = image.getWidth();
    for (int x = 0; x < w; ++x)
    {
        const float at = area.getX() + ((float) x + 0.5f) / scale;
        auto c = look.bands[0];
        float s = look.strength[0];
        for (int i = 0; i < look.numBands - 1; ++i)
        {
            const float k = juce::jlimit (0.0f, 1.0f, (at - look.splits[(size_t) i] + blendWidth) / (2.0f * blendWidth));
            if (k <= 0.0f) break;
            c = c.interpolatedWith (look.bands[(size_t) i + 1], k);
            s += (look.strength[(size_t) i + 1] - s) * k;
        }
        const auto i = (size_t) x;
        red[i] = c.getFloatRed();
        green[i] = c.getFloatGreen();
        blue[i] = c.getFloatBlue();
        // how clearly something was added (or removed) here: both appear only once they can be seen
        const float d = (in[i] - out[i]) / scale;
        added[i] = s * style::ease ((d - 0.4f) / 2.4f);
        removed[i] = s * style::ease ((-d - 0.6f) / 2.8f);
        between[i] = d > 0.0f ? 0.6f * s : 0.09f * s;
    }
}

template <typename ColourAt>
void SpectrumRaster::stroke (juce::Image::BitmapData& bd, const std::vector<float>& y, float width, ColourAt&& colourAt) const
{
    strokeColumns (bd, y, width * scale, colourAt, [this] (float row) { return fadeAt (row); });
}

/** A faint halo above the line of what was added. */
inline void SpectrumRaster::glow (juce::Image::BitmapData& bd) const
{
    const int w = bd.width, h = bd.height;
    const int wide = juce::jmax (1, juce::roundToInt (3.0f * scale));
    const float reach = 15.0f * scale;
    for (int x = 0; x < w; ++x)
    {
        const auto i = (size_t) x;
        if (added[i] < 0.02f) continue;
        const float slope = (out[(size_t) juce::jmin (w - 1, x + wide)] - out[(size_t) juce::jmax (0, x - wide)]) / (2.0f * (float) wide);
        const float flat = 1.0f / std::sqrt (1.0f + slope * slope), span = juce::jmin (reach / flat, 4.0f * reach);
        const int y1 = juce::jmin (h - 1, (int) out[i]), y0 = juce::jmax (0, (int) (out[i] - span));
        for (int y = y0; y <= y1; ++y)
        {
            const float d = (out[i] - (float) y) * flat / reach, f = juce::jmax (0.0f, 1.0f - d);
            blend (pixel (bd, x, y), red[i], green[i], blue[i], 0.09f * added[i] * f * f * fadeAt ((float) y));
        }
    }
}

/** The outline of what was removed, in dots. They sit on a fixed grid, by x where the line is flat and by y where it
    is steep, so they stay put while the line moves instead of crawling along it. */
inline void SpectrumRaster::dots (juce::Image::BitmapData& bd) const
{
    const int w = bd.width, h = bd.height;
    const float pitch = 4.2f * scale, r = 0.74f * scale;
    juce::Point<float> last (-100.0f, 0.0f);

    auto dot = [&] (float cx, float cy)
    {
        if (last.getDistanceFrom ({ cx, cy }) < 0.72f * pitch) return;
        last = { cx, cy };
        const auto i = (size_t) juce::jlimit (0, w - 1, (int) cx);
        const float a = 0.85f * removed[i] * fadeAt (cy);
        if (a < 0.01f) return;
        const int x0 = juce::jmax (0, (int) std::floor (cx - r - 1.0f)), x1 = juce::jmin (w - 1, (int) std::ceil (cx + r + 1.0f));
        const int y0 = juce::jmax (0, (int) std::floor (cy - r - 1.0f)), y1 = juce::jmin (h - 1, (int) std::ceil (cy + r + 1.0f));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
            {
                const float cover = juce::jlimit (0.0f, 1.0f, r + 0.5f - juce::Point<float> ((float) x + 0.5f, (float) y + 0.5f).getDistanceFrom ({ cx, cy }));
                if (cover > 0.0f) blend (pixel (bd, x, y), red[i], green[i], blue[i], a * cover);
            }
    };

    for (int x = 1; x < w; ++x)
    {
        const auto i = (size_t) x;
        if (removed[i] < 0.01f && removed[i - 1] < 0.01f) continue;
        const float y0 = in[i - 1], y1 = in[i], xa = (float) x - 0.5f;
        if (std::abs (y1 - y0) <= 1.0f)
        {
            const float k = std::floor ((xa + 1.0f) / pitch) * pitch;
            if (k > xa) dot (k, y0 + (y1 - y0) * (k - xa));
        }
        else if (y1 > y0)
            for (float k = std::ceil (y0 / pitch) * pitch; k < y1; k += pitch) dot (xa + (k - y0) / (y1 - y0), k);
        else
            for (float k = std::floor (y0 / pitch) * pitch; k > y1; k -= pitch) dot (xa + (k - y0) / (y1 - y0), k);
    }
}

inline void SpectrumRaster::render (const Look& look, const std::vector<float>& level, const std::vector<float>* changed, const std::vector<float>* ghost)
{
    const int w = image.getWidth(), h = image.getHeight();
    const auto n = (size_t) w;
    sample (level, in);
    if (changed != nullptr)
    {
        sample (*changed, out);
        colourColumns (look);
        for (size_t x = 0; x < n; ++x) { upper[x] = juce::jmin (in[x], out[x]); lower[x] = juce::jmax (in[x], out[x]); }
    }
    else
    {
        upper = in;
        lower = in;
        std::fill (between.begin(), between.end(), 0.0f);
    }

    // a steep edge crosses several rows within one column: spread it over as many
    auto softness = [w] (const std::vector<float>& y, std::vector<float>& soft)
    {
        for (int x = 0; x < w; ++x)
            soft[(size_t) x] = 1.0f / juce::jmax (1.0f, 0.5f * std::abs (y[(size_t) juce::jmin (w - 1, x + 1)] - y[(size_t) juce::jmax (0, x - 1)]));
    };
    softness (upper, softUpper);
    softness (lower, softLower);

    juce::Image::BitmapData bd (image, juce::Image::BitmapData::readWrite);
    const int first = juce::jlimit (0, h, (int) std::floor (*std::min_element (upper.begin(), upper.end())) - 4);
    for (int y = 0; y < first; ++y) juce::zeromem (bd.getLinePointer (y), (size_t) (w * bd.pixelStride));

    const float bodyRed = look.body.getFloatRed(), bodyGreen = look.body.getFloatGreen(), bodyBlue = look.body.getFloatBlue();
    for (int y = first; y < h; ++y)
    {
        const float fade = 255.0f * fadeAt ((float) y), yy = (float) y + 0.5f;
        const float bodyAlpha = fade * juce::jmap (juce::jlimit (0.0f, 1.0f, ((float) y / (float) h - 0.33f) / 0.67f), 0.32f, 0.08f);   // thins out downwards
        auto* px = reinterpret_cast<juce::uint32*> (bd.getLinePointer (y));
        const float *t = upper.data(), *b = lower.data(), *su = softUpper.data(), *sl = softLower.data();
        const float *fill = between.data(), *r = red.data(), *g = green.data(), *bl = blue.data();
        for (int x = 0; x < w; ++x)
        {
            const float ct = juce::jmin (1.0f, juce::jmax (0.0f, (yy - t[x]) * su[x] + 0.5f));
            const float cb = juce::jmin (1.0f, juce::jmax (0.0f, (yy - b[x]) * sl[x] + 0.5f));
            const float ca = juce::jmax (0.0f, ct - cb) * fade * fill[x], ba = cb * bodyAlpha;
            // premultiplied 0xAARRGGBB, JUCE's pixel layout on macOS and Windows
            px[x] = ((juce::uint32) (int) (ca + ba + 0.5f) << 24)
                  | ((juce::uint32) (int) (ca * r[x] + ba * bodyRed + 0.5f) << 16)
                  | ((juce::uint32) (int) (ca * g[x] + ba * bodyGreen + 0.5f) << 8)
                  |  (juce::uint32) (int) (ca * bl[x] + ba * bodyBlue + 0.5f);
        }
    }

    const float lr = look.line.getFloatRed(), lg = look.line.getFloatGreen(), lb = look.line.getFloatBlue();
    auto grey = [&] (float alpha) { return [=] (int, float& r, float& g, float& b, float& a) { r = lr; g = lg; b = lb; a = alpha; }; };
    if (changed != nullptr) glow (bd);

    // the body's edge, and under it a few threads: the same line, each a little lower and flatter
    static constexpr float threads[] = { 0.22f, 0.16f, 0.11f, 0.07f };
    for (int k = 0; k < 4; ++k)
    {
        const float squash = 1.0f - 0.05f * (float) (k + 1), drop = 7.2f * scale * (float) (k + 1);
        for (size_t x = 0; x < n; ++x) line[x] = (float) h - ((float) h - lower[x]) * squash + drop;
        stroke (bd, line, 0.8f, grey (threads[k]));
    }
    stroke (bd, lower, 0.9f, grey (changed != nullptr ? 0.5f : 0.62f));

    if (ghost != nullptr)
    {
        sample (*ghost, line);
        stroke (bd, line, 0.9f, grey (0.34f));
    }
    if (changed != nullptr)
    {
        stroke (bd, out, 1.36f, [this] (int x, float& r, float& g, float& b, float& a) { const auto i = (size_t) x; r = red[i]; g = green[i]; b = blue[i]; a = added[i]; });
        dots (bd);
    }
}

inline void SpectrumRaster::draw (juce::Graphics& g, const Look& look, const std::vector<float>& level, const std::vector<float>* changed, const std::vector<float>* ghost)
{
    if (area.isEmpty() || level.size() != (size_t) ChangesAnalyzer::numPoints) return;
    const float wanted = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (image.isNull() || scale <= 0.0f || std::abs (wanted - scale) > 0.01f) prepare (wanted);
    if (dirty) render (look, level, changed, ghost);
    dirty = false;
    g.setOpacity (1.0f);
    g.drawImage (image, area, juce::RectanglePlacement::stretchToFit);
}

} // namespace stsplit::plain
