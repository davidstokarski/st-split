#include "SpectrumRaster.h"
#include "Style.h"

namespace stsplit
{

namespace
{
    constexpr float blendWidth = 21.0f;    // the bands' colours mix over this distance either side of a split
    constexpr float edgeWidth = 0.9f, addedWidth = 1.36f, threadWidth = 0.8f, glowReach = 15.0f;

    using raster::blend;
}

void SpectrumRaster::setGeometry (juce::Rectangle<float> a, float lo, float hi, float floor)
{
    if (a == area && juce::approximatelyEqual (lo, loHz) && juce::approximatelyEqual (hi, hiHz) && juce::approximatelyEqual (floor, floorDb)) return;
    area = a;
    loHz = lo;
    hiHz = hi;
    floorDb = floor;
    scale = 0.0f;
}

void SpectrumRaster::prepare (float newScale)
{
    scale = newScale;
    width = juce::jmax (1, juce::roundToInt (area.getWidth() * scale));
    height = juce::jmax (1, juce::roundToInt (area.getHeight() * scale));
    image = {};
    const auto w = (size_t) width, h = (size_t) height;
    columns.resize (w);
    for (auto* v : { &in, &out, &upper, &lower, &spreadUpper, &spreadLower, &between, &red, &green, &blue, &strength, &added, &removed, &line, &ghostLine })
        v->assign (w, 0.0f);
    ink.assign (w, 0u);
    shownLook = {};

    constexpr int n = ChangesAnalyzer::numPoints;
    auto pointFor = [] (float hz) { return (float) (n - 1) * std::log (hz / ChangesAnalyzer::minHz) / std::log (ChangesAnalyzer::maxHz / ChangesAnalyzer::minHz); };
    const float p0 = pointFor (loHz), p1 = pointFor (hiHz);
    for (int x = 0; x < width; ++x)
    {
        // quadratic B-spline through the points: the soft line st::SpectrumAnalyzer::createPath draws
        const float p = juce::jlimit (1.0f, (float) n - 2.001f, p0 + (p1 - p0) * ((float) x + 0.5f) / (float) width);
        const int c = (int) (p + 0.5f);
        const float t = p - (float) c;
        columns[(size_t) x] = { c, 0.5f * juce::square (0.5f - t), 0.75f - t * t, 0.5f * juce::square (0.5f + t) };
    }

    rowFade.resize (h);
    bodyAlpha.resize (h);
    bodyRow.assign (h, 0u);
    for (size_t y = 0; y < h; ++y)
    {
        rowFade[y] = fadeAt ((float) y);
        bodyAlpha[y] = 255.0f * rowFade[y] * juce::jmap (juce::jlimit (0.0f, 1.0f, ((float) y / (float) height - 0.33f) / 0.67f), 0.32f, 0.08f);   // thins out downwards
    }
    markDirty();
}

void SpectrumRaster::sample (const std::vector<float>& db, std::vector<float>& y) const
{
    // the points in rows first: there are fewer of them than columns
    const float perDb = (float) height / floorDb, lowest = floorDb - 8.0f;
    std::array<float, (size_t) ChangesAnalyzer::numPoints> at;
    for (size_t i = 0; i < at.size(); ++i) at[i] = juce::jlimit (lowest, 0.0f, db[i]) * perDb;
    for (size_t x = 0; x < columns.size(); ++x)
    {
        const auto& c = columns[x];
        const float* p = at.data() + c.point;
        y[x] = c.w0 * p[-1] + c.w1 * p[0] + c.w2 * p[1];
    }
}

float SpectrumRaster::fadeAt (float y) const noexcept
{
    // full down to about three quarters, gone just below the floor
    return juce::jlimit (0.0f, 1.0f, (1.012f - y / (float) height) / 0.266f);
}

/** What only changes with the look: the colours along x, and those of the body's rows. */
void SpectrumRaster::colourColumns (const Look& look)
{
    if (look == shownLook) return;
    shownLook = look;
    for (int x = 0; x < width; ++x)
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
        ink[i] = c.getARGB() | 0xff000000u;
        strength[i] = s;
    }
    const float r = look.body.getFloatRed(), g = look.body.getFloatGreen(), b = look.body.getFloatBlue();
    for (size_t y = 0; y < bodyRow.size(); ++y)
    {
        const float a = bodyAlpha[y];   // premultiplied 0xAARRGGBB, JUCE's pixel layout on macOS and Windows
        bodyRow[y] = ((juce::uint32) (int) (a + 0.5f) << 24) | ((juce::uint32) (int) (a * r + 0.5f) << 16) | ((juce::uint32) (int) (a * g + 0.5f) << 8) | (juce::uint32) (int) (a * b + 0.5f);
    }
    touched.reset (width, topRow(), height);
}

