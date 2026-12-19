#pragma once
#include "SplitDisplay.h"

namespace stsplit
{

/** Bottom strip: analyser (with the key to its colours in the "Changes" mode) and the total chain latency on the
    left; In / Mix / Out on the right. (The split's slope lives on the split itself, in the display.) */
class FooterBar : public juce::Component, private juce::Timer
{
public:
    explicit FooterBar (StSplitProcessor&);
    using AnalyzerMode = SplitDisplay::AnalyzerMode;
    /** Called when the user picks a mode. */
    std::function<void (AnalyzerMode)> onAnalyzerModeChosen;
    void setAnalyzerMode (AnalyzerMode);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    StSplitProcessor& proc;
    st::FlatButton analyzer { "", "Spectrum analyser" };
    st::NumberBox input, mix, output;
    AnalyzerMode analyzerMode = SplitDisplay::defaultAnalyzerMode;
    int shownLatency = -1;
    std::vector<float> dividers;
    juce::Rectangle<int> latencyArea;

    void timerCallback() override;
    void drawKey (juce::Graphics&) const;
};

} // namespace stsplit
