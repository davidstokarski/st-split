#include "Footer.h"
#include "Style.h"

namespace stsplit
{

namespace
{
    juce::String modeName (SplitDisplay::AnalyzerMode m)
    {
        using Mode = SplitDisplay::AnalyzerMode;
        return m == Mode::changes ? "Changes" : m == Mode::post ? "Post" : m == Mode::preAndPost ? "Pre + Post" : "Off";
    }
}

FooterBar::FooterBar (StSplitProcessor& p)
    : proc (p),
      input (p.param (ids::inputGain), &p.undoManager, "In"),
      mix (p.param (ids::mix), &p.undoManager, "Mix"),
      output (p.param (ids::outputGain), &p.undoManager, "Out")
{
    for (auto* n : { &input, &mix, &output }) n->setFlatStyle (true);

    input.setTooltip ("Input gain (drag)");
    mix.setTooltip ("Global dry/wet of every band's plug-ins, latency compensated (drag)");
    output.setTooltip ("Output gain (drag)");

    analyzer.setDropdownArrow (true);
    analyzer.onClick = [this]
    {
        juce::PopupMenu m;
        for (auto mode : { AnalyzerMode::changes, AnalyzerMode::post, AnalyzerMode::preAndPost, AnalyzerMode::off })
            m.addItem (1 + (int) mode, modeName (mode), true, analyzerMode == mode);
        st::showMenu (m, &analyzer, [safe = juce::Component::SafePointer<FooterBar> (this)] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            safe->setAnalyzerMode ((AnalyzerMode) (r - 1));
            if (safe->onAnalyzerModeChosen) safe->onAnalyzerModeChosen (safe->analyzerMode);
        });
    };
    setAnalyzerMode (analyzerMode);

    for (juce::Component* c : { (juce::Component*) &analyzer,
                                (juce::Component*) &input, (juce::Component*) &mix, (juce::Component*) &output })
        addAndMakeVisible (c);

    startTimerHz (4);
}

void FooterBar::setAnalyzerMode (AnalyzerMode m)
{
    analyzerMode = m;
    analyzer.setButtonText (modeName (m));
    analyzer.setDimmedText ("Analyzer  ");
    repaint();
}

void FooterBar::timerCallback()
{
    const int l = proc.getLatencySamples();
    if (l != shownLatency)
    {
        shownLatency = l;
        repaint (latencyArea);
    }
}

void FooterBar::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    auto r = getLocalBounds().toFloat();
    style::paintTray (g, r);
    for (float x : dividers)
        st::paint::fadedLine (g, { x + 0.5f, r.getY() + 6.0f }, { x + 0.5f, r.getBottom() - 6.0f }, juce::Colours::white.withAlpha (0.10f), 1.0f, 0.4f);
    if (analyzerMode == AnalyzerMode::changes) drawKey (g);

    const double sr = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
    const double ms = 1000.0 * juce::jmax (0, shownLatency) / sr;
    g.setFont (st::fonts::medium (13.5f));
    g.setColour (t.textFaint);
    const auto label = juce::String ("Latency  ");
    const float w = st::fonts::stringWidth (g.getCurrentFont(), label);
    auto a = latencyArea.toFloat();
    g.drawText (label, a.removeFromLeft (w), juce::Justification::centredLeft, false);
    g.setFont (st::fonts::semibold (13.5f));
    g.setColour (t.text);
    g.drawText (shownLatency <= 0 ? juce::String ("None") : juce::String (ms, ms < 10.0 ? 1 : 0) + " ms", a, juce::Justification::centredLeft, false);
}

void FooterBar::drawKey (juce::Graphics& g) const
{
    // Input: the light-grey body. Added: solid, in the bands' colours. Removed: dotted.
    const auto& t = st::Theme::get();
    const auto low = getBandColour (0), high = getBandColour (kMaxBands - 1);
    const float y = (float) getHeight() * 0.5f + 0.5f;
    auto item = [&] (float x, const char* text, auto&& sample)
    {
        sample (x);
        g.setColour (t.textFaint);
        g.setFont (st::fonts::medium (12.4f));
        g.drawText (text, juce::Rectangle<float> (x + 21.6f, 0.0f, 60.0f, (float) getHeight()), juce::Justification::centredLeft, false);
    };
    auto bar = [&] (float x, float w, float h, juce::Colour c) { g.setColour (c); g.fillRoundedRectangle (x, y - h * 0.5f, w, h, h * 0.5f); };

    item (344.0f, "Input", [&] (float x) { bar (x, 14.4f, 1.3f, t.spectrum.withAlpha (0.6f)); });
    item (413.0f, "Added", [&] (float x) { bar (x, 7.6f, 2.0f, low); bar (x + 7.2f, 7.6f, 2.0f, high); });
    item (487.0f, "Removed", [&] (float x) { for (int i = 0; i < 4; ++i) bar (x + 4.2f * (float) i, 1.8f, 1.8f, i < 2 ? low : high); });
}

void FooterBar::resized()
{
    analyzer.setBounds (24, 0, 146, getHeight());
    latencyArea = { 194, 0, 136, getHeight() };
    auto r = getLocalBounds().withTrimmedRight (24);
    output.setBounds (r.removeFromRight (96));
    r.removeFromRight (8);
    mix.setBounds (r.removeFromRight (86));
    r.removeFromRight (8);
    input.setBounds (r.removeFromRight (90));
    dividers = { 179.0f, (float) input.getX() - 12.0f };
}

} // namespace stsplit
