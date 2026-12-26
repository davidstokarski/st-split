#pragma once
#include "ChangesAnalyzer.h"
#include "ColumnStroke.h"

namespace stsplit
{

/** Draws the analyser picture. Either one spectrum (a light-grey body with fine threads under its edge, and
    optionally a faint second line), or the comparison of two: the body is what went into the plug-ins, a solid fill
    and line in the bands' colours what they added, a dotted outline over a very faint fill what they took away.

    It writes the pixels itself, column by column, into one image: the picture is a function of x, so this costs a
    fraction of filling paths with gradients, and the fade towards the floor comes for free. While sound plays it is made
    anew for every frame, so it works only where there is something to work out: the image ends above the highest peak, and
    where nothing but the plain body or nothing at all was and is, it stays as it is. tests/PlainRaster.h is the same
    picture without all that. */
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
        bool operator== (const Look&) const = default;
    };
    /** What is shown: ChangesAnalyzer::numPoints points each. `changed`: compare `level` with it. `ghost`: faint extra line. */
    struct Levels { const std::vector<float>* level = nullptr; const std::vector<float>* changed = nullptr; const std::vector<float>* ghost = nullptr; };

    /** The picture covers `area` (component coordinates): 0 dB at its top, `floorDb` at its bottom, loHz to hiHz. */
    void setGeometry (juce::Rectangle<float> area, float loHz, float hiHz, float floorDb);
    void markDirty() noexcept { dirty = true; measured = false; }

    /** New levels, or another look. Returns the y (component coordinates) above which the picture is empty now. */
    float update (const Look&, const Levels&);
    void draw (juce::Graphics&, const Look&, const Levels&);

private:
    juce::Rectangle<float> area;
    float loHz = 20.0f, hiHz = 20000.0f, floorDb = -84.0f, scale = 0.0f;
    bool dirty = true, measured = false;
    int width = 0, height = 0;                          // of the whole picture (device pixels)
    float highest = 0.0f;                               // the row where it begins
    juce::Image image;                                  // its lowest rows, as many as are needed
    int roomyFor = 0;                                   // frames for which fewer would have done
    raster::Touched touched;                            // in the image: above it is empty, below the plain body

    struct Column { int point; float w0, w1, w2; };
    std::vector<Column> columns;
    std::vector<float> in, out, upper, lower, spreadUpper, spreadLower, between, red, green, blue, strength, added, removed, line, ghostLine;
    std::vector<juce::uint32> ink;                      // of a column
    Look shownLook;                                     // the colours above are those of this one
    std::vector<float> rowFade, bodyAlpha;              // of a row
    std::vector<juce::uint32> bodyRow;                  // the plain body in a row
    raster::Stroker stroker;

    void prepare (float newScale);
    void measure (const Look&, const Levels&);
    void render (const Look&, const Levels&);
    void fitImage (int rows);
    int topRow() const noexcept { return height - image.getHeight(); }
    void sample (const std::vector<float>& db, std::vector<float>& y) const;
    void colourColumns (const Look&);
    void compareColumns();
    float topOfLine (const std::vector<float>& y, float width) const;
    template <int N> void fill (const raster::Canvas&, int x, int from, int to, int& first, int& last) const;
    void fillAll (const raster::Canvas&);
    void glow (const raster::Canvas&);
    void dots (const raster::Canvas&);
    float fadeAt (float y) const noexcept;
};

} // namespace stsplit
