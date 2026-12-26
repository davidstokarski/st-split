#include "SplitDisplay.h"

namespace stsplit
{

namespace
{
    constexpr float specMinDb = -84.0f;

    st::SpectrumAnalyzer::Options analyzerOptions()
    {
        st::SpectrumAnalyzer::Options o;
        o.fftOrder = 12;
        o.hopSize = 128;
        o.numDisplayPoints = ChangesAnalyzer::numPoints;   // SpectrumRaster draws all of them on the same points
        o.minHz = ChangesAnalyzer::minHz;
        o.maxHz = ChangesAnalyzer::maxHz;
        o.attack = 0.55f;
        o.releaseDbPerSec = 34.0f;
        o.smoothingPasses = 3;
        o.lowestShownDb = specMinDb - 8.0f;   // SpectrumRaster goes no lower
        return o;
    }

    constexpr float responseRangeDb = 30.0f;
    constexpr double momentaryHoldSeconds = 0.35;   // hold S / M longer than this = only while held
    const juce::StringArray slopeNames { "12 dB/oct", "24 dB/oct", "48 dB/oct" };

    constexpr float slopeRow = 33.9f;                   // centre of the slope tabs' row, below headerY
    constexpr float stripTop = 73.0f, stripBottom = 97.0f;   // that row: where a click adds a split

    using PerBand = std::array<float, kMaxBands>;

