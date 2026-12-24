#pragma once
#include "ChangesAnalyzer.h"

namespace stsplit
{

/** Draws the analyser picture. Either one spectrum (a light-grey body with fine threads under its edge, and
    optionally a faint second line), or the comparison of two: the body is what went into the plug-ins, a solid fill
    and line in the bands' colours what they added, a dotted outline over a very faint fill what they took away.

    It writes the pixels itself, column by column, into one image: the picture is a function of x, so this costs a
    fraction of filling paths with gradients, and the fade towards the floor comes for free. */
class SpectrumRaster
{
public:
    struct Look
    {
        juce::Colour body, line;                        // fill and edge of the grey part
        int numBands = kMinBands;                       // how many of these are in use:
        std::array<juce::Colour, kMaxBands> bands;      // what each band's plug-ins change
        std::array<float, kMaxBands> strength {};       // 0..1: how strongly (less for a band that isn't heard)
        std::array<float, kMaxCrossovers> splits {};    // x of the split points (component coordinates)
    };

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

} // namespace stsplit