/** How clearly something was added (or removed) in a column: both appear only once they can be seen. */
void SpectrumRaster::compareColumns()
{
    const float *a = in.data(), *b = out.data(), *s = strength.data();
    float *add = added.data(), *less = removed.data(), *mid = between.data();
    const float perPixel = 1.0f / scale;
    for (int x = 0; x < width; ++x)
    {
        const float d = (a[x] - b[x]) * perPixel;
        add[x] = s[x] * style::ease ((d - 0.4f) / 2.4f);
        less[x] = s[x] * style::ease ((-d - 0.6f) / 2.8f);
        mid[x] = d > 0.0f ? 0.6f * s[x] : 0.09f * s[x];
    }
}

/** The row in which a line begins. */
float SpectrumRaster::topOfLine (const std::vector<float>& y, float lineWidth) const
{
    using namespace st::dsp;
    const float outside = 0.5f * lineWidth * scale + 0.5f;
    const float* p = y.data();
    const int w = width;
    auto at = [&] (int x) { return p[x] - outside * std::sqrt (1.0f + juce::square (0.5f * (p[juce::jmin (w - 1, x + 1)] - p[juce::jmax (0, x - 1)]))); };
    float top = at (0);
    int x = 1;
    Float4 tops = four (top);
    for (; x + 5 <= w; x += 4)
    {
        const Float4 slope = four (0.5f) * (load4 (p + x + 1) - load4 (p + x - 1));
        tops = smaller (tops, load4 (p + x) - four (outside) * squareRoot (four (1.0f) + slope * slope));
    }
    for (int i = 0; i < 4; ++i) top = juce::jmin (top, lane (tops, i));
    for (; x < w; ++x) top = juce::jmin (top, at (x));
    return top;
}

/** Everything that has a value per column, and with it the row where the picture begins. */
void SpectrumRaster::measure (const Look& look, const Levels& levels)
{
    const int w = width;
    sample (*levels.level, in);
    colourColumns (look);
    if (levels.changed != nullptr)
    {
        sample (*levels.changed, out);
        compareColumns();
        const float *a = in.data(), *b = out.data();
        float *up = upper.data(), *low = lower.data();
        for (int x = 0; x < w; ++x) { up[x] = juce::jmin (a[x], b[x]); low[x] = juce::jmax (a[x], b[x]); }
    }
    else
    {
        upper = in;
        lower = in;
        std::fill (between.begin(), between.end(), 0.0f);
    }

    // a steep edge crosses several rows within one column: spread it over as many
    auto spread = [w] (const std::vector<float>& y, std::vector<float>& rows)
    {
        const float* p = y.data();
        float* r = rows.data();
        for (int x = 1; x < w - 1; ++x) r[x] = juce::jmax (1.0f, 0.5f * std::abs (p[x + 1] - p[x - 1]));
        r[0] = juce::jmax (1.0f, 0.5f * std::abs (p[juce::jmin (1, w - 1)] - p[0]));
        r[w - 1] = juce::jmax (1.0f, 0.5f * std::abs (p[w - 1] - p[juce::jmax (0, w - 2)]));
    };
    spread (upper, spreadUpper);
    spread (lower, spreadLower);

    float top = juce::jmin (topOfLine (upper, edgeWidth), topOfLine (lower, edgeWidth));   // (a line's reach is more than an edge's spread)
    if (levels.ghost != nullptr)
    {
        sample (*levels.ghost, ghostLine);
        top = juce::jmin (top, topOfLine (ghostLine, edgeWidth));
    }
    if (levels.changed != nullptr)
    {
        top = juce::jmin (top, topOfLine (out, addedWidth), *std::min_element (in.begin(), in.end()) - 2.0f * scale);   // the dots lie on `in`
        const float reach = glowReach * scale;
        for (size_t x = 0; x < (size_t) w; ++x)
            if (added[x] >= 0.02f) top = juce::jmin (top, out[x] - 4.0f * reach);   // as far as the halo can go
    }
    highest = juce::jlimit (0.0f, (float) (height - 1), std::floor (top) - 1.0f);
    measured = true;
}

