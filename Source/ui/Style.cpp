#include "Style.h"

namespace stsplit::style
{

void applyTheme()
{
    // The same graphite as ST EQ and ST Sat, so the three read as one family.
    auto& t = st::Theme::get();
    t.style = st::Theme::Style::silk;             // smoked glass, lifted tabs, open knob outlines, sentence case
    t.displayTop  = juce::Colour (0xff27252c);
    t.displayGlow = juce::Colour (0xff3b3a43);
    t.bg0 = juce::Colour (0xff111013);
    t.bg1 = juce::Colour (0xff18171b);
    t.bg2 = juce::Colour (0xff1f1e23);
    t.bg3 = juce::Colour (0xff29282e);
    t.bg4 = juce::Colour (0xff36353c);
    t.stroke = juce::Colour (0xff36353b);
    t.strokeSoft = juce::Colour (0xff201f24);
    t.highlight = juce::Colour (0x12ffffff);
    t.glassPanel = juce::Colour (0xa8292830);
    t.text = juce::Colour (0xffeeedf1);
    t.textDim = juce::Colour (0xffa3a1aa);
    t.textFaint = juce::Colour (0xff8f8d97);
    t.spectrum = juce::Colour (0xffd9d7e0);
    t.curve = juce::Colour (0xfff5f1ec);          // the level line: warm white
    t.accent = juce::Colour (0xffc9c6d3);         // what belongs to no band (focus rings, carets) is a quiet light grey
    t.accent2 = juce::Colour (0xffdddae6);
    t.warning = juce::Colour (0xffd8d04f);
    t.danger = juce::Colour (0xffe9857c);         // only for missing plug-ins and for what can't be done
}

juce::Colour captionInk()  { return st::Theme::get().text.interpolatedWith (st::Theme::get().textDim, 0.22f); }
juce::Colour quietInk()    { return st::Theme::get().textDim.interpolatedWith (st::Theme::get().text, 0.22f); }
juce::Colour wellFill()    { return st::Theme::get().bg0.darker (0.14f); }
juce::String ellipsis()    { return juce::String (juce::CharPointer_UTF8 ("\xe2\x80\xa6")); }

void paintBackdrop (juce::Graphics& g, juce::Rectangle<float> w, float headerHeight)
{
    const auto& t = st::Theme::get();
    const float top = w.getY() + headerHeight;
    juce::ColourGradient body (t.displayTop, 0.0f, top, t.bg0.darker (0.12f), 0.0f, w.getY() + w.getHeight() * 0.942f, false);
    body.addColour (0.42, t.bg1);
    body.addColour (0.75, t.bg0);
    g.setGradientFill (body);
    g.fillRect (w);

    // header strip
    const auto strip = w.withHeight (headerHeight);
    g.setGradientFill (juce::ColourGradient (t.bg1.interpolatedWith (t.bg2, 0.45f), 0.0f, strip.getY(),
                                             t.bg1.interpolatedWith (t.bg0, 0.3f), 0.0f, strip.getBottom(), false));
    g.fillRect (strip);
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    g.fillRect (strip.getX(), strip.getBottom() - 1.0f, strip.getWidth(), 1.0f);
}

void paintTray (juce::Graphics& g, juce::Rectangle<float> r)
{
    const auto& t = st::Theme::get();
    g.setColour (t.bg1.interpolatedWith (t.bg0, 0.3f));
    g.fillRect (r);
    g.setColour (juce::Colours::white.withAlpha (0.07f));
    g.fillRect (r.getX(), r.getY(), r.getWidth(), 1.0f);
}

void paintTab (juce::Graphics& g, juce::Rectangle<float> r, float radius, float hover, juce::Colour lit, float alpha)
{
    const auto& t = st::Theme::get();
    const auto white = juce::Colours::white;
    auto fill = lit.isTransparent() ? t.bg3 : lit.interpolatedWith (t.bg1, 0.72f);
    fill = fill.interpolatedWith (white, 0.07f * hover);
    g.setColour (fill.withAlpha (0.94f * alpha));
    g.fillRoundedRectangle (r, radius);
    g.setColour (lit.isTransparent() ? white.withAlpha ((0.13f + 0.09f * hover) * alpha) : lit.withAlpha ((0.5f + 0.2f * hover) * alpha));
    g.drawRoundedRectangle (r.reduced (0.45f), radius - 0.45f, 0.9f);
}

void paintMenuArrow (juce::Graphics& g, juce::Point<float> c, juce::Colour col, float width)
{
    const float w = width * 0.5f;
    juce::Path p;
    p.addTriangle (c.x - w, c.y - w * 0.56f, c.x + w, c.y - w * 0.56f, c.x, c.y + w * 0.66f);
    g.setColour (col);
    g.fillPath (p);
}

} // namespace stsplit::style