    /** Centres for `n` things that lie side by side, `gap` apart and inside lo..hi, as close as they can be to where they
        want to be. Those that are in each other's way give way evenly (least squares), so all of them move smoothly. */
    PerBand sideBySide (const PerBand& wanted, const PerBand& widths, int n, float gap, float lo, float hi)
    {
        // without the room taken by everything to its left, each place only has to be no further left than the one before
        PerBand taken {}, centres {};
        for (size_t i = 1; i < (size_t) n; ++i) taken[i] = taken[i - 1] + 0.5f * (widths[i - 1] + widths[i]) + gap;

        struct Group { float at; int size; };
        std::array<Group, kMaxBands> groups {};
        size_t used = 0;
        for (size_t i = 0; i < (size_t) n; ++i)
        {
            groups[used++] = { wanted[i] - taken[i], 1 };
            for (; used > 1 && groups[used - 2].at > groups[used - 1].at; --used)
            {
                auto &a = groups[used - 2], &b = groups[used - 1];
                a = { (a.at * (float) a.size + b.at * (float) b.size) / (float) (a.size + b.size), a.size + b.size };
            }
        }

        const auto last = (size_t) n - 1;
        const float first = lo + 0.5f * widths[0], furthest = juce::jmax (first, hi - 0.5f * widths[last] - taken[last]);
        size_t i = 0;
        for (size_t g = 0; g < used; ++g)
            for (int k = 0; k < groups[g].size; ++k, ++i) centres[i] = juce::jlimit (first, furthest, groups[g].at) + taken[i];
        return centres;
    }
}

SplitDisplay::SplitDisplay (StSplitProcessor& p)
    : proc (p), preSpectrum (p.preAnalyzer, analyzerOptions()), postSpectrum (p.postAnalyzer, analyzerOptions()),
      changes (p.chainInAnalyzer, p.chainOutAnalyzer)
{
    setOpaque (false);
    numBands = 0;
    followBands();
    addChildComponent (scene);
    setAnalyzerMode (AnalyzerMode::off);   // the editor sets the real one
    proc.getChains().addListener (this);
    clock = std::make_unique<st::FrameClock> (*this, [this] (double dt) { frame (dt); });
}

SplitDisplay::~SplitDisplay()
{
    proc.getChains().removeListener (this);
}

void SplitDisplay::setAnalyzerMode (AnalyzerMode m)
{
    analyzerMode = m;
    const bool plain = m == AnalyzerMode::post || m == AnalyzerMode::preAndPost;
    proc.preAnalyzer.setActive (m == AnalyzerMode::preAndPost);
    proc.postAnalyzer.setActive (plain);
    if (m != AnalyzerMode::changes) changesTap.reset();
    else if (changesTap == nullptr) changesTap = std::make_unique<StSplitProcessor::ChangesTap> (proc);
    if (! plain) { preSpectrum.clear(); postSpectrum.clear(); }
    changes.clear();   // its taps stand still while off: start from nothing
    raster.markDirty();
    spectrumTop = 0.0f;
    repaintAll();
}

//==============================================================================
float SplitDisplay::xForHz (float hz) const noexcept
{
    return plot.getX() + plot.getWidth() * std::log (hz / minHz) / std::log (maxHz / minHz);
}

float SplitDisplay::hzForX (float x) const noexcept
{
    const float t = juce::jlimit (0.0f, 1.0f, (x - plot.getX()) / plot.getWidth());
    return minHz * std::pow (maxHz / minHz, t);
}

float SplitDisplay::yForLevel (float db) const noexcept
{
    const float t = juce::jlimit (0.0f, 1.0f, (db - levelMin) / (levelMax - levelMin));
    return handleBottom + (handleTop - handleBottom) * t;
}

float SplitDisplay::levelForY (float y) const noexcept
{
    const float t = juce::jlimit (0.0f, 1.0f, (handleBottom - y) / (handleBottom - handleTop));
    return levelMin + (levelMax - levelMin) * t;
}

float SplitDisplay::level (int band) const
{
    return proc.apvts.getRawParameterValue (ids::band (band, "level"))->load();
}

/** Another number of bands: everything is in its new place at once (what is where has changed, there is nothing to glide). */
void SplitDisplay::followBands()
{
    const int n = proc.getNumBands();
    if (n == numBands) return;
    endDrag();
    drag = hover = {};
    hoverBand = -1;
    numBands = n;
    for (int i = 0; i < numSplits(); ++i)
    {
        xoverPos[(size_t) i].snap (proc.getCrossover (i));
        xoverHover[(size_t) i].snap (0.0f);
    }
    for (int b = 0; b < numBands; ++b)
    {
        const auto i = (size_t) b;
        handleY[i].snap (yForLevel (level (b)));
        heardAmt[i].snap (isHeard (b) ? 1.0f : 0.0f);
        hoverAmt[i].snap (0.0f);
        selectAmt[i].snap (b == selected ? 1.0f : 0.0f);
    }
    updatePlaces();
    raster.markDirty();
    repaintAll();
}

void SplitDisplay::updatePlaces()
{
    const auto n = (size_t) numBands;
    for (size_t b = 0; b < n; ++b)
    {
        const float x0 = b == 0 ? plot.getX() : xForHz (xoverPos[b - 1].current);
        const float x1 = b == n - 1 ? plot.getRight() : xForHz (xoverPos[b].current);
        places.columns[b] = { x0, juce::jmax (x0 + 1.0f, x1) };
    }

    PerBand middle {}, widths {};
    for (size_t b = 0; b < n; ++b) middle[b] = places.columns[b].getStart() + places.columns[b].getLength() * 0.5f;

    // racks: as wide as their column allows; the wide ones give some of that up if they don't all fit into the window
    constexpr float narrowest = 136.0f, widest = 230.0f, rackGap = 6.0f, edge = 10.0f;
    float extra = 0.0f, room = plot.getWidth() - 2.0f * edge - rackGap * (float) (n - 1) - narrowest * (float) n;
    for (size_t b = 0; b < n; ++b)
    {
        widths[b] = juce::jlimit (narrowest, widest, places.columns[b].getLength() - 32.0f);
        extra += widths[b] - narrowest;
    }
    if (extra > juce::jmax (0.0f, room))
        for (size_t b = 0; b < n; ++b) widths[b] = narrowest + (widths[b] - narrowest) * juce::jmax (0.0f, room) / extra;
    const auto racks = sideBySide (middle, widths, numBands, rackGap, plot.getX() + edge, plot.getRight() - edge);
    for (size_t b = 0; b < n; ++b) places.racks[b] = juce::Range<float>::withStartAndLength (racks[b] - widths[b] * 0.5f, widths[b]);

    // level handles: centred in their columns, always whole inside the window, with room for the level below them
    widths.fill (48.0f);
    places.handles = sideBySide (middle, widths, numBands, 16.0f, plot.getX() + edge, plot.getRight() - edge);

    // frequency pills: over their splits
    PerBand splits {};
    for (size_t i = 0; i + 1 < n; ++i) splits[i] = xForHz (xoverPos[i].current);
    widths.fill (69.0f);
    places.pills = sideBySide (splits, widths, numSplits(), 3.0f, plot.getX() + 7.5f, plot.getRight() - 7.5f);
}

juce::Rectangle<int> SplitDisplay::getStackArea (int band, int stackHeight) const
{
    const auto& r = places.racks[(size_t) band];
    return juce::Rectangle<float> (r.getStart(), stackTop, r.getLength(), (float) stackHeight).toNearestInt();
}

int SplitDisplay::bandAtX (float x) const
{
    for (int b = 0; b < numBands - 1; ++b)
        if (x < getBandXRange (b).getEnd()) return b;
    return numBands - 1;
}

juce::Rectangle<float> SplitDisplay::handleBounds (int b) const
{
    return juce::Rectangle<float> (48.0f, 17.6f).withCentre ({ places.handles[(size_t) b], handleY[(size_t) b].current });
}

float SplitDisplay::lineY (float x) const
{
    // level through each pill, easing from one band's level to the next around their split
    float y = handleY[0].current;
    for (int i = 0; i < numSplits(); ++i)
    {
        const float from = handleBounds (i).getRight() + 2.0f, to = handleBounds (i + 1).getX() - 2.0f;
        const float w = juce::jlimit (1.0f, 64.0f, 0.5f * (to - from));
        const float centre = juce::jlimit (from + w, juce::jmax (from + w, to - w), getBandXRange (i).getEnd());
        y += (handleY[(size_t) i + 1].current - y) * style::ease ((x - centre + w) / (2.0f * w));
    }
    return y;
}

juce::Rectangle<float> SplitDisplay::freqPill (int i) const
{
    return juce::Rectangle<float> (69.0f, 20.8f).withCentre ({ places.pills[(size_t) i], headerY + 9.5f });
}

juce::String SplitDisplay::slopeLabel (int i)
{
    return slopeNames[juce::jlimit (0, slopeNames.size() - 1, i)].upToFirstOccurrenceOf ("/", false, false);
}

juce::Rectangle<float> SplitDisplay::slopeButton (int i) const
{
    return juce::Rectangle<float> (54.4f, 16.8f).withCentre ({ freqPill (i).getCentreX(), headerY + slopeRow });
}

SplitDisplay::AddTab SplitDisplay::addTabFor (int b) const
{
    const auto range = proc.getNewSplitRange (b);
    const float x0 = b > 0 ? slopeButton (b - 1).getRight() + 6.0f : plot.getX() + 12.0f;
    const float x1 = b < numBands - 1 ? slopeButton (b).getX() - 6.0f : plot.getRight() - 12.0f;
    constexpr float width = 72.0f;
    if (range.isEmpty() || x1 - x0 < width) return {};

    const bool pointedAt = hover.target == Target::addSplit && hover.index == b;
    const auto band = getBandXRange (b);
    const float hz = range.clipValue (hzForX (pointedAt ? addX : band.getStart() + 0.5f * band.getLength()));
    const float x = juce::jlimit (x0 + 0.5f * width, x1 - 0.5f * width, xForHz (hz));
    return { juce::Rectangle<float> (width, 16.8f).withCentre ({ x, headerY + slopeRow }), hz };
}

SplitDisplay::Header SplitDisplay::headerFor (int b) const
{
    Header h;
    const float x0 = b > 0 ? freqPill (b - 1).getRight() + 6.5f : plot.getX() + 16.0f;
    const float x1 = b < numBands - 1 ? freqPill (b).getX() - 8.0f : plot.getRight() - 16.0f;
    const float room = x1 - x0, nameW = 12.0f + st::fonts::stringWidth (st::fonts::semibold (13.6f), getBandName (b, numBands)) + 2.0f;
    h.visible = room >= nameW;
    if (! h.visible) return h;
    h.name = { x0, headerY, nameW, 19.0f };

    constexpr float tabs = 10.0f + 22.4f + 4.8f + 22.4f;
    h.rangeText = proc.getBandRangeText (b);
    const float rangeW = st::fonts::stringWidth (st::fonts::medium (13.1f), h.rangeText) + 2.0f;
    float x = h.name.getRight();
    if (room >= nameW + 5.5f + rangeW + tabs)
    {
        h.range = { x + 5.5f, headerY, rangeW, 19.0f };
        x = h.range.getRight();
    }
    h.buttons = x + tabs <= x1 + 0.5f;
    h.solo = { x + 10.0f, headerY, 22.4f, 19.2f };
    h.mute = h.solo.translated (27.2f, 0.0f);
    return h;
}

bool SplitDisplay::isHeard (int b) const
{
    bool anySolo = false;
    for (int i = 0; i < numBands; ++i) anySolo |= flag (i, "solo");
    return ! flag (b, "mute") && (! anySolo || flag (b, "solo"));
}

juce::Colour SplitDisplay::handleColour (int b) const
{
    const auto off = st::Theme::get().textFaint.withMultipliedAlpha (0.75f);
    return flag (b, "bypass") ? off : off.interpolatedWith (colourOf (b), heardAmt[(size_t) b].current);
}

SplitDisplay::Hit SplitDisplay::hitTestAt (juce::Point<float> p) const
{
    if (! plot.contains (p) || p.y < (float) st::EditorBase::headerHeight) return {};

    for (int i = 0; i < numSplits(); ++i)
    {
        if (freqPill (i).expanded (2.0f).contains (p))   return { Target::crossover, i };
        if (slopeButton (i).expanded (2.0f).contains (p)) return { Target::slope, i };
    }

    for (int b = 0; b < numBands; ++b)
    {
        if (handleBounds (b).expanded (4.0f).contains (p)) return { Target::handle, b };
        const auto h = headerFor (b);
        if (h.buttons && (b == selected || hoverAmt[(size_t) b].current > 0.05f || flag (b, "solo") || flag (b, "mute")))
        {
            if (h.solo.expanded (2.0f).contains (p)) return { Target::solo, b };
            if (h.mute.expanded (2.0f).contains (p)) return { Target::mute, b };
        }
    }

    for (int i = 0; i < numSplits(); ++i)
        if (std::abs (getBandXRange (i).getEnd() - p.x) < 6.0f && p.y < floorY())
            return { Target::crossover, i };

    const int band = bandAtX (p.x);
    if (p.y >= stripTop && p.y < stripBottom && ! addTabFor (band).bounds.isEmpty()) return { Target::addSplit, band };
    return { Target::bandBody, band };
}

//==============================================================================
void SplitDisplay::resized()
{
    plot = getLocalBounds().toFloat();
    scene.setBounds (getLocalBounds());
    raster.setGeometry (plot.withTrimmedTop (48.0f).withBottom (floorY()), minHz, maxHz, specMinDb);
    updatePlaces();
    for (int b = 0; b < numBands; ++b)
        handleY[(size_t) b].snap (yForLevel (level (b)));
    shownCurves.clear();
    raster.markDirty();
    spectrumTop = 0.0f;
    repaintAll();
}

void SplitDisplay::rebuildResponses()
{
    const double rate = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
    if (! juce::exactlyEqual (rate, curvesRate)) curves.prepare (curvesRate = rate, 1, 1);
    curves.setNumBands (numBands);
    curves.setSlope ((st::dsp::Crossover::Slope) juce::jlimit (0, 2, juce::roundToInt (proc.apvts.getRawParameterValue (ids::slope)->load())));
    for (int i = 0; i < numSplits(); ++i) curves.setCrossoverFrequency (i, proc.getCrossover (i));

    for (int b = 0; b < numBands; ++b)
        for (int k = 0; k < Responses::numPoints; ++k)
        {
            const float mag = curves.getBandMagnitude (b, hzForX (plot.getX() + plot.getWidth() * (float) k / (float) (Responses::numPoints - 1)));
            responses.db[(size_t) b][(size_t) k] = juce::jmax (-responseRangeDb - 4.0f, juce::Decibels::gainToDecibels (mag, -100.0f));
        }
    responses.dirty = true;
}

void SplitDisplay::frame (double dt)
{
    followBands();
    bool changed = false;       // something in front of the analyser
    bool newSpectrum = false;   // the analyser, or the bands' colours in it
    if (analyzerMode == AnalyzerMode::changes) newSpectrum = changes.update (dt);
    else if (analyzerMode != AnalyzerMode::off)
    {
        newSpectrum = postSpectrum.update (dt);
        if (analyzerMode == AnalyzerMode::preAndPost) newSpectrum |= preSpectrum.update (dt);
    }

    for (int b = 0; b < numBands; ++b)
    {
        const auto i = (size_t) b;
        handleY[i].setTarget (yForLevel (level (b)));
        changed |= handleY[i].tick (dt, drag.index == b && drag.target == Target::handle ? 60.0f : 18.0f);
        hoverAmt[i].setTarget (hoverBand == b && hover.target != Target::none ? 1.0f : 0.0f);
        changed |= hoverAmt[i].tick (dt, 16.0f);
        selectAmt[i].setTarget (b == selected ? 1.0f : 0.0f);
        changed |= selectAmt[i].tick (dt, 10.0f);
        heardAmt[i].setTarget (isHeard (b) ? 1.0f : 0.0f);
        if (heardAmt[i].tick (dt, 12.0f)) changed = newSpectrum = true;
    }

    for (int i = 0; i < numSplits(); ++i)
    {
        const bool on = ((hover.target == Target::crossover || hover.target == Target::slope) && hover.index == i)
                     || (drag.target == Target::crossover && drag.index == i);
        xoverHover[(size_t) i].setTarget (on ? 1.0f : 0.0f);
        changed |= xoverHover[(size_t) i].tick (dt, 18.0f);
        xoverPos[(size_t) i].setTarget (proc.getCrossover (i));
        if (xoverPos[(size_t) i].tick (dt, drag.target == Target::crossover || dragAxis == Axis::horizontal ? 80.0f : 20.0f)) changed = newSpectrum = true;
    }

    updatePlaces();
    addAmt.setTarget (hover.target == Target::addSplit ? 1.0f : 0.0f);
    changed |= addAmt.tick (dt, 18.0f);

    juce::Array<float> curveSettings { (float) numBands, proc.apvts.getRawParameterValue (ids::slope)->load(), (float) proc.getSampleRate() };
    for (int i = 0; i < numSplits(); ++i) curveSettings.add (proc.getCrossover (i));
    if (curveSettings != shownCurves)
    {
        shownCurves.swapWith (curveSettings);
        rebuildResponses();
        changed = true;
    }

    // what is shown as text or a switch and has no animation of its own
    juce::Array<float> state;
    for (int b = 0; b < numBands; ++b)
        for (auto* s : { "level", "solo", "mute", "bypass" })
            state.add (proc.apvts.getRawParameterValue (ids::band (b, s))->load());
    for (int i = 0; i < numSplits(); ++i) state.add (proc.getCrossover (i));
    for (auto v : { (float) hover.target, (float) hover.index, (float) drag.target, (float) drag.index, (float) dragAxis, hover.target == Target::addSplit ? addX : 0.0f }) state.add (v);
    if (state != shownState) { shownState.swapWith (state); changed = true; }

    if (onFrame) onFrame (dt);
    if (changed) repaintAll();
    if (newSpectrum && analyzerMode != AnalyzerMode::off)
    {
        // only from where the picture begins, or began, and as much more as the glass spreads it
        constexpr float blur = 16.0f;
        const float top = raster.update (spectrumLook(), spectrumLevels());
        repaint (plot.withTop (juce::jmax (0.0f, juce::jmin (top, spectrumTop) - blur)).withBottom (floorY()).getSmallestIntegerContainer());
        spectrumTop = top;
        ++sceneVersion;
    }
}

//==============================================================================
void SplitDisplay::paint (juce::Graphics& g)
{
    drawSpectrum (g);
    front.draw (g, *this, getLocalBounds(), frontVersion, [this] (juce::Graphics& p) { drawFront (p); });
}

void SplitDisplay::drawFront (juce::Graphics& g)
{
    drawResponses (g);
    drawSplitLines (g);
    drawScale (g);
    drawLevelLine (g);
    drawHandles (g);
    drawHeaders (g);
    drawAddTabs (g);
    drawSplitTabs (g);
}

SpectrumRaster::Look SplitDisplay::spectrumLook() const
{
    const auto& t = st::Theme::get();
    SpectrumRaster::Look look;
    look.line = t.spectrum;
    look.body = t.spectrum.interpolatedWith (t.bg1, 0.4f);
    look.numBands = numBands;
    for (int b = 0; b < numBands; ++b)
    {
        look.bands[(size_t) b] = colourOf (b);
        look.strength[(size_t) b] = 0.3f + 0.7f * heardAmt[(size_t) b].current;
    }
    for (int i = 0; i < numSplits(); ++i) look.splits[(size_t) i] = getBandXRange (i).getEnd();
    return look;
}

SpectrumRaster::Levels SplitDisplay::spectrumLevels() const
{
    if (analyzerMode == AnalyzerMode::changes) return { &changes.getInputDb(), &changes.getOutputDb(), nullptr };
    return { &postSpectrum.getLevelsDb(), nullptr, analyzerMode == AnalyzerMode::preAndPost ? &preSpectrum.getLevelsDb() : nullptr };
}

void SplitDisplay::drawSpectrum (juce::Graphics& g)
{
    if (analyzerMode != AnalyzerMode::off) raster.draw (g, spectrumLook(), spectrumLevels());
}

void SplitDisplay::drawResponses (juce::Graphics& g)
{
    constexpr float above = 2.0f;   // room for the line's thickness over 0 dB
    const juce::Rectangle<float> area (plot.getX(), floorY() - Responses::height - above, plot.getWidth(), Responses::height + above);
    const float scale = juce::jlimit (1.0f, 2.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const int w = juce::roundToInt (area.getWidth() * scale), h = juce::roundToInt (area.getHeight() * scale);
    if (w < 2 || h < 2) return;

    for (int b = 0; b < numBands; ++b)
    {
        const float a = (0.15f + 0.19f * heardAmt[(size_t) b].current) * (1.0f + 0.35f * hoverAmt[(size_t) b].current);
        if (std::abs (a - responses.alpha[(size_t) b]) > 0.002f) { responses.alpha[(size_t) b] = a; responses.dirty = true; }
    }
    if (responses.image.getWidth() != w || responses.image.getHeight() != h)
    {
        responses.image = juce::Image (juce::Image::ARGB, w, h, true);
        responses.dirty = true;
    }
    if (responses.dirty)
    {
        responses.dirty = false;
        responses.image.clear (responses.image.getBounds());
        juce::Image::BitmapData bd (responses.image, juce::Image::BitmapData::readWrite);
        const raster::Canvas canvas (bd);
        raster::Stroker stroker;
        std::vector<float> y ((size_t) w), fade ((size_t) h);
        for (int row = 0; row < h; ++row)   // thins out downwards
        {
            const float t = (float) row / (float) h;
            fade[(size_t) row] = t < 0.3f ? 1.0f - 0.5f * t : juce::jmax (0.0f, 0.85f * (0.985f - t) / 0.685f);
        }
        for (int b = 0; b < numBands; ++b)
        {
            for (int x = 0; x < w; ++x)
            {
                const float at = ((float) x + 0.5f) / (float) w * (float) (Responses::numPoints - 1);
                const int k = juce::jlimit (0, Responses::numPoints - 2, (int) at);
                const auto& db = responses.db[(size_t) b];
                y[(size_t) x] = scale * (above - Responses::height * (db[(size_t) k] + (db[(size_t) k + 1] - db[(size_t) k]) * (at - (float) k)) / responseRangeDb);
            }
            const auto ink = colourOf (b).getARGB() | 0xff000000u;
            stroker.draw (canvas, y, scale, fade, nullptr, [ink, alpha = responses.alpha[(size_t) b]] (int, juce::uint32& c, float& a) { c = ink; a = alpha; });
        }
    }
    g.setOpacity (1.0f);
    g.drawImage (responses.image, area, juce::RectanglePlacement::stretchToFit);
}

void SplitDisplay::drawSplitLines (juce::Graphics& g)
{
    for (int i = 0; i < numSplits(); ++i)
    {
        const float a = 1.0f + 0.8f * xoverHover[(size_t) i].current;
        const float x = juce::jlimit (plot.getX() + 0.5f, plot.getRight() - 0.5f, xForHz (xoverPos[(size_t) i].current));
        const float top = (float) st::EditorBase::headerHeight, bottom = floorY();
        const auto white = juce::Colours::white;
        juce::ColourGradient fade (white.withAlpha (0.1f), 0.0f, top, white.withAlpha (0.0f), 0.0f, bottom, false);
        fade.addColour (0.12, white.withAlpha (0.4f * a));
        fade.addColour (0.75, white.withAlpha (0.24f * a));
        g.setGradientFill (fade);
        g.fillRect (juce::Rectangle<float> (x - 0.5f, top, 1.0f, bottom - top));
    }
}

void SplitDisplay::drawScale (juce::Graphics& g)
{
    // Frequency scale along the bottom of the display, above the footer.
    g.setFont (st::fonts::medium (11.6f));
    g.setColour (st::Theme::get().textFaint);
    for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        g.drawText (hz >= 1000.0f ? juce::String ((int) (hz / 1000.0f)) + "k" : juce::String ((int) hz),
                    juce::Rectangle<float> (40.0f, scaleHeight).withCentre ({ xForHz (hz), floorY() + scaleHeight * 0.5f }),
                    juce::Justification::centred, false);
}

void SplitDisplay::drawLevelLine (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    juce::Path line;
    line.preallocateSpace (1100);
    line.startNewSubPath (plot.getX() - 2.0f, lineY (plot.getX()));
    for (float x = plot.getX() + 3.0f; x < plot.getRight() + 3.0f; x += 3.0f) line.lineTo (x, lineY (x));

    // soft shadow just below
    const auto below = juce::AffineTransform::translation (0.0f, 2.0f);
    for (const auto& [width, alpha] : { std::pair { 8.5f, 0.10f }, std::pair { 6.0f, 0.13f }, std::pair { 3.6f, 0.18f } })
    {
        g.setColour (juce::Colours::black.withAlpha (alpha));
        g.strokePath (line, juce::PathStrokeType (width, juce::PathStrokeType::curved), below);
    }

    // warm white, with a little of each band's colour around its pill; dimmer over a band that isn't heard
    juce::ColourGradient ink;
    ink.point1 = { plot.getX(), 0.0f };
    ink.point2 = { plot.getRight(), 0.0f };
    auto heard = [&] (int b) { return flag (b, "bypass") ? 0.0f : heardAmt[(size_t) b].current; };
    auto shade = [&] (int b) { return 0.45f + 0.55f * heard (b); };
    ink.addColour (0.0, t.curve.withAlpha (shade (0)));
    for (int b = 0; b < numBands; ++b)
        ink.addColour (juce::jlimit (0.001, 0.999, (double) ((handleBounds (b).getCentreX() - plot.getX()) / plot.getWidth())),
                       t.curve.interpolatedWith (colourOf (b), 0.3f * heard (b)).withAlpha (shade (b)));
    ink.addColour (1.0, t.curve.withAlpha (shade (numBands - 1)));
    g.setGradientFill (ink);
    g.strokePath (line, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved));
}

void SplitDisplay::drawHandles (juce::Graphics& g)
{
    const auto& t = st::Theme::get();

    for (int b = 0; b < numBands; ++b)
    {
        const auto i = (size_t) b;
        const float sel = selectAmt[i].current;
        const bool dragging = drag.index == b && drag.target == Target::handle;
        const bool over = dragging || (hover.target == Target::handle && hover.index == b);
        const auto colour = handleColour (b);
        const auto pill = handleBounds (b);
        const auto centre = pill.getCentre();
        const float r = pill.getHeight() * 0.5f;

        // the pill: outlined, filled while its band is selected
        st::paint::softShadow (g, pill.translated (0.0f, 2.0f), r, 5.0f, 0.5f);
        g.setColour (t.bg1.interpolatedWith (t.bg2, 0.6f));
        g.fillRoundedRectangle (pill, r);
        g.setColour (colour.withMultipliedAlpha (0.28f * sel + (over ? 0.12f : 0.0f) + (dragging ? 0.08f : 0.0f)));
        g.fillRoundedRectangle (pill, r);
        g.setColour (colour.withMultipliedAlpha (juce::jmin (1.0f, 0.65f + 0.35f * sel + (over ? 0.3f : 0.0f))));
        g.drawRoundedRectangle (pill, r, 1.1f + 0.35f * sel);
        g.setColour (colour.interpolatedWith (t.curve, sel));
        g.fillRoundedRectangle (juce::Rectangle<float> (17.6f, 1.6f).withCentre (centre), 0.8f);

        // the level below it, on a soft dark plate: peaks pass behind it and it stays readable
        const bool inBetween = b > 0 && b < numBands - 1;
        auto text = ! dragging || dragAxis != Axis::horizontal ? st::params::formatDb (level (b))
                  : inBetween ? proc.getBandRangeText (b) : st::params::formatHz (proc.getCrossover (juce::jmin (b, numSplits() - 1)));
        const bool bypassed = flag (b, "bypass"), muted = flag (b, "mute");
        if (bypassed || muted) text << "  " << (muted ? "Muted" : "Off");
        g.setFont (st::fonts::semibold (12.3f));
        const float w = st::fonts::stringWidth (g.getCurrentFont(), text) + 12.0f;
        const auto plate = juce::Rectangle<float> (w, 15.0f).withCentre ({ juce::jlimit (plot.getX() + w * 0.5f + 4.0f, plot.getRight() - w * 0.5f - 4.0f, centre.x), centre.y + 20.6f });
        for (float grow : { 3.0f, 1.5f, 0.0f })
        {
            g.setColour (t.bg0.withAlpha (grow > 2.0f ? 0.16f : grow > 1.0f ? 0.24f : 0.52f));
            g.fillRoundedRectangle (plate.expanded (grow), 5.0f + grow);
        }
        g.setColour (style::quietInk().interpolatedWith (t.text, juce::jmax (0.85f * sel, over ? 1.0f : 0.0f)));
        g.drawText (text, plate.expanded (6.0f, 2.0f), juce::Justification::centred, false);
    }
}

void SplitDisplay::drawHeaders (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    for (int b = 0; b < numBands; ++b)
    {
        const auto h = headerFor (b);
        if (! h.visible) continue;
        const float sel = selectAmt[(size_t) b].current, lit = juce::jmax (sel, hoverAmt[(size_t) b].current);

        g.setColour (handleColour (b));
        g.fillEllipse (juce::Rectangle<float> (6.4f, 6.4f).withCentre ({ h.name.getX() + 3.2f, h.name.getCentreY() }));
        g.setFont (st::fonts::semibold (13.6f));
        g.setColour (style::captionInk().interpolatedWith (t.text, lit));
        g.drawText (getBandName (b, numBands), h.name.withTrimmedLeft (12.0f).expanded (2.0f, 0.0f).translated (2.0f, 0.0f), juce::Justification::centredLeft, false);
        if (! h.range.isEmpty())
        {
            g.setFont (st::fonts::medium (13.1f));
            g.setColour (t.textFaint.interpolatedWith (style::quietInk(), lit));
            g.drawText (h.rangeText, h.range.withTrimmedRight (-4.0f), juce::Justification::centredLeft, false);
        }

        const bool solo = flag (b, "solo"), mute = flag (b, "mute");
        const float shown = ! h.buttons ? 0.0f : solo || mute ? 1.0f : lit;
        if (shown < 0.02f) continue;
        auto tab = [&] (juce::Rectangle<float> r, const char* txt, bool on, Target target)
        {
            const bool hot = hover.target == target && hover.index == b;
            style::paintTab (g, r, 5.6f, hot ? 1.0f : 0.0f, on ? colourOf (b) : juce::Colour(), shown);
            g.setFont (st::fonts::bold (12.0f));
            g.setColour ((on ? colourOf (b).interpolatedWith (juce::Colours::white, 0.35f) : hot ? t.text : style::quietInk()).withMultipliedAlpha (shown));
            g.drawText (txt, r, juce::Justification::centred, false);
        };
        tab (h.solo, "S", solo, Target::solo);
        tab (h.mute, "M", mute, Target::mute);
    }
}

void SplitDisplay::drawAddTabs (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    for (int b = 0; b < numBands; ++b)
    {
        const auto i = (size_t) b;
        const bool pointedAt = hover.target == Target::addSplit && hover.index == b;
        const float shown = pointedAt ? 1.0f : juce::jmax (selectAmt[i].current, hoverAmt[i].current);
        if (shown < 0.02f) continue;
        const auto tab = addTabFor (b);
        if (tab.bounds.isEmpty()) continue;

        if (pointedAt)   // where it would go: a split line that isn't there yet
        {
            const float x = xForHz (tab.hz), top = tab.bounds.getBottom(), bottom = floorY();
            juce::ColourGradient fade (juce::Colours::white.withAlpha (0.3f * addAmt.current), 0.0f, top, juce::Colours::white.withAlpha (0.0f), 0.0f, bottom, false);
            g.setGradientFill (fade);
            for (float y = top + 3.0f; y < bottom; y += 7.0f) g.fillRect (juce::Rectangle<float> (x - 0.5f, y, 1.0f, 3.5f));
        }

        style::paintTab (g, tab.bounds, 5.6f, pointedAt ? 1.0f : 0.0f, {}, shown * (pointedAt ? 1.0f : 0.8f));
        const auto ink = (pointedAt ? t.text : style::quietInk()).withMultipliedAlpha (shown);
        const auto text = pointedAt ? st::params::formatHz (tab.hz) : juce::String ("Split");
        g.setFont (st::fonts::semibold (11.5f));
        const float w = st::fonts::stringWidth (g.getCurrentFont(), text) + 1.0f, x0 = tab.bounds.getCentreX() - 0.5f * (w + 12.0f);
        g.setOpacity (1.0f);
        st::icons::draw (g, st::icons::Icon::plus, juce::Rectangle<float> (8.6f, 8.6f).withCentre ({ x0 + 4.3f, tab.bounds.getCentreY() }), ink, 1.9f);
        g.setColour (ink);
        g.drawText (text, juce::Rectangle<float> (x0 + 12.0f, tab.bounds.getY(), w + 2.0f, tab.bounds.getHeight()), juce::Justification::centredLeft, false);
    }
}

void SplitDisplay::drawSplitTabs (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    for (int i = 0; i < numSplits(); ++i)
    {
        // frequency pill: the split's handle (drag, double-click to type, Cmd-click to reset)
        const auto pill = freqPill (i), slope = slopeButton (i);
        st::paint::softShadow (g, pill.translated (0.0f, 1.5f), 7.2f, 4.0f, 0.5f);
        style::paintTab (g, pill, 7.2f, 0.45f + 0.55f * xoverHover[(size_t) i].current);
        g.setFont (st::fonts::semibold (13.4f));
        g.setColour (t.text);
        g.drawText (st::params::formatHz (proc.getCrossover (i)), pill, juce::Justification::centred, false);

        // slope tab: opens the slopes
        const bool hot = hover.target == Target::slope && hover.index == i;
        const int slopeIndex = juce::roundToInt (proc.apvts.getRawParameterValue (ids::slope)->load());
        g.setColour (t.bg1.interpolatedWith (t.bg3, hot ? 1.0f : 0.3f));
        g.fillRoundedRectangle (slope, 5.6f);
        g.setColour (juce::Colours::white.withAlpha (hot ? 0.22f : 0.11f));
        g.drawRoundedRectangle (slope.reduced (0.4f), 5.2f, 0.8f);
        g.setFont (st::fonts::semibold (11.5f));
        g.setColour (hot ? t.text : style::quietInk());
        g.drawText (slopeLabel (slopeIndex), slope.translated (-4.0f, 0.0f), juce::Justification::centred, false);
        st::paint::menuArrow (g, { slope.getCentreX() + 17.6f, slope.getCentreY() }, hot ? t.text : t.textDim, 7.0f);
    }
}

//==============================================================================
void SplitDisplay::mouseMove (const juce::MouseEvent& e)
{
    updateHover (e.position);
}

void SplitDisplay::updateHover (juce::Point<float> p)
{
    const auto h = hitTestAt (p);
    hoverBand = h.target == Target::none ? -1 : bandAtX (p.x);
    addX = p.x;
    if (h.target != hover.target || h.index != hover.index)
    {
        hover = h;
        setMouseCursor (h.target == Target::crossover ? juce::MouseCursor::LeftRightResizeCursor
                      : h.target == Target::handle ? juce::MouseCursor::DraggingHandCursor
                      : h.target == Target::slope || h.target == Target::solo || h.target == Target::mute || h.target == Target::addSplit ? juce::MouseCursor::PointingHandCursor
                      : juce::MouseCursor::NormalCursor);
    }
}

void SplitDisplay::mouseExit (const juce::MouseEvent&)
{
    hover = {};
    hoverBand = -1;
}

void SplitDisplay::resetParam (juce::RangedAudioParameter& p)
{
    p.beginChangeGesture();
    p.setValueNotifyingHost (p.getDefaultValue());
    p.endChangeGesture();
}

void SplitDisplay::toggleBandFlag (int band, const char* suffix, bool exclusive)
{
    auto& p = proc.bandParam (band, suffix);
    const bool turnOn = p.getValue() < 0.5f || exclusive;
    proc.undoManager.beginNewTransaction (juce::String (suffix).substring (0, 1).toUpperCase() + juce::String (suffix).substring (1));
    for (int b = 0; b < numBands; ++b)
    {
        auto& q = proc.bandParam (b, suffix);
        const float v = b == band ? (turnOn ? 1.0f : 0.0f) : (exclusive ? 0.0f : q.getValue());
        if (! juce::exactlyEqual (q.getValue(), v))
        {
            q.beginChangeGesture();
            q.setValueNotifyingHost (v);
            q.endChangeGesture();
        }
    }
}

void SplitDisplay::beginDrag (std::initializer_list<juce::RangedAudioParameter*> params)
{
    endDrag();
    for (auto* p : params)
    {
        dragParams.add (p);
        p->beginChangeGesture();
    }
}

void SplitDisplay::endDrag()
{
    for (auto* p : dragParams) p->endChangeGesture();
    dragParams.clearQuick();
}

void SplitDisplay::selectBand (int band)
{
    selected = band;
    if (onBandSelected) onBandSelected (band);
}

void SplitDisplay::addSplit (float hz)
{
    const int added = proc.addSplit (hz);
    if (added < 0) return;
    followBands();
    selectBand (added);
}

void SplitDisplay::removeSplit (int split, int keepBand)
{
    proc.removeSplit (split, keepBand);
    followBands();
    selectBand (juce::jmin (split, numBands - 1));
}

int SplitDisplay::bandToKeep (int split) const
{
    const bool low = proc.getChains().getNumSlots (split) > 0, high = proc.getChains().getNumSlots (split + 1) > 0;
    return low && high ? -1 : high ? split + 1 : split;
}

void SplitDisplay::mouseDown (const juce::MouseEvent& e)
{
    // the second click of a double-click that has just added a split is not one on that split
    if (std::exchange (addedByClick, false) && e.getNumberOfClicks() > 1) { drag = {}; return; }

    drag = hitTestAt (e.position);
    dragStart = e.position;
    endDrag();
    dragAxis = Axis::undecided;
    if (drag.target == Target::none) return;

    const bool onSplit = drag.target == Target::crossover || drag.target == Target::slope;
    if (! onSplit && selected != drag.index) selectBand (drag.index);

    if (e.mods.isPopupMenu())
    {
        const int index = std::exchange (drag, Hit()).index;
        if (onSplit) showSplitMenu (index);
        else showBandMenu (index, e.position.x);
        return;
    }

    switch (drag.target)
    {
        case Target::solo:
        case Target::mute:
            // click toggles; held longer than a moment it only applies while held
            toggleBandFlag (drag.index, drag.target == Target::solo ? "solo" : "mute", e.mods.isCommandDown());
            pressTime = juce::Time::getMillisecondCounterHiRes() * 0.001;
            pressToggled = true;
            return;

        case Target::slope:
        case Target::addSplit:
            return;   // on mouse up

        case Target::crossover:
            if (e.mods.isCommandDown()) { proc.setCrossover (drag.index, defaults::crossovers[drag.index], true); drag = {}; return; }
            proc.undoManager.beginNewTransaction ("Move split");
            beginDrag ({ &proc.param (ids::crossover (drag.index)) });
            return;

        case Target::handle:
            if (e.mods.isCommandDown()) { resetParam (proc.bandParam (drag.index, "level")); drag = {}; return; }
            [[fallthrough]];
        case Target::bandBody:
            proc.undoManager.beginNewTransaction ("Band level");
            beginDrag ({ &proc.bandParam (drag.index, "level") });
            dragStartValue = level (drag.index);
            for (int i = 0; i < numSplits(); ++i) dragStartXover[(size_t) i] = proc.getCrossover (i);
            return;

        case Target::none:
            return;
    }
}

void SplitDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (drag.target == Target::addSplit) { updateHover (e.position); return; }
    if (dragParams.isEmpty()) return;
    const bool fine = e.mods.isShiftDown();