/** Room for the lowest `rows` rows. It grows with some to spare and shrinks only after a while: peaks come and go. */
void SpectrumRaster::fitImage (int rows)
{
    constexpr int step = 64, patience = 120;
    const int wanted = juce::jmin (height, (rows + 2 * step - 1) / step * step), have = image.isNull() ? 0 : image.getHeight();
    roomyFor = have - wanted >= 2 * step ? roomyFor + 1 : 0;
    if (have >= rows && roomyFor < patience) return;
    roomyFor = 0;
    image = juce::Image (juce::Image::ARGB, width, wanted, false);
    touched.reset (width, topRow(), height);
}

/** Fills N columns from x on: nothing above the curves, the body below them, in between what lies between the two curves.
    Writes the rows from .. to at least; first .. last are those that are neither empty nor the plain body. */
template <int N>
void SpectrumRaster::fill (const raster::Canvas& c, int x, int from, int to, int& first, int& last) const
{
    const float *t = upper.data() + x, *b = lower.data() + x, *st = spreadUpper.data() + x, *sb = spreadLower.data() + x;
    float begins = t[0], even = b[0], softT[N], softB[N];
    bool same = true;
    for (int i = 0; i < N; ++i)
    {
        begins = juce::jmin (begins, t[i] - 0.5f * st[i], b[i] - 0.5f * sb[i]);
        even = juce::jmax (even, b[i] + 0.5f * sb[i]);
        same = same && ! (t[i] < b[i]) && juce::exactlyEqual (st[i], sb[i]);
        softT[i] = 1.0f / st[i];
        softB[i] = 1.0f / sb[i];
    }
    first = juce::jlimit (c.top, c.bottom, (int) std::floor (begins - 0.5f));
    last = juce::jlimit (first, c.bottom, (int) std::ceil (even - 0.5f) + 1);

    int y = juce::jmin (first, from);
    auto* px = c.at (x, y);
    for (; y < first; ++y, px += c.rowStep) std::memset (px, 0, sizeof (juce::uint32) * (size_t) N);

    const float bodyRed = shownLook.body.getFloatRed(), bodyGreen = shownLook.body.getFloatGreen(), bodyBlue = shownLook.body.getFloatBlue();
    if (same)
        for (; y < last; ++y, px += c.rowStep)
        {
            const float yy = (float) y + 0.5f, alpha = bodyAlpha[(size_t) y];
            for (int i = 0; i < N; ++i)
            {
                const float a = juce::jmin (1.0f, juce::jmax (0.0f, (yy - b[i]) * softB[i] + 0.5f)) * alpha;
                px[i] = ((juce::uint32) (int) (a + 0.5f) << 24) | ((juce::uint32) (int) (a * bodyRed + 0.5f) << 16)
                      | ((juce::uint32) (int) (a * bodyGreen + 0.5f) << 8) | (juce::uint32) (int) (a * bodyBlue + 0.5f);
            }
        }
    else
    {
        const float *f = between.data() + x, *r = red.data() + x, *g = green.data() + x, *bl = blue.data() + x;
        for (; y < last; ++y, px += c.rowStep)
        {
            const float yy = (float) y + 0.5f, alpha = bodyAlpha[(size_t) y], fade = 255.0f * rowFade[(size_t) y];
            for (int i = 0; i < N; ++i)
            {
                const float ct = juce::jmin (1.0f, juce::jmax (0.0f, (yy - t[i]) * softT[i] + 0.5f));
                const float cb = juce::jmin (1.0f, juce::jmax (0.0f, (yy - b[i]) * softB[i] + 0.5f));
                const float ca = juce::jmax (0.0f, ct - cb) * fade * f[i], ba = cb * alpha;
                px[i] = ((juce::uint32) (int) (ca + ba + 0.5f) << 24)
                      | ((juce::uint32) (int) (ca * r[i] + ba * bodyRed + 0.5f) << 16)
                      | ((juce::uint32) (int) (ca * g[i] + ba * bodyGreen + 0.5f) << 8)
                      |  (juce::uint32) (int) (ca * bl[i] + ba * bodyBlue + 0.5f);
            }
        }
    }

    for (; y < to; ++y, px += c.rowStep) std::fill (px, px + N, bodyRow[(size_t) y]);
}

