#include "PluginBrowser.h"

namespace stsplit
{

namespace
{
    juce::Component::SafePointer<PluginBrowser>& current()
    {
        static juce::Component::SafePointer<PluginBrowser> p;
        return p;
    }

    /** The search field, a rounded well with a magnifier, and a scroll bar that is easy to see in a long list. */
    struct SearchLook : st::LookAndFeel
    {
        int getMinimumScrollbarThumbSize (juce::ScrollBar&) override { return 36; }
        void drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int, int width, int, bool, int start, int size, bool over, bool down) override
        {
            const auto thumb = juce::Rectangle<float> ((float) x, (float) start, (float) width, (float) size).reduced ((float) width * 0.5f - 1.6f, 1.0f);
            g.setColour (juce::Colours::white.withAlpha (down ? 0.42f : over ? 0.32f : 0.2f));
            g.fillRoundedRectangle (thumb, 1.6f);
        }
        static constexpr int textIndent = 33;
        void fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor&) override
        {
            const auto& t = st::Theme::get();
            const auto r = juce::Rectangle<int> (w, h).toFloat().reduced (0.5f);
            g.setColour (style::wellFill().withAlpha (0.7f));
            g.fillRoundedRectangle (r, 8.8f);
            const juce::Point<float> c (19.0f, r.getCentreY() - 0.8f);
            juce::Path lens;
            lens.addEllipse (juce::Rectangle<float> (8.4f, 8.4f).withCentre (c));
            lens.startNewSubPath (c.translated (3.2f, 3.2f));
            lens.lineTo (c.translated (6.2f, 6.2f));
            g.setColour (t.textDim);
            g.strokePath (lens, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        void drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& ed) override
        {
            g.setColour (juce::Colours::white.withAlpha (ed.hasKeyboardFocus (true) ? 0.2f : 0.12f));
            g.drawRoundedRectangle (juce::Rectangle<int> (w, h).toFloat().reduced (0.9f), 8.4f, 0.8f);
        }
    };
    SearchLook& searchLook() { static SearchLook look; return look; }

    /** 0 = name starts with the query, 1 = a word of the name does, 2 = the name contains it, 3 = maker / format only. */
    int rank (const juce::PluginDescription& d, const juce::String& query)
    {
        const auto name = d.name.toLowerCase();
        if (name.startsWith (query)) return 0;
        for (auto& word : juce::StringArray::fromTokens (name, " -_.", ""))
            if (word.startsWith (query)) return 1;
        return name.contains (query) ? 2 : 3;
    }
}

//==============================================================================
std::vector<PluginBrowser::Row> PluginBrowser::buildRows (const std::vector<juce::PluginDescription>& effects,
                                                          const std::vector<juce::PluginDescription>& recent,
                                                          const juce::String& rawQuery)
{
    std::vector<Row> rows;
    const auto query = rawQuery.trim().toLowerCase();

    if (query.isEmpty())
    {
        if (! recent.empty())
        {
            rows.push_back ({ true, "Recent", {} });
            for (auto& d : recent) rows.push_back ({ false, {}, d });
        }
        juce::String maker;
        for (auto& d : effects)
        {
            const auto m = d.manufacturerName.isNotEmpty() ? d.manufacturerName : juce::String ("Other");
            if (! m.equalsIgnoreCase (maker)) { maker = m; rows.push_back ({ true, m, {} }); }
            rows.push_back ({ false, {}, d });
        }
        return rows;
    }

    const auto tokens = juce::StringArray::fromTokens (query, " ", "");
    std::vector<std::pair<int, juce::PluginDescription>> matches;
    for (auto& d : effects)
    {
        const auto hay = (d.name + " " + d.manufacturerName + " " + PluginCatalog::shortFormatName (d) + " "
                          + d.pluginFormatName + " " + d.category).toLowerCase();
        bool all = true;
        for (auto& tok : tokens) all = all && hay.contains (tok);
        if (all) matches.emplace_back (rank (d, query), d);
    }
    std::stable_sort (matches.begin(), matches.end(), [] (const auto& a, const auto& b)
    {
        if (a.first != b.first) return a.first < b.first;
        return a.second.name.compareNatural (b.second.name) < 0;
    });
    for (auto& [r, d] : matches) rows.push_back ({ false, {}, d });
    return rows;
}