    if (drag.target == Target::crossover)
    {
        const float x = fine ? dragStart.x + (e.position.x - dragStart.x) * 0.2f : e.position.x;
        proc.setCrossover (drag.index, hzForX (x), false);
        return;
    }

    const auto delta = e.position - dragStart;
    const int below = juce::jmax (0, drag.index - 1), above = juce::jmin (numSplits() - 1, drag.index);   // the band's splits: one or two
    if (drag.target == Target::handle && dragAxis == Axis::undecided && delta.getDistanceFromOrigin() > 4.0f)
    {
        dragAxis = std::abs (delta.x) > std::abs (delta.y) ? Axis::horizontal : Axis::vertical;
        if (dragAxis == Axis::horizontal)
        {
            // sideways moves the band's split(s): restore the level and switch the gesture over
            dragParams[0]->setValueNotifyingHost (dragParams[0]->convertTo0to1 (dragStartValue));
            if (below == above) beginDrag ({ &proc.param (ids::crossover (below)) });
            else                beginDrag ({ &proc.param (ids::crossover (below)), &proc.param (ids::crossover (above)) });
            proc.undoManager.beginNewTransaction ("Move split");
        }
    }

    if (dragAxis == Axis::horizontal)
    {
        // both by the same ratio, so the band stays as wide as it is; it stops where the first of them has to
        const float octaves = (fine ? 0.2f : 1.0f) * delta.x / plot.getWidth() * std::log2 (maxHz / minHz);
        const float from = dragStartXover[(size_t) below], to = dragStartXover[(size_t) above];
        const float ratio = juce::jmax (proc.getCrossoverRange (below).getStart() / from,
                                        juce::jmin (proc.getCrossoverRange (above).getEnd() / to, std::pow (2.0f, octaves)));
        // the one in front first: they keep their distance from each other
        const bool up = to * ratio > proc.getCrossover (above);
        proc.setCrossover (up ? above : below, (up ? to : from) * ratio, false);
        if (below != above) proc.setCrossover (up ? below : above, (up ? from : to) * ratio, false);
        return;
    }

