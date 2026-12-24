#include "Strip.h"

namespace stsplit
{

SplitStrip::SplitStrip (StSplitProcessor& p) : CardView (p), proc (p), changes (p.chainInAnalyzer, p.chainOutAnalyzer)
{
    state = readState();
    selected = numBands() > 2 ? 1 : 0;
}

SplitStrip::State SplitStrip::readState() const
{
    State s;
    auto raw = [this] (int b, const char* suffix) { return proc.apvts.getRawParameterValue (ids::band (b, suffix))->load(); };
    const int n = proc.getNumBands();
    for (int b = 0; b < n; ++b)
    {
        Band band;
        for (auto& slot : proc.getChains().getSlots (b)) band.plugins.push_back ({ slot.uid, slot.name, ! slot.bypassed && slot.status != ChainHost::Status::failed });
        band.level = raw (b, "level");
        band.on = raw (b, "mute") < 0.5f && raw (b, "bypass") < 0.5f;
        s.bands.push_back (std::move (band));
        if (b < n - 1) s.splits.push_back (proc.getCrossover (b));
    }
    return s;
}

bool SplitStrip::advance (double dt)
{
    auto now = readState();
    const bool changed = ! (now == state);
    state = std::move (now);
    selected = juce::jlimit (0, numBands() - 1, selected);
    if (getMode() == Mode::small) { tap.reset(); return changed; }
    if (tap == nullptr)
    {
        tap = std::make_unique<StSplitProcessor::ChangesTap> (proc);
        changes.clear();
    }
    return changes.update (dt) || changed;
}

//==============================================================================
float SplitStrip::edge (int i) const { return i <= 0 ? 0.0f : i >= numBands() ? 1.0f : juce::jlimit (0.0f, 1.0f, st::card::positionOf (state.splits[(size_t) (i - 1)])); }

juce::Colour SplitStrip::colourOf (int band) const { return getBandColour (band, numBands()).withMultipliedAlpha (state.bands[(size_t) band].on ? 1.0f : 0.4f); }

/** From left to right; the last one ends before the picture sinks into the controls. */
juce::Range<float> SplitStrip::bandRange (int band, juce::Rectangle<float> r) const
{
    const float left = r.getX() + edge (band) * r.getWidth(), right = r.getX() + edge (band + 1) * r.getWidth();
    return { left, juce::jmax (left, juce::jmin (right, r.getRight() - (getMode() == Mode::open ? 16.0f : 0.0f))) };
}

float SplitStrip::levelY (float db, juce::Rectangle<float> r) const { return r.getY() + r.getHeight() * (0.63f - 0.24f * db / 24.0f); }

juce::Rectangle<float> SplitStrip::rackArea (int band, juce::Rectangle<float> r) const
{
    const auto range = bandRange (band, r);
    const int rows = juce::jmin (maxRows, (int) state.bands[(size_t) band].plugins.size());
    const float width = juce::jmin (118.0f, range.getLength() - 12.0f);
    if (rows == 0 || width < 64.0f) return {};
    return { range.getStart() + 0.5f * (range.getLength() - width), r.getY() + 30.0f, width, rowHeight * (float) rows + 5.0f };
}

juce::Rectangle<float> SplitStrip::getPluginArea (int band, int index) const
{
    if (getMode() != Mode::open || ! juce::isPositiveAndBelow (band, numBands())) return {};
    const auto rack = rackArea (band, pictureArea());
    const int all = (int) state.bands[(size_t) band].plugins.size(), shown = all > maxRows ? maxRows - 1 : all;   // the last row then says how many more
    return rack.isEmpty() || ! juce::isPositiveAndBelow (index, shown) ? juce::Rectangle<float>()
                                                                        : rack.reduced (0.0f, 2.5f).withHeight (rowHeight).translated (0.0f, rowHeight * (float) index);
}

/** The tags on the splits, from left to right; one that has no room beside the name and its neighbours lies outside the card. */
std::vector<juce::Rectangle<float>> SplitStrip::splitAreas (juce::Rectangle<float> r) const
{
    std::vector<juce::Rectangle<float>> areas;
    float free = r.getX() + 62.0f;   // right of the card's name
    for (int i = 0; i < numBands() - 1; ++i)
    {
        const float x = r.getX() + edge (i + 1) * r.getWidth(), width = st::fonts::stringWidth (st::fonts::semibold (11.5f), st::card::hzText (state.splits[(size_t) i])) + 14.0f;
        const float left = juce::jmax (free, x - 0.5f * width);
        const bool fits = x > left + 6.0f && x < left + width - 6.0f && left + width < r.getRight();   // still over its line
        areas.push_back (fits ? juce::Rectangle<float> (left, r.getY() + 6.0f, width, 20.0f) : juce::Rectangle<float> (-200.0f, -200.0f, 1.0f, 1.0f));
        if (fits) free = left + width + 3.0f;
    }
    return areas;
}

//==============================================================================
/** The band's plug-ins as blocks, the first one at the bottom; one that is off is an outline. */
void SplitStrip::paintBlocks (juce::Graphics& g, juce::Rectangle<float> column, int band, float height) const
{
    const auto c = colourOf (band);
    const float gap = 3.0f, round = juce::jmin (3.5f, 0.5f * column.getWidth());
    float bottom = column.getBottom();
    for (auto& p : state.bands[(size_t) band].plugins)
    {
        const auto block = juce::Rectangle<float> (column.getX(), bottom - height, column.getWidth(), height);
        if (block.getY() < column.getY() - 0.5f) break;
        g.setColour (c.withMultipliedAlpha (p.on ? 0.9f : 0.45f));
        if (p.on) g.fillRoundedRectangle (block, round);
        else g.drawRoundedRectangle (block.reduced (0.5f), round, 1.0f);
        bottom = block.getY() - gap;
    }
}

/** What goes into the plug-ins in grey, what they add in the bands' colours, what they take away as a dotted line. */
void SplitStrip::paintSound (juce::Graphics& g, juce::Rectangle<float> r) const
{
    const auto& t = st::Theme::get();
    const auto area = r.withTrimmedTop (r.getHeight() * (getMode() == Mode::open ? 0.52f : 0.46f));
    const auto &in = changes.getInputDb(), &out = changes.getOutputDb();
    const int points = juce::jlimit (60, 220, juce::roundToInt (r.getWidth() / 2.0f));
    auto levelOf = [&] (const std::vector<float>& v, float x)
    {
        const float at = juce::jlimit (0.0f, (float) ChangesAnalyzer::numPoints - 1.001f,
                                       std::log (st::card::hzAt (x) / ChangesAnalyzer::minHz) / std::log (ChangesAnalyzer::maxHz / ChangesAnalyzer::minHz) * (float) (ChangesAnalyzer::numPoints - 1));
        const auto i = (size_t) at;
        return v[i] + (v[i + 1] - v[i]) * (at - (float) i);
    };
    auto yOf = [&] (float db) { return area.getBottom() + 2.0f - juce::jlimit (0.0f, 1.0f, (db + 78.0f) / 66.0f) * area.getHeight(); };
    std::vector<juce::Point<float>> before, after;
    for (int i = 0; i <= points; ++i)
    {
        const float x = (float) i / (float) points, px = r.getX() + x * r.getWidth();
        before.push_back ({ px, yOf (levelOf (in, x)) });
        after.push_back ({ px, yOf (levelOf (out, x)) });
    }
    auto place = [&] (float x) { return (size_t) juce::roundToInt (x * (float) points); };
    const auto sound = st::card::line (points, [&] (float x) { return before[place (x)]; });
    const auto top = st::card::line (points, [&] (float x) { const auto i = place (x); return after[i].y < before[i].y ? after[i] : before[i]; });
    auto added = top;
    for (auto i = before.rbegin(); i != before.rend(); ++i) added.lineTo (*i);
    added.closeSubPath();

    juce::ColourGradient hues (colourOf (0), r.getX(), 0.0f, colourOf (numBands() - 1), r.getRight(), 0.0f, false);
    for (int b = 1; b < numBands(); ++b)
    {
        const float x = edge (b), soft = juce::jmin (0.03f, 0.4f * (x - edge (b - 1)), 0.4f * (edge (b + 1) - x));
        hues.addColour (juce::jlimit (0.0, 1.0, (double) (x - soft)), colourOf (b - 1));
        hues.addColour (juce::jlimit (0.0, 1.0, (double) (x + soft)), colourOf (b));
    }
    g.setGradientFill (juce::ColourGradient (t.spectrum.withAlpha (0.27f), 0.0f, area.getY(), t.spectrum.withAlpha (0.03f), 0.0f, r.getBottom(), false));
    g.fillPath (st::card::filled (sound, r.getBottom() + 2.0f));
    auto soft = hues;
    soft.multiplyOpacity (0.62f);
    g.setGradientFill (soft);
    g.fillPath (added);
    g.setGradientFill (hues);
    g.strokePath (top, juce::PathStrokeType (1.3f));

    juce::Path removed;
    bool open = false;
    for (size_t i = 0; i < after.size(); ++i)
    {
        const bool less = after[i].y > before[i].y + 1.2f && after[i].y < r.getBottom();
        if (less && open) removed.lineTo (after[i]);
        else if (less) removed.startNewSubPath (after[i]);
        open = less;
    }
    if (! removed.isEmpty())
    {
        const float dashes[] = { 0.1f, 3.4f };
        juce::Path dotted;
        juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded).createDashedStroke (dotted, removed, dashes, 2);
        g.setColour (t.spectrum.withAlpha (0.6f));
        g.fillPath (dotted);
    }
}

