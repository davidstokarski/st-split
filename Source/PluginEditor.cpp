#include "PluginEditor.h"
#include "ui/PluginBrowser.h"
#include "ui/Style.h"

using namespace stsplit;

StSplitEditor::StSplitEditor (StSplitProcessor& p)
    : EditorBase (p, designWidth, designHeight),
      proc (p),
      display (p),
      footer (p),
      bypassNote (p)
{
    header.setProductName ("Split");
    header.setLogoColour (st::Theme::get().text);
    header.extendSettingsMenu = [this] (juce::PopupMenu& m)
    {
        auto& catalog = proc.getChains().getCatalog();
        using Pref = PluginCatalog::FormatPreference;
        const auto pref = catalog.getPreference();
        m.addSeparator();
        juce::PopupMenu formats;
        formats.addItem ("Prefer Audio Units", true, pref == Pref::audioUnit, [] { juce::SharedResourcePointer<PluginCatalog> c; c->setPreference (Pref::audioUnit); });
        formats.addItem ("Prefer VST3", true, pref == Pref::vst3, [] { juce::SharedResourcePointer<PluginCatalog> c; c->setPreference (Pref::vst3); });
        formats.addItem ("Show both", true, pref == Pref::both, [] { juce::SharedResourcePointer<PluginCatalog> c; c->setPreference (Pref::both); });
        if (PluginCatalog::hasAudioUnits) m.addSubMenu ("Plug-in format", formats);
        m.addItem ("Rescan plug-ins", ! catalog.isScanning(), false, [] { juce::SharedResourcePointer<PluginCatalog> c; c->rescanAll(); });
    };

    auto& content = getContent();
    content.addAndMakeVisible (display);

    for (int b = 0; b < kMaxBands; ++b)
    {
        stackGlass[(size_t) b] = std::make_unique<GlassPane> (*this, InsertStack::cornerRadius);
        content.addAndMakeVisible (*stackGlass[(size_t) b]);
        auto stack = std::make_unique<InsertStack> (proc, b);
        stack->onOpenEditor = [this] (const juce::String& uid) { openPluginWindow (uid); };
        stack->onSelected = [this] (int band) { selectBand (band); };
        content.addAndMakeVisible (*stack);
        stacks[(size_t) b] = std::move (stack);
    }

    panelGlass = std::make_unique<GlassPane> (*this, BandPanel::cornerRadius);
    content.addAndMakeVisible (*panelGlass);

    content.addAndMakeVisible (footer);
    content.addChildComponent (bypassNote);
    bypassNote.refresh();
    footer.setBufferedToImage (true);
    header.setBufferedToImage (true);

    display.onBandSelected = [this] (int b) { selectBand (b); };
    display.onFrame = [this] (double dt) { animate (dt); };
    display.onAddPluginRequested = [this] (int b) { addPluginTo (b); };

    footer.onAnalyzerModeChosen = [this] (SplitDisplay::AnalyzerMode m)
    {
        proc.uiState.setProperty ("analyzer", (int) m, nullptr);
        followStoredAnalyzerMode();
    };
    followStoredAnalyzerMode();

    panelFade.snap (1.0f);
    followBands();
    selectBand (juce::jlimit (0, proc.getNumBands() - 1, (int) proc.uiState.getProperty ("selectedBand", 0)));
    proc.getChains().addListener (this);

    header.toFront (false);
    relayout();
}

StSplitEditor::~StSplitEditor()
{
    proc.getChains().removeListener (this);
    windows.clear();
}

void StSplitEditor::followStoredAnalyzerMode()
{
    // New instances hold "Changes" (see the processor's constructor); a session keeps its mode, and one that was saved
    // without any shows "Post" as it did then.
    using Mode = SplitDisplay::AnalyzerMode;
    const auto mode = SplitDisplay::analyzerModeFrom ((int) proc.uiState.getProperty ("analyzer", (int) Mode::post));
    if (mode == display.getAnalyzerMode()) return;
    footer.setAnalyzerMode (mode);
    display.setAnalyzerMode (mode);
}