PluginBrowser::Note PluginBrowser::noteForEmptyList (PluginCatalog::ScannerState state, bool scanning, int numEffects)
{
    using State = PluginCatalog::ScannerState;
    if (numEffects > 0) return { "No plug-ins match", {} };
    switch (state)
    {
        case State::binaryOnly:
            return { "ST Split is only partly installed",
                     "Only the file inside the \"ST Split.vst3\" folder was copied. Delete that file, copy the whole folder instead "
                     "(Install.cmd does both), then restart your DAW." };
        case State::missing:
            return { "ST Split is only partly installed",
                     "\"ST Split Scanner\", the part that lists your VST3s, is missing. Install ST Split again, then restart your DAW. "
                     "If it goes missing again, your antivirus program removes it: allow it there." };
        case State::blocked:
            return { "ST Split can't list your VST3s",
                     "Something keeps \"ST Split Scanner\" from running, most likely your antivirus program. Allow it there, then click Rescan." };
        case State::ready: break;
    }
    return { scanning ? "Looking for your plug-ins" + style::ellipsis() : juce::String ("No plug-ins found"), {} };
}

//==============================================================================
struct PluginBrowser::List : juce::Component
{
    std::vector<Row> rows;
    Note note;   // shown without rows
    static constexpr int noteHeight = 170;
    int highlight = -1, hoverRow = -1;
    std::function<void (const juce::PluginDescription&)> onChoose;
    static constexpr int rowHeight = 28, headerHeight = 25;
    static constexpr float textX = 12.8f;
    juce::Colour colour;

    int rowY (int i) const
    {
        int y = 0;
        for (int k = 0; k < i; ++k) y += rows[(size_t) k].isHeader ? headerHeight : rowHeight;
        return y;
    }
    int rowH (int i) const { return rows[(size_t) i].isHeader ? headerHeight : rowHeight; }
    int totalHeight() const { return rows.empty() ? noteHeight : rowY ((int) rows.size()); }

    int rowAt (int y) const
    {
        int top = 0;
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const int h = rowH (i);
            if (y >= top && y < top + h) return i;
            top += h;
        }
        return -1;
    }

    void setRows (std::vector<Row> r)
    {
        rows = std::move (r);
        highlight = -1;
        for (int i = 0; i < (int) rows.size(); ++i)
            if (! rows[(size_t) i].isHeader) { highlight = i; break; }
        setSize (getWidth(), juce::jmax (1, totalHeight()));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = st::Theme::get();
        const auto clip = g.getClipBounds();
        int y = 0;
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto& row = rows[(size_t) i];
            const int h = rowH (i);
            const juce::Rectangle<int> r (0, y, getWidth(), h);
            y += h;
            if (! r.intersects (clip)) continue;

            if (row.isHeader)
            {
                g.setFont (st::fonts::semibold (11.4f));
                g.setColour (t.textFaint);
                g.drawText (row.header, r.toFloat().withTrimmedLeft (textX).withTrimmedTop (6.0f), juce::Justification::centredLeft, true);
                continue;
            }

            const auto rf = r.toFloat().withTrimmedBottom (2.4f).reduced (0.5f, 0.0f);
            if (i == highlight)
            {
                g.setColour (colour.interpolatedWith (t.bg1, 0.78f).withAlpha (0.9f));
                g.fillRoundedRectangle (rf, 7.2f);
                g.setColour (colour.withAlpha (0.35f));
                g.drawRoundedRectangle (rf.reduced (0.4f), 6.8f, 0.8f);
            }
            else if (i == hoverRow)
            {
                g.setColour (juce::Colours::white.withAlpha (0.05f));
                g.fillRoundedRectangle (rf, 7.2f);
            }

            auto text = rf.withTrimmedLeft (textX).withTrimmedRight (textX + 1.0f);
            const auto quiet = i == highlight ? style::quietInk() : t.textFaint;
            const auto format = PluginCatalog::shortFormatName (row.desc);
            g.setFont (st::fonts::semibold (10.8f));
            g.setColour (quiet);
            const float fw = st::fonts::stringWidth (g.getCurrentFont(), format) + 10.0f;
            g.drawText (format, text.removeFromRight (fw), juce::Justification::centredRight, false);

            g.setFont (st::fonts::semibold (13.5f));
            const float nw = juce::jmin (text.getWidth(), st::fonts::stringWidth (g.getCurrentFont(), row.desc.name) + 2.0f);
            g.setColour (t.text);
            g.drawText (row.desc.name, text.removeFromLeft (nw), juce::Justification::centredLeft, true);
            g.setFont (st::fonts::medium (12.4f));
            g.setColour (quiet);
            g.drawText (row.desc.manufacturerName, text.withTrimmedLeft (7.0f), juce::Justification::centredLeft, true);
        }

        if (rows.empty())
        {
            auto r = getLocalBounds().toFloat().withTrimmedTop (26.0f).reduced (24.0f, 0.0f);
            const bool isHelp = note.text.isNotEmpty();
            g.setFont (isHelp ? st::fonts::semibold (13.5f) : st::fonts::regular (12.5f));
            g.setColour (isHelp ? t.text : t.textFaint);
            g.drawText (note.title, r.removeFromTop (20.0f), juce::Justification::centred, true);

            juce::AttributedString text;
            text.setJustification (juce::Justification::centredTop);
            text.setLineSpacing (3.0f);
            text.append (note.text, st::fonts::medium (12.4f), t.textDim);
            text.draw (g, r.withTrimmedTop (6.0f));
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const int r = rowAt (e.y);
        const int h = r >= 0 && ! rows[(size_t) r].isHeader ? r : -1;
        if (h != hoverRow) { hoverRow = h; repaint(); }
    }
    void mouseExit (const juce::MouseEvent&) override { hoverRow = -1; repaint(); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        const int r = rowAt (e.y);
        if (r >= 0 && ! rows[(size_t) r].isHeader && e.mouseWasClicked() && onChoose)
            onChoose (rows[(size_t) r].desc);
    }
};

