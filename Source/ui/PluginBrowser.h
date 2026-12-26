#pragma once
#include "Glass.h"
#include "WindowPicture.h"

namespace stsplit
{

/** Searchable plug-in browser (replaces a native menu, which can't hold a search field). Opens on a pane of smoked
    glass next to the row it adds to; the search field has focus straight away. `colour` is that of `band`.

    - Type to filter: every word must match the name, maker, format or category; names that start with the query
      rank first. Empty search: Recent, then every plug-in grouped by maker.
    - Up / Down move, Return inserts, Esc or a click outside closes; click or double-click a row to insert.
    - The footer shows the VST3 scan (the list updates live while it runs) and has Rescan.
    - An empty list says why it is empty, and what to do if ST Split can't scan. */
class PluginBrowser : public juce::Component, private juce::ChangeListener, private juce::TextEditor::Listener,
                      private juce::KeyListener, private juce::ComponentListener
{
public:
    struct Row
    {
        bool isHeader = false;
        juce::String header;
        juce::PluginDescription desc;
    };

    /** The rows for a query (pure; tested). */
    static std::vector<Row> buildRows (const std::vector<juce::PluginDescription>& effects,
                                       const std::vector<juce::PluginDescription>& recent,
                                       const juce::String& query);

    /** What the list says when it has no rows (pure; tested). `numEffects`: plug-ins there are without a query. */
    struct Note { juce::String title, text; };
    static Note noteForEmptyList (PluginCatalog::ScannerState, bool scanning, int numEffects);

    /** Opens the browser in the editor that contains `anchor`, next to `anchorArea` (in anchor's coordinates).
        Only one browser is open at a time. */
    static void show (juce::Component& anchor, juce::Rectangle<int> anchorArea, PluginCatalog&, int band, juce::Colour colour, const juce::String& title,
                      const juce::String& subtitle, std::function<void (const juce::PluginDescription&)> onChosen);
    /** The open browser, if any (tests / snapshots). */
    static PluginBrowser* getOpen();

    ~PluginBrowser() override;

    /** The band a chosen plug-in goes to. */
    int getBand() const noexcept { return band; }
    void setQuery (const juce::String&);
    int getNumResults() const;
    /** What Return does: inserts the highlighted plug-in and closes. */
    void insertHighlighted();
    void close();
    static constexpr int panelWidth = 398, panelHeight = 432, margin = GlassPane::margin;

    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool hitTest (int x, int y) override { return getPanelBounds().contains (x, y); }

private:
    PluginBrowser (PluginCatalog&, GlassBackground&, int band, juce::Colour colour, const juce::String& title, const juce::String& subtitle,
                   std::function<void (const juce::PluginDescription&)> onChosen);

    struct List;
    PluginCatalog& catalog;
    std::function<void (const juce::PluginDescription&)> chosen;
    const int band;
    const juce::Colour colour;
    const juce::String title, subtitle;
    GlassPane glass;
    /** Everything on the glass, kept as a picture: the analyser moves behind it all the time. */
    struct Sheet : juce::Component
    {
        explicit Sheet (PluginBrowser& b) : browser (b)
        {
            setInterceptsMouseClicks (false, true);
            setCachedComponentImage (new WindowPicture (*this));
        }
        void paintOverChildren (juce::Graphics& g) override { browser.paintTexts (g); }
        PluginBrowser& browser;
    };
    Sheet sheet { *this };
    juce::TextEditor search;
    juce::Viewport viewport;
    std::unique_ptr<List> list;
    st::FlatButton rescan { "Rescan", "Look for new or updated plug-ins" };
    st::IconButton closeButton { st::icons::Icon::close, "Close" };
    juce::Rectangle<int> header, footer;
    juce::String status;             // the line at the bottom
    bool scanningShown = false;
    st::FrameClock statusClock { *this, [this] (double) { if (catalog.isScanning() != scanningShown) updateStatus(); }, 4.0 };   // (a scan's last message comes shortly before its end)
    juce::Component* watched = nullptr;

    void refresh();
    void choose (const juce::PluginDescription&);
    void moveHighlight (int delta);

    juce::Rectangle<int> getPanelBounds() const noexcept { return getLocalBounds().reduced (margin); }
    void mouseDown (const juce::MouseEvent&) override;   // click outside (from the parent) closes
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    juce::String countText() const;
    void updateStatus();
    void paintTexts (juce::Graphics&);
    void textEditorTextChanged (juce::TextEditor&) override { refresh(); }
    void textEditorReturnKeyPressed (juce::TextEditor&) override { insertHighlighted(); }
    void textEditorEscapeKeyPressed (juce::TextEditor&) override { close(); }
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void componentBeingDeleted (juce::Component&) override;   // the editor closes: go with it
};

} // namespace stsplit
