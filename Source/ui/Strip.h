#pragma once
#include "ChangesAnalyzer.h"

namespace stsplit
{

/** ST Split's card in the multiview (st::MultiView via StSplitProcessor::createStripView). Small: a column per band with a
    block for each of its plug-ins. Otherwise the bands with their plug-ins' names, the level line, and in the bands' colours
    what the plug-ins add to the sound. In the open card a click on a plug-in switches it, the splits and the bands' levels can
    be dragged, and the knobs are those of the selected band. */
class SplitStrip : public st::CardView
{
public:
    explicit SplitStrip (StSplitProcessor&);
    int getSelectedBand() const noexcept { return selected; }
    /** Where a plug-in is switched in the open card; empty when the band has no room for its rack. */
    juce::Rectangle<float> getPluginArea (int band, int index) const;

private:
    struct Plugin
    {
        juce::String uid, name;
        bool on = true;
        bool operator== (const Plugin&) const = default;
    };
    struct Band
    {
        std::vector<Plugin> plugins;
        float level = 0.0f;
        bool on = true;             // not muted or bypassed
        bool operator== (const Band& o) const noexcept { return plugins == o.plugins && juce::exactlyEqual (level, o.level) && on == o.on; }
    };
    struct State
    {
        std::vector<Band> bands;
        std::vector<float> splits;
        bool operator== (const State& o) const noexcept { return bands == o.bands && std::equal (splits.begin(), splits.end(), o.splits.begin(), o.splits.end(), [] (float a, float b) { return juce::exactlyEqual (a, b); }); }
    };

    StSplitProcessor& proc;
    ChangesAnalyzer changes;
    std::unique_ptr<StSplitProcessor::ChangesTap> tap;   // not while the card is small
    State state;
    int selected = 0;

    static constexpr int maxRows = 3;
    static constexpr float rowHeight = 17.0f;

    State readState() const;
    int numBands() const noexcept { return (int) state.bands.size(); }
    float edge (int i) const;       // left edge of band i, 0..1 (i = the number of bands: 1)
    juce::Colour colourOf (int band) const;
    juce::Range<float> bandRange (int band, juce::Rectangle<float> picture) const;
    float levelY (float db, juce::Rectangle<float> picture) const;
    juce::Rectangle<float> rackArea (int band, juce::Rectangle<float> picture) const;
    std::vector<juce::Rectangle<float>> splitAreas (juce::Rectangle<float> picture) const;
    void paintBlocks (juce::Graphics&, juce::Rectangle<float> column, int band, float blockHeight) const;
    void paintSound (juce::Graphics&, juce::Rectangle<float>) const;
    void paintPicture (juce::Graphics&, juce::Rectangle<float>, Mode) override;
    bool advance (double dt) override;
    Heading getHeading() const override;
    std::vector<Handle> getHandles (juce::Rectangle<float>) const override;
    std::vector<KnobSpec> getKnobs() const override;
};

} // namespace stsplit