//==============================================================================
PluginBrowser* PluginBrowser::getOpen()
{
    return current().getComponent();
}

void PluginBrowser::show (juce::Component& anchor, juce::Rectangle<int> anchorArea, PluginCatalog& catalog, int band, juce::Colour colour,
                          const juce::String& title, const juce::String& subtitle, std::function<void (const juce::PluginDescription&)> onChosen)
{
    if (auto* old = current().getComponent())
        delete old;

    // Live in the editor's (scaled) content: the component whose parent is the editor.
    juce::Component* parent = &anchor;
    while (parent->getParentComponent() != nullptr && dynamic_cast<st::EditorBase*> (parent->getParentComponent()) == nullptr)
        parent = parent->getParentComponent();
    if (parent->getParentComponent() == nullptr) parent = anchor.getTopLevelComponent();

    auto* background = anchor.findParentComponentOfClass<GlassBackground>();
    if (background == nullptr) { jassertfalse; return; }   // it only ever opens inside the editor
    auto* b = new PluginBrowser (catalog, *background, band, colour, title, subtitle, std::move (onChosen));
    current() = b;
    parent->addAndMakeVisible (b);

    // Below the row, above the footer: a little shorter under a long rack. Without room there, above the row.
    constexpr int gap = 8, edge = 8, lowest = 46, shortest = 300;
    const auto area = parent->getLocalArea (&anchor, anchorArea);
    const int below = parent->getHeight() - lowest - area.getBottom() - gap, above = area.getY() - gap - edge;
    const bool down = below >= shortest || below >= above;
    const int h = juce::jlimit (shortest, panelHeight, down ? below : above);
    const int y = juce::jlimit (edge, juce::jmax (edge, parent->getHeight() - edge - h), down ? area.getBottom() + gap : area.getY() - gap - h);
    const int x = juce::jlimit (edge, juce::jmax (edge, parent->getWidth() - edge - panelWidth), area.getCentreX() - panelWidth / 2);
    b->setBounds (juce::Rectangle<int> (x, y, panelWidth, h).expanded (margin));
    b->toFront (false);
    b->search.grabKeyboardFocus();

    b->watched = parent;
    parent->addMouseListener (b, true);
    parent->addComponentListener (b);
}

