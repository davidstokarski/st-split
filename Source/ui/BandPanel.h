#pragma once
#include "BandKnob.h"

namespace stsplit
{

/** The selected band's controls: power, Mix, Level and a readout of the chain (plug-ins, how many run, latency), all
    in the band's colour. It lies on one pane of smoked glass that the editor glides under whichever band is selected;
    one BandPanel per band selection, cross-faded when the selection changes. (The band's name and S / M live on the
    display.) */
class BandPanel : public juce::Component, private juce::Timer
{
public:
    BandPanel (StSplitProcessor&, int band);

    int getBand() const noexcept { return band; }

    /** The size of the glass. */
    static constexpr int width = 300, height = 136;
    static constexpr float cornerRadius = 16.0f;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    StSplitProcessor& proc;
    const int band;
    PowerTab power;
    BandKnob mix, level;
    juce::StringArray shownInfo;

    juce::StringArray infoLines() const;
    void timerCallback() override;
};

} // namespace stsplit