/** Splits were added or removed (here, by undo, a preset or the host). */
void StSplitEditor::followBands()
{
    const int n = proc.getNumBands();
    if (n == shownBands) return;
    shownBands = n;
    if (auto* browser = PluginBrowser::getOpen(); browser != nullptr && getContent().isParentOf (browser)) browser->close();   // it adds to a band that may be another one now
    for (int b = 0; b < kMaxBands; ++b)
    {
        stackGlass[(size_t) b]->setVisible (b < n);
        stacks[(size_t) b]->setVisible (b < n);
        stacks[(size_t) b]->repaint();   // in the band's colour
    }
    for (auto& [uid, w] : windows) w->setName (windowTitle (uid));
    if (bandPanel != nullptr) selectBand (selectedBand);
}

void StSplitEditor::addPluginTo (int band)
{
    selectBand (band);
    stacks[(size_t) band]->showAddMenu (proc.getChains().getNumSlots (band), nullptr);
}

void StSplitEditor::selectBand (int band)
{
    followBands();
    band = juce::jlimit (0, shownBands - 1, band);
    const bool changed = bandPanel == nullptr || bandPanel->getBand() != band || panelBands != shownBands;   // or it has another colour now
    selectedBand = band;
    proc.uiState.setProperty ("selectedBand", selectedBand, nullptr);
    display.setSelectedBand (selectedBand);
    if (! changed) return;

    // The glass glides to the new band and the controls on it cross-fade.
    const bool animateChange = bandPanel != nullptr;
    if (animateChange)
    {
        outgoingPanel = std::move (bandPanel);
        outgoingPanel->setInterceptsMouseClicks (false, false);
        outgoingFade.snap (1.0f);
    }

    bandPanel = std::make_unique<BandPanel> (proc, band);
    panelBands = shownBands;
    bandPanel->setBufferedToImage (true);
    getContent().addAndMakeVisible (*bandPanel);
    header.toFront (false);

    if (animateChange) panelFade.snap (0.0f);
    else { panelX.snap (targetPanelX()); panelFade.snap (1.0f); }
    animate (0.0);
}

float StSplitEditor::targetPanelX() const
{
    const auto xr = display.getBandXRange (selectedBand);
    const float w = (float) BandPanel::width;
    return juce::jlimit (8.0f, (float) designWidth - 8.0f - w, xr.getStart() + xr.getLength() * 0.5f - w * 0.5f);
}

int StSplitEditor::panelY() const
{
    return juce::roundToInt ((float) display.getBottom() - SplitDisplay::scaleHeight) - BandPanel::height - 7;
}

void StSplitEditor::animate (double dt)
{
    followStoredAnalyzerMode();   // the host can restore a session while the window is open
    followBands();

    // the racks ride in their band columns (following the split as it glides)
    const bool dragging = isDragAndDropActive();
    for (int b = 0; b < shownBands; ++b)
    {
        auto& s = *stacks[(size_t) b];
        s.tick (dt);
        const auto glass = display.getStackArea (b, s.getGlassHeight()) + display.getPosition();
        stackGlass[(size_t) b]->setGlassBounds (glass);
        s.setBounds (dragging ? glass.withHeight (juce::jmax (glass.getHeight(), InsertStack::minDropHeight)) : glass);
    }

    if (bandPanel == nullptr) return;
    panelX.setTarget (targetPanelX());
    if (dt <= 0.0 && outgoingPanel == nullptr) panelX.snap (panelX.target);
    else panelX.tick (dt, 11.0f);
    panelFade.setTarget (1.0f);
    panelFade.tick (dt, 14.0f);
    const juce::Rectangle<int> panel (juce::roundToInt (panelX.current), panelY(), BandPanel::width, BandPanel::height);
    panelGlass->setGlassBounds (panel);
    bandPanel->setBounds (panel);
    bandPanel->setAlpha (panelFade.current);

    if (outgoingPanel != nullptr)
    {
        outgoingPanel->setBounds (panel);
        outgoingFade.setTarget (0.0f);
        if (! outgoingFade.tick (dt, 22.0f) || outgoingFade.current < 0.02f) outgoingPanel.reset();
        else outgoingPanel->setAlpha (outgoingFade.current);
    }
}