PluginBrowser::PluginBrowser (PluginCatalog& c, GlassBackground& background, int bandIndex, juce::Colour c1, const juce::String& t1, const juce::String& t2,
                              std::function<void (const juce::PluginDescription&)> onChosen)
    : catalog (c), chosen (std::move (onChosen)), band (bandIndex), colour (c1), title (t1), subtitle (t2), glass (background, 14.4f, 0.5f)
{
    const auto& t = st::Theme::get();
    if (catalog.needsInitialRefresh()) catalog.refresh();
    catalog.addChangeListener (this);
    setWantsKeyboardFocus (true);
    addAndMakeVisible (glass);
    addAndMakeVisible (sheet);

    closeButton.setMinimal (true);
    closeButton.onClick = [this] { close(); };
    sheet.addAndMakeVisible (closeButton);

    search.setLookAndFeel (&searchLook());
    search.setFont (st::fonts::medium (13.4f));
    search.setTextToShowWhenEmpty ("Search " + countText(), t.textFaint);
    search.setColour (juce::TextEditor::textColourId, t.text);
    search.setColour (juce::CaretComponent::caretColourId, t.text);
    search.setColour (juce::TextEditor::highlightColourId, colour.withAlpha (0.35f));
    search.setColour (juce::TextEditor::highlightedTextColourId, t.text);
    search.setIndents (SearchLook::textIndent, 7);
    search.setEscapeAndReturnKeysConsumed (true);
    search.addListener (this);
    search.addKeyListener (this);
    sheet.addAndMakeVisible (search);

    list = std::make_unique<List>();
    list->colour = colour;
    list->onChoose = [this] (const juce::PluginDescription& d) { choose (d); };
    viewport.setViewedComponent (list.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (7);
    viewport.setLookAndFeel (&searchLook());
    sheet.addAndMakeVisible (viewport);

    rescan.onClick = [this] { catalog.rescanAll(); updateStatus(); };
    rescan.setFontHeight (12.8f);
    sheet.addAndMakeVisible (rescan);
    refresh();
    updateStatus();
}

PluginBrowser::~PluginBrowser()
{
    search.setLookAndFeel (nullptr);
    viewport.setLookAndFeel (nullptr);
    catalog.removeChangeListener (this);
    if (watched != nullptr)
    {
        watched->removeMouseListener (this);
        watched->removeComponentListener (this);
    }
}

void PluginBrowser::componentBeingDeleted (juce::Component&)
{
    watched = nullptr;
    delete this;
}

void PluginBrowser::setQuery (const juce::String& q)
{
    search.setText (q, true);
}

int PluginBrowser::getNumResults() const
{
    int n = 0;
    for (auto& r : list->rows) n += r.isHeader ? 0 : 1;
    return n;
}

void PluginBrowser::refresh()
{
    const auto effects = catalog.getEffects();
    list->note = noteForEmptyList (catalog.getScannerState(), catalog.isScanning(), (int) effects.size());
    list->setRows (buildRows (effects, catalog.getRecent(), search.getText()));
    list->setSize (viewport.getMaximumVisibleWidth(), juce::jmax (1, list->totalHeight()));
    viewport.setViewPosition (0, 0);
}

void PluginBrowser::moveHighlight (int delta)
{
    const auto& rows = list->rows;
    int i = -1;
    for (int j = list->highlight + delta; j >= 0 && j < (int) rows.size(); j += delta > 0 ? 1 : -1)
        if (! rows[(size_t) j].isHeader) { i = j; break; }
    if (i < 0) return;
    list->highlight = i;
    list->repaint();

    // keep it in view
    const int top = list->rowY (i), bottom = top + list->rowH (i);
    const int viewTop = viewport.getViewPositionY(), viewH = viewport.getMaximumVisibleHeight();
    if (top < viewTop + List::headerHeight) viewport.setViewPosition (0, juce::jmax (0, top - List::headerHeight));
    else if (bottom > viewTop + viewH)      viewport.setViewPosition (0, bottom - viewH);
}

bool PluginBrowser::keyPressed (const juce::KeyPress& k)
{
    if (k != juce::KeyPress::escapeKey) return false;
    close();
    return true;
}

bool PluginBrowser::keyPressed (const juce::KeyPress& k, juce::Component*)
{
    if (k == juce::KeyPress::downKey) { moveHighlight (1); return true; }
    if (k == juce::KeyPress::upKey)   { moveHighlight (-1); return true; }
    if (k == juce::KeyPress::pageDownKey) { for (int i = 0; i < 10; ++i) moveHighlight (1); return true; }
    if (k == juce::KeyPress::pageUpKey)   { for (int i = 0; i < 10; ++i) moveHighlight (-1); return true; }
    return false;
}

void PluginBrowser::insertHighlighted()
{
    if (juce::isPositiveAndBelow (list->highlight, (int) list->rows.size()) && ! list->rows[(size_t) list->highlight].isHeader)
        choose (list->rows[(size_t) list->highlight].desc);
}

void PluginBrowser::choose (const juce::PluginDescription& d)
{
    auto cb = chosen;
    close();
    if (cb) cb (d);
}

void PluginBrowser::close()
{
    setVisible (false);
    if (current().getComponent() == this) current() = nullptr;
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<PluginBrowser> (this)] { delete safe.getComponent(); });
}