void SpectrumRaster::fillAll (const raster::Canvas& c)
{
    constexpr int block = raster::Touched::block;
    for (int x = 0; x < width; x += block)
    {
        int &top = touched.top[(size_t) (x / block)], &bottom = touched.bottom[(size_t) (x / block)];
        const int from = top, to = bottom;
        if (x + block <= width) { fill<block> (c, x, from, to, top, bottom); continue; }
        top = c.bottom;
        bottom = c.top;
        for (int i = x; i < width; ++i)
        {
            int first = 0, last = 0;
            fill<1> (c, i, from, to, first, last);
            touched.include (i, first, last);
        }
    }
}

/** A faint halo above the line of what was added. */
void SpectrumRaster::glow (const raster::Canvas& c)
{
    const int w = c.width;
    const int wide = juce::jmax (1, juce::roundToInt (3.0f * scale));
    const float reach = glowReach * scale;
    const float furthest = 4.0f * reach;   // of a steep line
    constexpr int N = 4;
    for (int x = 0; x < w; x += N)
    {
        float most[N] = {}, perRow[N] = {}, y[N] = {}, begins[N] = {};
        juce::uint32 colour[N] = {};
        const int n = juce::jmin (N, w - x);
        float first = (float) c.bottom, last = -1.0f;
        for (int k = 0; k < n; ++k)
        {
            const auto i = (size_t) (x + k);
            if (added[i] < 0.02f) continue;
            const float slope = (out[(size_t) juce::jmin (w - 1, x + k + wide)] - out[(size_t) juce::jmax (0, x + k - wide)]) / (2.0f * (float) wide);
            const float flat = 1.0f / std::sqrt (1.0f + slope * slope);
            most[k] = 256.0f * 0.09f * added[i];
            perRow[k] = flat / reach;
            y[k] = out[i];
            begins[k] = std::floor (y[k] - furthest);
            colour[k] = ink[i];
            // further up it is too faint for a pixel to change
            const float seen = 1.0f - std::sqrt (juce::jmin (1.0f, 0.5f / most[k]));
            first = juce::jmin (first, y[k] - juce::jmin (seen / perRow[k], furthest));
            last = juce::jmax (last, y[k]);
        }
        const int y0 = juce::jmax (c.top, (int) first), y1 = juce::jmin (c.bottom - 1, (int) last);
        if (last < 0.0f || y1 < y0) continue;
        touched.include (x, y0, y1 + 1);
        auto* px = c.at (x, y0);
        for (int row = y0; row <= y1; ++row, px += c.rowStep)
        {
            juce::uint32 a[N];
            for (int k = 0; k < N; ++k)
            {
                const float up = y[k] - (float) row, f = juce::jmax (0.0f, 1.0f - up * perRow[k]);
                a[k] = (juce::uint32) (int) ((up >= 0.0f && (float) row >= begins[k] ? most[k] * f * f * rowFade[(size_t) row] : 0.0f) + 0.5f);
            }
            for (int k = 0; k < n; ++k) blend (px[k], colour[k], a[k]);
        }
    }
}

/** The outline of what was removed, in dots. They sit on a fixed grid, by x where the line is flat and by y where it
    is steep, so they stay put while the line moves instead of crawling along it. */