    float db;
    if (drag.target == Target::handle)
        db = levelForY (yForLevel (dragStartValue) + delta.y * (fine ? 0.2f : 1.0f));
    else
        db = dragStartValue - delta.y * (fine ? 0.04f : 0.2f);
    dragParams[0]->setValueNotifyingHost (dragParams[0]->convertTo0to1 (juce::jlimit (levelMin, levelMax, db)));
}

void SplitDisplay::mouseUp (const juce::MouseEvent& e)
{
    if ((drag.target == Target::solo || drag.target == Target::mute) && pressToggled)
    {
        // held: momentary, so undo the toggle on release (not after an exclusive Cmd-click)
        if (juce::Time::getMillisecondCounterHiRes() * 0.001 - pressTime > momentaryHoldSeconds && ! e.mods.isCommandDown())
            toggleBandFlag (drag.index, drag.target == Target::solo ? "solo" : "mute", false);
        pressToggled = false;
    }
    else if (drag.target == Target::slope && slopeButton (drag.index).expanded (2.0f).contains (e.position))
        showSplitMenu (drag.index);
    else if (const auto h = hitTestAt (e.position); drag.target == Target::addSplit && h.target == Target::addSplit && h.index == drag.index)
    {
        addSplit (hzForX (e.position.x));
        addedByClick = true;
        updateHover (e.position);
    }

    endDrag();
    drag = {};
    dragAxis = Axis::undecided;
}

