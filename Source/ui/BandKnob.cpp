#include "BandKnob.h"

namespace stsplit
{

namespace
{
    constexpr float travel = 2.4435f;   // 140 degrees either side of 12 o'clock
    constexpr int numTicks = 57;

    juce::Rectangle<float> circle (juce::Point<float> c, float r) { return juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (c); }

    void strokeArc (juce::Graphics& g, juce::Point<float> c, float r, float a0, float a1, float width)
    {
        juce::Path p;
        p.addCentredArc (c.x, c.y, r, r, 0.0f, a0, a1, true);
        g.strokePath (p, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void addTick (juce::Path& p, juce::Point<float> c, float r0, float r1, float angle)
    {
        p.startNewSubPath (c.getPointOnCircumference (r0, angle));
        p.lineTo (c.getPointOnCircumference (r1, angle));
    }
}

BandKnob::BandKnob (juce::RangedAudioParameter& p, juce::UndoManager* um, const juce::String& cap, Style s, juce::Colour c,
                    const juce::String& u, std::function<juce::String (float)> f)
    : st::Knob (p, um, cap), caption (cap), unit (u), style (s), colour (c), format (std::move (f))
{
    setColour (c);
}

void BandKnob::paint (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const bool down = isMouseButtonDown(), hot = down || isMouseOver (true);
    const float norm = getNormalised(), angle = travel * (2.0f * norm - 1.0f);
    const auto white = juce::Colours::white;
    const auto mark = t.text.interpolatedWith (white, 0.35f);

    if (style == Style::ticks)
    {
        g.setColour (style::wellFill().withAlpha (0.8f));
        g.fillEllipse (circle (centre, 41.6f));
        g.setColour (white.withAlpha (hot ? 0.15f : 0.1f));
        g.drawEllipse (circle (centre, 41.2f), 0.8f);

        juce::Path lit, unlit;
        for (int i = 0; i < numTicks; ++i)
        {
            const float a = -travel + 2.0f * travel * (float) i / (float) (numTicks - 1);
            const float h = 2.4f + 6.8f * std::exp (-0.028f * (float) i) * (i % 7 == 0 ? 1.0f : i % 7 == 3 ? 0.55f : 0.2f);
            addTick (a <= angle + 0.0002f ? lit : unlit, centre, 32.8f, 32.8f + h, a);
        }
        const juce::PathStrokeType tick (1.44f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour (t.textFaint.interpolatedWith (t.bg1, 0.48f));
        g.strokePath (unlit, tick);
        g.setColour (colour.interpolatedWith (t.bg1, hot ? 0.0f : 0.1f));
        g.strokePath (lit, tick);

        juce::Path m;
        addTick (m, centre, 33.1f, 40.4f, angle);
        g.setColour (mark);
        g.strokePath (m, juce::PathStrokeType (2.1f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // face and its open outline
    const float r = style == Style::ticks ? 30.8f : 31.2f;
    const float lift = down ? 0.07f : hot ? 0.045f : 0.0f;
    g.setGradientFill (juce::ColourGradient (t.bg3.interpolatedWith (t.bg4, 0.2f).interpolatedWith (white, lift).withAlpha (0.96f), centre.x, centre.y - r,
                                             t.bg1.interpolatedWith (white, lift).withAlpha (0.96f), centre.x, centre.y + r, false));
    g.fillEllipse (circle (centre, r));
    g.setColour (t.textFaint.interpolatedWith (t.bg1, hot ? 0.2f : 0.4f));
    strokeArc (g, centre, r - 0.5f, -travel, travel, 1.04f);

    if (style == Style::arc)
    {
        g.setColour (colour);
        strokeArc (g, centre, 26.0f, -travel, juce::jmax (angle, -travel + 0.02f), 2.6f);
    }

    const auto number = format (param.convertFrom0to1 (norm));
    g.setColour (t.text);
    g.setFont (st::fonts::semibold (style == Style::ticks ? 21.5f : 20.5f));
    g.drawText (number, circle (centre, 30.0f).withHeight (24.0f).withCentre (centre.translated (0.0f, -1.4f)), juce::Justification::centred, false);
    g.setColour (t.textDim);
    g.setFont (st::fonts::medium (10.4f));
    g.drawText (unit, juce::Rectangle<float> (40.0f, 12.0f).withCentre (centre.translated (0.0f, 13.2f)), juce::Justification::centred, false);

    g.setColour (hot ? t.text : style::captionInk());
    g.setFont (st::fonts::semibold (12.6f));
    g.drawText (caption, getLocalBounds().toFloat().removeFromBottom (20.0f), juce::Justification::centred, false);
}

//==============================================================================
PowerTab::PowerTab (juce::RangedAudioParameter& p, juce::UndoManager* um, juce::Colour c) : st::ToggleChip (p, um, "", c), colour (c)
{
    setInverted (true);
}

void PowerTab::paint (juce::Graphics& g)
{
    const bool over = isMouseOver();
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    style::paintTab (g, r, 6.4f, over ? 1.0f : 0.0f, isOn() ? colour : juce::Colour());
    st::icons::draw (g, st::icons::Icon::power, r.withSizeKeepingCentre (16.0f, 16.0f),
                     isOn() ? colour.interpolatedWith (juce::Colours::white, 0.2f) : over ? st::Theme::get().text : style::quietInk(), 1.7f);
}

} // namespace stsplit
