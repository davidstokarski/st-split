#pragma once
#include <st_shell/st_shell.h>

/** Lines y = f(x) drawn straight into an image, column by column. For curves as wide as the window this costs a small
    part of stroking a path, and every column can have its own colour and every row its own fade. The images are
    premultiplied ARGB in JUCE's pixel layout. */
namespace stsplit::raster
{

/** The pixels of a picture whose image holds only the rows `top` .. `bottom` of it (the rest is empty). */
struct Canvas
{
    Canvas (juce::Image::BitmapData& bd, int topRow = 0)
        : pixels (reinterpret_cast<juce::uint32*> (bd.data)), rowStep (bd.lineStride / 4), width (bd.width), top (topRow), bottom (topRow + bd.height) {}
    juce::uint32* at (int x, int y) const noexcept { return pixels + (y - top) * rowStep + x; }

    juce::uint32* pixels;
    int rowStep, width, top, bottom;
};

inline juce::uint32 pack (float r, float g, float b) noexcept
{
    return 0xff000000u | ((juce::uint32) (r * 255.0f + 0.5f) << 16) | ((juce::uint32) (g * 255.0f + 0.5f) << 8) | (juce::uint32) (b * 255.0f + 0.5f);
}

/** An opaque colour laid over a premultiplied pixel with opacity `a` (0..256); two channels at a time. */
inline void blend (juce::uint32& p, juce::uint32 colour, juce::uint32 a) noexcept
{
    constexpr juce::uint32 odd = 0x00ff00ffu, half = 0x00800080u;
    const juce::uint32 keep = 256u - a;
    p = ((((colour & odd) * a + (p & odd) * keep + half) >> 8) & odd)
      | (((((colour >> 8) & odd) * a + ((p >> 8) & odd) * keep + half)) & ~odd);
}

/** For every block of columns the rows top .. bottom that something was drawn into. */
struct Touched
{
    static constexpr int block = 16;
    std::vector<int> top, bottom;

    void reset (int width, int first, int last)
    {
        const auto n = (size_t) ((width + block - 1) / block);
        top.assign (n, first);
        bottom.assign (n, last);
    }
    void include (int x, int first, int last) noexcept
    {
        const auto b = (size_t) (x / block);
        top[b] = juce::jmin (top[b], first);
        bottom[b] = juce::jmax (bottom[b], last);
    }
};

/** Lines of one picture, with the room for what is worked out per column. */
class Stroker
{
public:
    /** `y` (pixels of the picture) has a value per column; `width` in pixels. inkAt (x, colour, alpha) sets the column's opaque
        colour and its alpha, rowFade has a factor for every row of the picture. */
    template <typename InkAt>
    void draw (const Canvas& c, const std::vector<float>& y, float width, const std::vector<float>& rowFade, Touched* touched, InkAt&& inkAt)
    {
        const int w = juce::jmin (c.width, (int) y.size());
        if (w < 2 || c.bottom <= c.top) return;
        const float half = 0.5f * width, outside = half + 0.5f, full = juce::jmin (1.0f, 2.0f * half);
        for (auto* v : { &from, &to }) if ((int) v->size() < w) v->resize ((size_t) w);
        if ((int) across.size() < w) across.resize ((size_t) w);

        // which rows the line covers in a column, and how much of a row it moves away per row
        const float* mid = y.data();
        int *r0 = from.data(), *r1 = to.data();
        float* per = across.data();
        const float highest = (float) c.top, lowest = (float) c.bottom - 1.0f;
        auto column = [=] (int x, float slope)
        {
            const float stretch = std::sqrt (1.0f + slope * slope), reach = outside * stretch;
            per[x] = 1.0f / stretch;
            r0[x] = (int) juce::jmax (highest, mid[x] - reach - 0.5f);
            r1[x] = (int) juce::jmin (lowest, mid[x] + reach + 0.5f);
        };
        column (0, 0.5f * (mid[1] - mid[0]));
        for (int x = 1; x < w - 1; ++x) column (x, 0.5f * (mid[x + 1] - mid[x - 1]));
        column (w - 1, 0.5f * (mid[w - 1] - mid[w - 2]));

        if (touched != nullptr)
            for (int x = 0; x < w; x += Touched::block)
            {
                int first = c.bottom, last = c.top;
                for (int i = x; i < juce::jmin (w, x + Touched::block); ++i) { first = juce::jmin (first, r0[i]); last = juce::jmax (last, r1[i]); }
                touched->include (x, juce::jmax (c.top, first), juce::jmin (c.bottom, last + 1));
            }

        const float* fade = rowFade.data();
        int x = 0;
        for (; x + 4 <= w; x += 4) columns<4> (c, x, mid, fade, outside, full, inkAt);
        for (; x < w; ++x) columns<1> (c, x, mid, fade, outside, full, inkAt);
    }

private:
    std::vector<int> from, to;
    std::vector<float> across;

    /** N columns side by side (the compiler works on four of them at once): the rows that any of them covers. */
    template <int N, typename InkAt>
    void columns (const Canvas& c, int x, const float* mid, const float* fade, float outside, float full, InkAt& inkAt) const
    {
        juce::uint32 ink[N] = {};
        float most[N] = {}, yc[N], perRow[N], strongest = 0.0f;
        int row = c.bottom, last = c.top;
        for (int i = 0; i < N; ++i)
        {
            inkAt (x + i, ink[i], most[i]);
            strongest = juce::jmax (strongest, most[i]);
            most[i] = most[i] < 0.004f ? 0.0f : 256.0f * most[i];
            yc[i] = mid[x + i] - 0.5f;
            perRow[i] = across[(size_t) (x + i)];
            row = juce::jmin (row, from[(size_t) (x + i)]);
            last = juce::jmax (last, to[(size_t) (x + i)]);
        }
        if (strongest < 0.004f) return;
        auto* px = c.at (x, row);
        for (; row <= last; ++row, px += c.rowStep)
            for (int i = 0; i < N; ++i)
            {
                const float cover = juce::jmax (0.0f, juce::jmin (full, outside - std::abs ((float) row - yc[i]) * perRow[i]));
                blend (px[i], ink[i], (juce::uint32) (int) (most[i] * cover * fade[row] + 0.5f));   // (no cover leaves it as it is)
            }
    }
};

} // namespace stsplit::raster