void SplitDisplay::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (drag.target == Target::none) return;   // see mouseDown
    const auto h = hitTestAt (e.position);
    if (h.target == Target::handle)          promptLevel (h.index);
    else if (h.target == Target::crossover)  promptFrequency (h.index);
    else if (h.target == Target::bandBody && onAddPluginRequested) onAddPluginRequested (h.index);
}

void SplitDisplay::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto h = hitTestAt (e.position);
    const float dy = (std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX) * (w.isReversed ? -1.0f : 1.0f);

    if (h.target == Target::crossover)
    {
        proc.setCrossover (h.index, proc.getCrossover (h.index) * std::pow (2.0f, dy * (e.mods.isShiftDown() ? 0.05f : 0.3f)), true);
        return;
    }
    if (h.target != Target::bandBody && h.target != Target::handle) return;

    auto& p = proc.bandParam (h.index, "level");
    const float db = p.convertFrom0to1 (p.getValue()) + dy * (e.mods.isShiftDown() ? 0.5f : 3.0f);
    p.beginChangeGesture();
    p.setValueNotifyingHost (p.convertTo0to1 (juce::jlimit (levelMin, levelMax, db)));
    p.endChangeGesture();
}

//==============================================================================
void SplitDisplay::promptLevel (int band)
{
    if (auto* parent = getParentComponent())
        st::TextPrompt::show (*parent, getBandName (band, numBands) + " level", proc.bandParam (band, "level").getCurrentValueAsText(), "Set",
                              [safe = juce::Component::SafePointer<SplitDisplay> (this), band] (const juce::String& s)
        {
            if (safe == nullptr) return;
            auto& prm = safe->proc.bandParam (band, "level");
            prm.beginChangeGesture();
            prm.setValueNotifyingHost (prm.convertTo0to1 (juce::jlimit (levelMin, levelMax, st::params::parseDb (s))));
            prm.endChangeGesture();
        });
}