void PluginBrowser::mouseDown (const juce::MouseEvent& e)
{
    // Events from the editor's content arrive here too (mouse listener): a press outside the panel closes us.
    if (e.eventComponent == this || isParentOf (e.eventComponent)) return;
    if (! getScreenBounds().reduced (margin).contains (e.getScreenPosition()) && isVisible())
        close();
}

void PluginBrowser::changeListenerCallback (juce::ChangeBroadcaster*)
{
    search.setTextToShowWhenEmpty ("Search " + countText(), st::Theme::get().textFaint);
    search.repaint();
    refresh();
    updateStatus();
}

juce::String PluginBrowser::countText() const
{
    return juce::String ((int) catalog.getEffects().size()) + " plug-ins";
}

void PluginBrowser::resized()
{
    glass.setGlassBounds (getPanelBounds());
    sheet.setBounds (getLocalBounds());
    auto r = getPanelBounds();
    header = r.removeFromTop (45).withTrimmedLeft (19).withTrimmedRight (44).withTrimmedTop (8);
    closeButton.setBounds (juce::Rectangle<int> (24, 24).withCentre ({ r.getRight() - 24, header.getCentreY() }));
    search.setBounds (r.removeFromTop (30).reduced (16, 0));
    r.removeFromTop (8);
    footer = r.removeFromBottom (35).withTrimmedLeft (19).withTrimmedRight (11);
    rescan.setBounds (footer.removeFromRight (62));
    r.removeFromBottom (4);
    viewport.setBounds (r.withTrimmedLeft (11).withTrimmedRight (5));
    list->setSize (viewport.getMaximumVisibleWidth(), juce::jmax (1, list->totalHeight()));
}

void PluginBrowser::paintTexts (juce::Graphics& g)
{
    const auto& t = st::Theme::get();

    // the band it adds to, then where that band lies
    auto h = header.toFloat();
    g.setColour (colour);
    g.fillEllipse (juce::Rectangle<float> (6.4f, 6.4f).withCentre ({ h.getX() + 3.2f, h.getCentreY() }));
    h.removeFromLeft (12.0f);
    g.setFont (st::fonts::semibold (14.5f));
    g.setColour (t.text);
    g.drawText (title, h, juce::Justification::centredLeft, false);
    h.removeFromLeft (st::fonts::stringWidth (g.getCurrentFont(), title) + 8.0f);
    g.setFont (st::fonts::medium (12.8f));
    g.setColour (t.textFaint);
    g.drawText (subtitle, h, juce::Justification::centredLeft, true);

    const float y = (float) footer.getY() - 0.5f, x0 = (float) getPanelBounds().getX(), x1 = (float) getPanelBounds().getRight();
    st::paint::fadedLine (g, { x0 + 16.0f, y }, { x1 - 16.0f, y }, juce::Colours::white.withAlpha (0.09f), 0.8f, 0.06f);

    g.setFont (st::fonts::medium (12.4f));
    g.setColour (t.textFaint);
    g.drawText (status, footer, juce::Justification::centredLeft, true);
}

void PluginBrowser::updateStatus()
{
    scanningShown = catalog.isScanning();
    if (scanningShown)
    {
        const auto p = catalog.getScanProgress();
        status = "Scanning VST3" + (p.isNotEmpty() ? ": " + p : juce::String()) + style::ellipsis();
    }
    else
    {
        status = countText();
        if (catalog.getScannerState() != PluginCatalog::ScannerState::ready) status << "  (VST3 scanning unavailable)";
    }
    sheet.repaint (footer);
}

} // namespace stsplit