void SplitStrip::paintPicture (juce::Graphics& g, juce::Rectangle<float> r, Mode mode)
{
    const auto& t = st::Theme::get();
    const int n = numBands();
    if (mode == Mode::small)
    {
        const bool tall = r.getHeight() > 80.0f;
        const auto a = r.withTrimmedTop (tall ? 32.0f : 26.0f).reduced (10.0f, 0.0f).withTrimmedBottom (9.0f);
        const float gap = n > 4 ? 3.0f : 5.0f, width = (a.getWidth() - gap * (float) (n - 1)) / (float) n;
        for (int b = 0; b < n; ++b)
        {
            const auto column = a.withX (a.getX() + (float) b * (width + gap)).withWidth (width);
            g.setColour (colourOf (b).withMultipliedAlpha (0.11f));
            g.fillRoundedRectangle (column, juce::jmin (6.0f, 0.5f * width));
            const float inset = n > 4 ? 2.0f : 3.0f;
            paintBlocks (g, column.reduced (inset), b, tall ? 10.0f : 6.0f);
        }
        return;
    }

    const bool open = mode == Mode::open;
    st::card::grid (g, r, false);
    paintSound (g, r);

    // the level over the bands
    juce::Path line;
    auto y = [&] (int b) { return levelY (state.bands[(size_t) b].level, r); };
    line.startNewSubPath (r.getX(), y (0));
    for (int b = 1; b < n; ++b)
    {
        const float x = r.getX() + edge (b) * r.getWidth();
        const float bend = juce::jmin (20.0f, 0.05f * r.getWidth(), 0.45f * r.getWidth() * juce::jmin (edge (b) - edge (b - 1), edge (b + 1) - edge (b)));
        g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.5f), 0.0f, r.getY(), juce::Colours::white.withAlpha (0.04f), 0.0f, r.getBottom(), false));
        g.fillRect (juce::Rectangle<float> (x - 0.5f, r.getY() + (open ? 26.0f : 0.0f), 1.0f, r.getHeight()));
        line.lineTo (x - bend, y (b - 1));
        line.cubicTo (x, y (b - 1), x, y (b), x + bend, y (b));
    }
    line.lineTo (r.getRight(), y (n - 1));
    g.setColour (t.curve);
    g.strokePath (line, juce::PathStrokeType (1.9f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const auto nameFont = st::fonts::semibold (11.5f);
    auto inkOf = [&] (const Plugin& p) { return p.on ? t.text : t.textFaint; };
    for (int b = 0; b < n; ++b)
    {
        const auto range = bandRange (b, r);
        const auto& band = state.bands[(size_t) b];
        const float centre = range.getStart() + 0.5f * range.getLength();
        const auto c = colourOf (b);

        if (const auto rack = rackArea (b, r); open && ! rack.isEmpty())
        {
            g.setGradientFill (juce::ColourGradient (t.silkFaceTop.brighter (0.12f).withAlpha (0.96f), 0.0f, rack.getY(), t.silkFace.withAlpha (0.96f), 0.0f, rack.getBottom(), false));
            g.fillRoundedRectangle (rack, 8.0f);
            g.setColour (juce::Colours::white.withAlpha (0.17f));
            g.drawRoundedRectangle (rack.reduced (0.5f), 7.5f, 1.0f);
            const int all = (int) band.plugins.size();
            for (int i = 0; i < juce::jmin (maxRows, all); ++i)
            {
                const auto row = rack.reduced (0.0f, 2.5f).withHeight (rowHeight).translated (0.0f, rowHeight * (float) i);
                const auto text = row.withTrimmedLeft (20.0f).withTrimmedRight (6.0f);
                g.setFont (nameFont);
                if (all > maxRows && i == maxRows - 1)
                {
                    g.setColour (t.silkInkQuiet);
                    g.drawText (juce::String (all - i) + " more", text, juce::Justification::centredLeft, false);
                    continue;
                }
                const auto& p = band.plugins[(size_t) i];
                const bool over = activeHandle() >= 0 && getPluginArea (b, i).contains (getMouseXYRelative().toFloat());
                if (over)
                {
                    g.setColour (juce::Colours::white.withAlpha (0.07f));
                    g.fillRoundedRectangle (row.reduced (3.0f, 0.5f), 5.0f);
                }
                const auto dot = juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ row.getX() + 11.0f, row.getCentreY() });
                g.setColour (c.withMultipliedAlpha (p.on ? 1.0f : 0.55f));
                if (p.on) g.fillEllipse (dot);
                else g.drawEllipse (dot.reduced (0.3f), 1.1f);
                g.setColour (inkOf (p));
                g.drawText (p.name, text, juce::Justification::centredLeft, true);
            }
        }
        else if (! open && range.getLength() > 58.0f)
        {
            const int all = (int) band.plugins.size();
            g.setFont (nameFont);
            for (int i = 0; i < juce::jmin (2, all); ++i)
            {
                const bool more = i == 1 && all > 2;
                g.setColour (more ? t.silkInkQuiet : inkOf (band.plugins[(size_t) i]));
                g.drawText (more ? juce::String (all - 1) + " more" : band.plugins[(size_t) i].name,
                            juce::Rectangle<float> (range.getStart() + 5.0f, r.getY() + 28.0f + 14.0f * (float) i, range.getLength() - 10.0f, 14.0f), juce::Justification::centred, true);
            }
        }
        else if (! band.plugins.empty())
        {
            const float width = juce::jmin (26.0f, range.getLength() - 6.0f), bottom = juce::jmin (r.getY() + 62.0f, y (b) - 11.0f);
            if (width > 4.0f) paintBlocks (g, juce::Rectangle<float> (centre - 0.5f * width, r.getY() + 28.0f, width, bottom - r.getY() - 28.0f), b, 5.0f);
        }

        if (open && range.getLength() < 36.0f)   // no room for a pill
        {
            const auto dot = juce::Rectangle<float> (10.0f, 10.0f).withCentre ({ centre, y (b) });
            g.setColour (b == selected || activeHandle() == b ? c.interpolatedWith (juce::Colours::white, 0.3f) : t.silkFace);
            g.fillEllipse (dot);
            g.setColour (c);
            g.drawEllipse (dot, 1.6f);
        }
        else if (range.getLength() > 30.0f) st::card::pill (g, { centre, y (b) }, c, ! open || b == selected, open, open && activeHandle() == b);
        if (open && range.getLength() > 54.0f)
        {
            const float below = juce::jmin (r.getBottom() - 8.0f, y (b) + 22.0f);
            g.setColour (t.bg1.withAlpha (0.72f));
            g.fillRoundedRectangle (juce::Rectangle<float> (50.0f, 16.0f).withCentre ({ centre, below - 4.0f }), 6.0f);
            st::card::text (g, st::card::signedText (band.level) + " dB", centre, below, 11.5f, t.text, juce::Justification::horizontallyCentred);
        }
    }

    if (open)
    {
        const auto tags = splitAreas (r);
        for (int i = 0; i < n - 1; ++i)
        {
            const auto a = tags[(size_t) i];
            const bool active = activeHandle() == n + i;
            if (a.getX() < 0.0f) continue;
            g.setColour (t.bg3.interpolatedWith (t.bg4, active ? 0.8f : 0.1f));
            g.fillRoundedRectangle (a, 7.0f);
            g.setColour (juce::Colours::white.withAlpha (active ? 0.4f : 0.22f));
            g.drawRoundedRectangle (a.reduced (0.5f), 6.5f, 1.0f);
            st::card::text (g, st::card::hzText (state.splits[(size_t) i]), a.getCentreX(), a.getCentreY() + 4.0f, 11.5f, t.text, juce::Justification::horizontallyCentred);
        }
    }
}

