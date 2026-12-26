#pragma once
#include "PluginProcessor.h"
#include "ui/SplitDisplay.h"
#include "ui/Glass.h"
#include "ui/InsertStack.h"
#include "ui/BandPanel.h"
#include "ui/Footer.h"
#include "ui/PluginWindow.h"

/** The whole window is the split display. Each band's plug-in rack rides in its column
    (following the split as it moves), the selected band's panel glides underneath it, its controls cross-fading when
    the selection changes, and the footer holds the global settings. Racks, panel and plug-in browser lie on smoked
    glass (GlassPane) that shows the display's scene behind it. */
class StSplitEditor : public st::EditorBase, public stsplit::GlassBackground, private stsplit::ChainHost::Listener
{
public:
    explicit StSplitEditor (StSplitProcessor&);
    ~StSplitEditor() override;

    static constexpr int designWidth = 1040, designHeight = 690;
    static constexpr int footerHeight = 40;

    /** Opens (or brings to front) the window of a hosted plug-in. */
    void openPluginWindow (const juce::String& uid);
    void closePluginWindow (const juce::String& uid);
    int getNumOpenPluginWindows() const noexcept { return (int) windows.size(); }
    void selectBand (int band);
    int getSelectedBand() const noexcept { return selectedBand; }
    /** The analyser mode shown: what uiState "analyzer" holds, or "Post" (the old default) when it holds none. */
    stsplit::SplitDisplay::AnalyzerMode getAnalyzerMode() const noexcept { return display.getAnalyzerMode(); }
    /** Runs the animations to their end (tests, where no display clock ticks). */
    void settle() { for (int i = 0; i < 90; ++i) display.frame (1.0 / 60.0); }
    stsplit::InsertStack& getStack (int band) noexcept { return *stacks[(size_t) band]; }
    stsplit::SplitDisplay& getDisplay() noexcept { return display; }

    juce::Component& getGlassScene() override { return display.getScene(); }
    int getGlassSceneVersion() const override { return display.getSceneVersion(); }
    void paintGlassBackdrop (juce::Graphics&, juce::Rectangle<int> area) override;

private:
    StSplitProcessor& proc;
    stsplit::SplitDisplay display;
    std::array<std::unique_ptr<stsplit::InsertStack>, stsplit::kMaxBands> stacks;
    std::array<std::unique_ptr<stsplit::GlassPane>, stsplit::kMaxBands> stackGlass;
    std::unique_ptr<stsplit::GlassPane> panelGlass;
    std::unique_ptr<stsplit::BandPanel> bandPanel, outgoingPanel;
    st::Animated panelX, panelFade, outgoingFade;
    stsplit::FooterBar footer;
    st::BypassNote bypassNote;
    std::map<juce::String, std::unique_ptr<stsplit::PluginWindow>> windows;
    int selectedBand = 0;
    int shownBands = 0, panelBands = 0;   // how many bands the racks and names, and the panel, were made for
    juce::Image backdrop;
    float backdropScale = 0.0f;

    void layout (juce::Rectangle<int> body) override;
    void paintBackground (juce::Graphics&, juce::Rectangle<int>) override;
    void animate (double dt);
    void drawBackdrop (juce::Graphics&);
    void followStoredAnalyzerMode();
    void followBands();
    juce::String windowTitle (const juce::String& uid) const;
    float targetPanelX() const;
    int panelY() const;
    void addPluginTo (int band);
    void updateOpenEditors();
    void slotRemoved (const juce::String& uid) override { closePluginWindow (uid); }
    bool isUserIn (const juce::String& uid) const override;
    void chainsChanged() override;
};