void SplitDisplay::promptFrequency (int split)
{
    if (auto* parent = getParentComponent())
        st::TextPrompt::show (*parent, "Split frequency", st::params::formatHz (proc.getCrossover (split)), "Set",
                              [safe = juce::Component::SafePointer<SplitDisplay> (this), split] (const juce::String& s)
        {
            const float hz = st::params::parseHz (s);
            if (safe != nullptr && hz > 0.0f) safe->proc.setCrossover (split, hz, true);
        });
}

void SplitDisplay::showSplitMenu (int split)
{
    auto safe = juce::Component::SafePointer<SplitDisplay> (this);
    auto& p = proc.param (ids::slope);
    const int current = juce::jlimit (0, 2, juce::roundToInt (p.convertFrom0to1 (p.getValue())));
    juce::PopupMenu m;
    m.addSectionHeader (numSplits() > 1 ? "Slope of all splits" : "Split slope");
    for (int i = 0; i < slopeNames.size(); ++i)
        m.addItem (slopeNames[i], true, i == current, [safe, i]
        {
            if (safe == nullptr) return;
            auto& prm = safe->proc.param (ids::slope);
            prm.beginChangeGesture();
            prm.setValueNotifyingHost (prm.convertTo0to1 ((float) i));
            prm.endChangeGesture();
        });

    // One of the two bands goes. Plug-ins never go without the menu saying so.
    m.addSeparator();
    auto remove = [safe, split, n = numBands] (int keep) { return [safe, split, n, keep] { if (safe != nullptr && safe->numBands == n) safe->removeSplit (split, keep); }; };
    if (const int keep = bandToKeep (split); keep >= 0 || numBands <= kMinBands)
        m.addItem ("Remove split", numBands > kMinBands, false, remove (juce::jmax (split, keep)));
    else
        for (int b : { split, split + 1 })
            m.addItem ("Remove split, keep the plug-ins of " + getBandName (b, numBands), remove (b));
    st::showMenu (m, nullptr, {}, true);
}