void SpectrumRaster::dots (const raster::Canvas& c)
{
    const int w = c.width;
    const float pitch = 4.2f * scale, r = 0.74f * scale;
    juce::Point<float> last (-100.0f, 0.0f);

    auto dot = [&] (float cx, float cy)
    {
        if (last.getDistanceSquaredFrom ({ cx, cy }) < juce::square (0.72f * pitch)) return;
        last = { cx, cy };
        const auto i = (size_t) juce::jlimit (0, w - 1, (int) cx);
        const float a = 0.85f * removed[i] * fadeAt (cy);
        if (a < 0.01f) return;
        const int x0 = juce::jmax (0, (int) std::floor (cx - r - 1.0f)), x1 = juce::jmin (w - 1, (int) std::ceil (cx + r + 1.0f));
        const int y0 = juce::jmax (c.top, (int) std::floor (cy - r - 1.0f)), y1 = juce::jmin (c.bottom - 1, (int) std::ceil (cy + r + 1.0f));
        if (y1 < y0) return;
        touched.include (x0, y0, y1 + 1);
        touched.include (x1, y0, y1 + 1);   // (a dot is narrower than a block)
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x)
            {
                const float away = std::sqrt (juce::square ((float) x + 0.5f - cx) + juce::square ((float) y + 0.5f - cy));
                const float cover = juce::jmin (1.0f, r + 0.5f - away);
                if (cover > 0.0f) blend (*c.at (x, y), ink[i], (juce::uint32) (256.0f * a * cover + 0.5f));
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

void SpectrumRaster::render (const Look& look, const Levels& levels)
{
    fitImage (height - (int) highest);
    juce::Image::BitmapData bd (image, juce::Image::BitmapData::readWrite);
    const raster::Canvas canvas (bd, topRow());

    fillAll (canvas);
    const bool compares = levels.changed != nullptr;
    const auto grey = look.line.getARGB() | 0xff000000u;
    auto stroke = [&] (const std::vector<float>& y, float lineWidth, float alpha)
    {
        stroker.draw (canvas, y, lineWidth * scale, rowFade, &touched, [grey, alpha] (int, juce::uint32& c, float& a) { c = grey; a = alpha; });
    };
    if (compares) glow (canvas);

    // the body's edge, and under it a few threads: the same line, each a little lower and flatter
    static constexpr float threads[] = { 0.22f, 0.16f, 0.11f, 0.07f };
    for (int k = 0; k < 4; ++k)
    {
        const float squash = 1.0f - 0.05f * (float) (k + 1), drop = 7.2f * scale * (float) (k + 1), h = (float) height;
        const float* from = lower.data();
        float* to = line.data();
        for (int i = 0; i < width; ++i) to[i] = h - (h - from[i]) * squash + drop;
        stroke (line, threadWidth, threads[k]);
    }
    stroke (lower, edgeWidth, compares ? 0.5f : 0.62f);
    if (levels.ghost != nullptr) stroke (ghostLine, edgeWidth, 0.34f);
    if (compares)
    {
        stroker.draw (canvas, out, addedWidth * scale, rowFade, &touched, [this] (int i, juce::uint32& c, float& a) { c = ink[(size_t) i]; a = added[(size_t) i]; });
        dots (canvas);
    }
}

float SpectrumRaster::update (const Look& look, const Levels& levels)
{
    markDirty();
    if (scale <= 0.0f || area.isEmpty() || levels.level->size() != (size_t) ChangesAnalyzer::numPoints) return area.getY();
    measure (look, levels);
    return area.getY() + area.getHeight() * highest / (float) height;
}

void SpectrumRaster::draw (juce::Graphics& g, const Look& look, const Levels& levels)
{
    if (area.isEmpty() || levels.level->size() != (size_t) ChangesAnalyzer::numPoints) return;
    const float wanted = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (scale <= 0.0f || std::abs (wanted - scale) > 0.01f) prepare (wanted);
    if (dirty || image.isNull())
    {
        if (! measured) measure (look, levels);
        render (look, levels);
    }
    dirty = false;
    g.setOpacity (1.0f);
    g.drawImageTransformed (image, juce::AffineTransform::translation (0.0f, (float) (height - image.getHeight()))
                                       .scaled (area.getWidth() / (float) width, area.getHeight() / (float) height)
                                       .translated (area.getX(), area.getY()));
}

} // namespace stsplit