//==============================================================================
std::vector<st::CardView::Handle> SplitStrip::getHandles (juce::Rectangle<float> r) const
{
    auto* self = const_cast<SplitStrip*> (this);
    self->state = readState();   // where things are now, not at the last frame
    std::vector<Handle> handles;
    const int n = numBands();
    for (int b = 0; b < n; ++b)
    {
        Handle h;
        const auto range = bandRange (b, r);
        h.area = juce::Rectangle<float> (juce::jmin (42.0f, juce::jmax (16.0f, range.getLength())), 22.0f).withCentre ({ range.getStart() + 0.5f * range.getLength(), levelY (state.bands[(size_t) b].level, r) });
        h.name = getBandName (b, n) + " Level";
        h.y = &proc.bandParam (b, "level");
        h.yValue = [r] (float y) { return ((r.getY() - y) / r.getHeight() + 0.63f) / 0.24f * 24.0f; };
        h.press = [self, b] { self->selected = b; };
        handles.push_back (std::move (h));
    }
    const auto tags = splitAreas (r);
    for (int i = 0; i < n - 1; ++i)
    {
        Handle h;
        h.area = tags[(size_t) i];
        h.name = "Split " + juce::String (i + 1);
        h.x = &proc.param (ids::crossover (i));
        h.xValue = [this, r, i] (float x) { return proc.getCrossoverRange (i).clipValue (st::card::hzAt ((x - r.getX()) / r.getWidth())); };
        handles.push_back (std::move (h));
    }
    for (int b = 0; b < n; ++b)
        for (int i = 0; i < (int) state.bands[(size_t) b].plugins.size(); ++i)
        {
            const auto area = getPluginArea (b, i);
            if (area.isEmpty()) break;
            const auto& p = state.bands[(size_t) b].plugins[(size_t) i];
            Handle h;
            h.area = area;
            h.name = p.name;
            h.press = [self, b, uid = p.uid]
            {
                self->selected = b;
                for (auto& slot : self->proc.getChains().getSlots (b))
                    if (slot.uid == uid) { self->proc.getChains().setSlotBypassed (uid, ! slot.bypassed); break; }
            };
            handles.push_back (std::move (h));
        }
    return handles;
}

st::CardView::Heading SplitStrip::getHeading() const
{
    return { getBandName (selected, numBands()), juce::String (selected + 1) + " of " + juce::String (numBands()), getBandColour (selected, numBands()), {} };
}

std::vector<st::CardView::KnobSpec> SplitStrip::getKnobs() const
{
    auto db = [] (float v) { return st::card::signedText (v); };
    // the split above the band; of the highest one the split below it
    return { { &proc.bandParam (selected, "level"), "Level", {}, true, db }, { &proc.bandParam (selected, "mix"), "Mix" },
             { &proc.param (ids::crossover (juce::jmin (selected, numBands() - 2))), "Split" }, { &proc.param (ids::outputGain), "Output", {}, true, db } };
}

} // namespace stsplit