void SplitDisplay::showBandMenu (int band, float x)
{
    auto safe = juce::Component::SafePointer<SplitDisplay> (this);
    const int n = numBands;
    const auto name = getBandName (band, n);
    juce::PopupMenu m;
    m.addItem ("Add plug-in to " + name + style::ellipsis(),
               proc.getChains().canAdd (band), false, [safe, band] { if (safe != nullptr && safe->onAddPluginRequested) safe->onAddPluginRequested (band); });
    m.addSeparator();
    auto on = [this, band] (const char* suffix) { return proc.bandParam (band, suffix).getValue() > 0.5f; };
    m.addItem ("Solo", true, on ("solo"), [safe, band] { if (safe != nullptr) safe->toggleBandFlag (band, "solo", false); });
    m.addItem ("Mute", true, on ("mute"), [safe, band] { if (safe != nullptr) safe->toggleBandFlag (band, "mute", false); });
    m.addItem ("Bypass plug-ins", true, on ("bypass"), [safe, band] { if (safe != nullptr) safe->toggleBandFlag (band, "bypass", false); });
    m.addSeparator();
    const auto range = proc.getNewSplitRange (band);
    const float hz = range.clipValue (hzForX (x));
    m.addItem (range.isEmpty() ? juce::String ("Add split") : "Add split at " + st::params::formatHz (hz), ! range.isEmpty(), false,
               [safe, hz, n] { if (safe != nullptr && safe->numBands == n) safe->addSplit (hz); });
    // its range goes to the band above, that of the top band to the one below
    const bool top = band == n - 1;
    m.addItem ("Remove " + name + (proc.getChains().getNumSlots (band) > 0 ? " and its plug-ins" : " band"), n > kMinBands, false,
               [safe, n, split = top ? band - 1 : band, keep = top ? band - 1 : band + 1] { if (safe != nullptr && safe->numBands == n) safe->removeSplit (split, keep); });
    st::showMenu (m, nullptr, {}, true);
}

} // namespace stsplit