void StSplitEditor::openPluginWindow (const juce::String& uid)
{
    if (auto it = windows.find (uid); it != windows.end())
    {
        it->second->setVisible (true);
        it->second->toFront (true);
        return;
    }

    auto* instance = proc.getChains().getInstance (uid);
    if (instance == nullptr) return;

    auto window = std::make_unique<PluginWindow> (*instance, windowTitle (uid), [this, uid]
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<StSplitEditor> (this), uid]
        {
            if (safe != nullptr) safe->closePluginWindow (uid);
        });
    });

    // Cascade from the top-left of the ST Split window.
    const auto origin = isShowing() ? getScreenPosition() : juce::Point<int> (120, 120);
    const int offset = 28 * ((int) windows.size() % 8);
    window->setTopLeftPosition (origin.x + 40 + offset, origin.y + 60 + offset);
    window->setVisible (true);
    windows[uid] = std::move (window);
    updateOpenEditors();
}

/** "ST Split · Mid · Compressor" */
juce::String StSplitEditor::windowTitle (const juce::String& uid) const
{
    const auto dot = "  " + juce::String (juce::CharPointer_UTF8 ("\xc2\xb7")) + "  ";
    auto& chains = proc.getChains();
    const auto* instance = chains.getInstance (uid);
    return "ST Split" + dot + getBandName (chains.findBand (uid), proc.getNumBands()) + dot
         + (instance != nullptr ? instance->getName() : chains.getDescription (uid).name);
}

void StSplitEditor::chainsChanged()
{
    for (auto& [uid, w] : windows) w->setName (windowTitle (uid));   // it may be in another band now
    updateOpenEditors();
}

void StSplitEditor::closePluginWindow (const juce::String& uid)
{
    if (windows.erase (uid) > 0)
        updateOpenEditors();
}

bool StSplitEditor::isUserIn (const juce::String& uid) const
{
    const auto window = windows.find (uid);
    return window != windows.end() && window->second->isUserAtWork();
}

void StSplitEditor::updateOpenEditors()
{
    juce::StringArray open;
    for (auto& [uid, w] : windows) open.add (uid);
    for (auto& s : stacks) s->setOpenEditors (open);
}

void StSplitEditor::paintBackground (juce::Graphics& g, juce::Rectangle<int>)
{
    drawBackdrop (g);
}

void StSplitEditor::paintGlassBackdrop (juce::Graphics& g, juce::Rectangle<int>)
{
    g.addTransform (juce::AffineTransform::translation ((float) -display.getX(), (float) -display.getY()));
    drawBackdrop (g);
}

void StSplitEditor::drawBackdrop (juce::Graphics& g)
{
    // Static: rendered once per physical scale, blitted afterwards (it sits behind everything that animates).
    const float wanted = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto full = getContent().getLocalBounds().toFloat();
    if (backdrop.isNull() || std::abs (wanted - backdropScale) > 0.01f)
    {
        backdropScale = wanted;
        backdrop = juce::Image (juce::Image::RGB, juce::jmax (1, juce::roundToInt (full.getWidth() * wanted)),
                                juce::jmax (1, juce::roundToInt (full.getHeight() * wanted)), true);   // (its last row may be half covered)
        {
            juce::Graphics bg (backdrop);
            bg.addTransform (juce::AffineTransform::scale (wanted));
            style::paintBackdrop (bg, full, (float) headerHeight);
        }
        // a trace of noise, so the long dark gradient shows no bands
        juce::Random rng (0x5717);
        juce::Image::BitmapData bd (backdrop, juce::Image::BitmapData::readWrite);
        for (int y = 0; y < bd.height; ++y)
            for (int x = 0; x < bd.width; ++x)
            {
                auto* p = bd.getPixelPointer (x, y);
                const int n = (int) std::floor (rng.nextFloat() + rng.nextFloat());   // 0 or 1
                for (int c = 0; c < 3; ++c) p[c] = (juce::uint8) juce::jmin (255, p[c] + n);
            }
    }
    g.setOpacity (1.0f);
    g.drawImage (backdrop, full, juce::RectanglePlacement::stretchToFit);
}

void StSplitEditor::layout (juce::Rectangle<int>)
{
    auto all = getContent().getLocalBounds();
    footer.setBounds (all.removeFromBottom (footerHeight));
    display.setBounds (all);
    bypassNote.setBounds (st::BypassNote::getBoundsIn (all));
    animate (0.0);
}
