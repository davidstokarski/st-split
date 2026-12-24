#include "BandPanel.h"

namespace stsplit
{

namespace
{
    constexpr float dividerX = 204.8f;
    const juce::Rectangle<int> infoArea { 218, 44, 78, 60 };
}

BandPanel::BandPanel (StSplitProcessor& p, int b)
    : proc (p), band (b),
      power (p.bandParam (b, "bypass"), &p.undoManager, getBandColour (b, p.getNumBands())),
      mix (p.bandParam (b, "mix"), &p.undoManager, "Mix", BandKnob::Style::arc, getBandColour (b, p.getNumBands()), "%",
           [] (float v) { return juce::String (juce::roundToInt (v)); }),
      level (p.bandParam (b, "level"), &p.undoManager, "Level", BandKnob::Style::ticks, getBandColour (b, p.getNumBands()), "dB",
             [] (float v) { return st::params::formatDb (v, 1, false); })
{
    power.setTooltip ("Band plug-ins on / off (off passes the band through untouched)");
    mix.setTooltip ("Dry / wet of this band's plug-ins (latency compensated, so partial mixes don't comb)");
    level.setTooltip ("Output level of this band (also the handle on the display)");
    for (juce::Component* c : { (juce::Component*) &power, (juce::Component*) &mix, (juce::Component*) &level })
        addAndMakeVisible (c);

    shownInfo = infoLines();
    startTimerHz (4);
}

juce::StringArray BandPanel::infoLines() const
{
    const auto slots = proc.getChains().getSlots (band);
    const int n = (int) slots.size(), lat = proc.getChains().getBandLatency (band);
    const double ms = 1000.0 * lat / juce::jmax (1.0, proc.getSampleRate());
    const auto latency = lat > 0 ? juce::String (ms, ms < 10.0 ? 1 : 0) + " ms" : juce::String ("No latency");
    if (n == 0) return { "No plug-ins", latency };

    int running = 0;
    if (proc.bandParam (band, "bypass").getValue() < 0.5f)
        for (auto& s : slots) running += s.status == ChainHost::Status::ready && ! s.bypassed ? 1 : 0;
    return { juce::String (n) + (n == 1 ? " plug-in" : " plug-ins"), running == 0 ? juce::String ("None running") : juce::String (running) + " running", latency };
}

void BandPanel::timerCallback()
{
    const auto lines = infoLines();
    if (lines != shownInfo) { shownInfo = lines; repaint (infoArea); }
}

void BandPanel::resized()
{
    power.setBounds (13, 10, 27, 22);
    mix.setBounds (17, 36, 75, 94);
    mix.setDialCentre ({ 37.5f, 36.0f });
    level.setBounds (104, 19, 92, 111);
    level.setDialCentre ({ 46.0f, 45.0f });
}

void BandPanel::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    st::paint::fadedLine (g, { dividerX, 28.0f }, { dividerX, 106.0f }, juce::Colours::white.withAlpha (0.11f), 0.8f, 0.2f);

    const float pitch = 16.8f, top = (float) infoArea.getCentreY() - pitch * 0.5f * (float) shownInfo.size();
    for (int i = 0; i < shownInfo.size(); ++i)
    {
        const bool last = i == shownInfo.size() - 1;
        g.setFont (i == 0 ? st::fonts::semibold (13.1f) : st::fonts::medium (12.4f));
        g.setColour (i == 0 ? t.text : last ? t.textFaint : style::quietInk());
        g.drawText (shownInfo[i], juce::Rectangle<float> ((float) infoArea.getX(), top + pitch * (float) i, (float) infoArea.getWidth(), pitch),
                    juce::Justification::centredLeft, true);
    }
}

} // namespace stsplit
