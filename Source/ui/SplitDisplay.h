#pragma once
#include "SpectrumRaster.h"
#include "Glass.h"

namespace stsplit
{

/** Full-window split display: everything is edited on it.

    - Each band column: a header with the band's name and range, and S / M tabs for the selected or hovered band
      (hold = solo / mute only while held, Cmd-click = exclusive). The band's plug-in rack (InsertStack, a child of
      the editor) sits under the header; the editor places it using getStackArea().
    - Each split: drag the line (or the frequency pill on top of it) to move it, double-click to type a frequency,
      Cmd-click to reset; the slope tab under the pill, or a right-click, opens the slopes and "Remove split".
    - More splits: the "+ Split" tab of the selected or hovered band. In the strip between the headers and the racks it
      follows the pointer and names the frequency: a click there divides the band at that point (also in the band's menu).
    - One level line, easing from band to band, with a pill per band: drag up / down = band level, sideways = move
      the band's split(s) (the drag locks to the first direction), double-click = type a level, Cmd-click = reset,
      wheel = level. The selected band's pill is filled.
    - Click a band to select it (the band panel glides under it), double-click empty space to add a plug-in.
    - Close splits: racks, pills and level handles make room for each other, the split lines stay where they are.
    - Analyser, the bands' crossover responses, a frequency scale along the bottom. Its default mode, "Changes",
      compares the sound going into the plug-ins with what comes out of them (ChangesAnalyzer, SpectrumRaster). */
class SplitDisplay : public juce::Component, private ChainHost::Listener
{
public:
    explicit SplitDisplay (StSplitProcessor&);
    ~SplitDisplay() override;

    std::function<void (int band)> onBandSelected;
    std::function<void (int band)> onAddPluginRequested;
    std::function<void (double dt)> onFrame;
    void setSelectedBand (int b) { selected = b; }
    /** The numbers are stored in sessions (uiState "analyzer"): only ever add at the end. */
    enum class AnalyzerMode { off, post, preAndPost, changes };
    static AnalyzerMode analyzerModeFrom (int stored) noexcept { return (AnalyzerMode) juce::jlimit (0, 3, stored); }
    void setAnalyzerMode (AnalyzerMode);
    AnalyzerMode getAnalyzerMode() const noexcept { return analyzerMode; }

    /** Divides the band at `hz` and selects the new one. */
    void addSplit (float hz);
    /** Joins the bands on both sides of a split; `keepBand` is the one that stays, with its plug-ins. Selects the result. */
    void removeSplit (int split, int keepBand);
    /** Which band stays if the user only says "Remove split": the one with plug-ins. -1 if both have some: they are asked. */
    int bandToKeep (int split) const;

    /** Current (animated) x-range of a band column. */
    juce::Range<float> getBandXRange (int band) const { return places.columns[(size_t) band]; }
    /** Where the band's insert stack goes (local coordinates), for `stackHeight`. */
    juce::Rectangle<int> getStackArea (int band, int stackHeight) const;

    /** The part that shows blurred through the glass: analyser, crossover curves, split lines. Never visible itself
        (the display paints it), it only stands in for the display when a GlassPane looks behind itself: it can only be painted
        into one of those. */
    juce::Component& getScene() noexcept { return scene; }
    /** Another number whenever the scene looks different. */
    int getSceneVersion() const noexcept { return sceneVersion; }

    /** One display frame: levels, glides and lights move on by `dt` seconds. The frame clock calls it. */
    void frame (double dt);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    /** What the tab under a split's frequency says, e.g. "48 dB" (the menu's own wording, without "/oct"). */
    static juce::String slopeLabel (int slopeIndex);

    static constexpr float headerY = 49.7f, stackTop = 99.0f, stackBottom = 282.0f, handleTop = 300.0f, handleBottom = 448.0f, scaleHeight = 24.0f;

private:
    StSplitProcessor& proc;
    st::SpectrumAnalyzer preSpectrum, postSpectrum;
    ChangesAnalyzer changes;
    std::unique_ptr<StSplitProcessor::ChangesTap> changesTap;   // while the "Changes" view shows
    SpectrumRaster raster;
    float spectrumTop = 0.0f;   // the analyser picture is empty above it, as last painted
    AnalyzerMode analyzerMode = AnalyzerMode::off;
    int selected = 0, hoverBand = -1;
    int numBands = kMinBands;   // as shown: followBands() keeps up with the processor
    juce::Rectangle<float> plot;

    /** Where everything that belongs to a band or a split goes along the x axis, renewed on every frame. */
    struct Places
    {
        std::array<juce::Range<float>, kMaxBands> columns, racks;
        std::array<float, kMaxBands> handles {}, pills {};   // centres
    };
    Places places;
    void updatePlaces();

    struct Scene : juce::Component
    {
        explicit Scene (SplitDisplay& d) : display (d) {}
        void paint (juce::Graphics& g) override
        {
            display.drawSpectrum (g);
            still.draw (g, getLocalBounds(), display.frontVersion, [this] (juce::Graphics& p) { display.drawResponses (p); display.drawSplitLines (p); });
        }
        SplitDisplay& display;
        GlassPicture still;
    };
    Scene scene { *this };

    enum class Target { none, crossover, slope, handle, solo, mute, addSplit, bandBody };
    struct Hit { Target target = Target::none; int index = -1; };
    Hit hover, drag;
    enum class Axis { undecided, vertical, horizontal };
    Axis dragAxis = Axis::undecided;
    float dragStartValue = 0.0f;
    std::array<float, kMaxCrossovers> dragStartXover {};
    juce::Point<float> dragStart;
    juce::Array<juce::RangedAudioParameter*> dragParams;   // those with an open gesture
    double pressTime = 0.0;
    bool pressToggled = false, addedByClick = false;
    float addX = 0.0f;   // the pointer in the strip where splits are added

    std::array<st::Animated, kMaxBands> handleY, hoverAmt, selectAmt, heardAmt;
    std::array<st::Animated, kMaxCrossovers> xoverHover, xoverPos;
    st::Animated addAmt;   // the line that shows where a split would go
    /** The crossover curves change rarely: kept as a picture. */
    struct Responses
    {
        static constexpr int numPoints = 521;
        static constexpr float height = 150.0f;
        std::array<std::array<float, (size_t) numPoints>, kMaxBands> db {};
        std::array<float, kMaxBands> alpha {};
        juce::Image image;
        bool dirty = true;
    };
    Responses responses;
    st::dsp::Crossover curves;   // only for its curves: the engine's own takes new settings a moment later
    double curvesRate = 0.0;
    juce::Array<float> shownCurves;   // what `responses` was made from
    juce::Array<float> shownState;   // the values drawn as text or switches, as last painted

    /** Everything in front of the analyser. While nothing of it moves it is one picture, so that a frame of music draws the
        analyser and nothing else. */
    st::StillPicture<int> front;
    int frontVersion = 0;
    int sceneVersion = 0;
    /** Anything but the levels in the analyser looks different. */
    void repaintAll() { ++frontVersion; ++sceneVersion; repaint(); }
    std::unique_ptr<st::FrameClock> clock;

    static constexpr float minHz = 20.0f, maxHz = 20000.0f;
    static constexpr float levelMin = -24.0f, levelMax = 24.0f;
    float xForHz (float hz) const noexcept;
    float hzForX (float x) const noexcept;
    float yForLevel (float db) const noexcept;
    float levelForY (float y) const noexcept;
    float level (int band) const;
    float floorY() const noexcept { return plot.getBottom() - scaleHeight; }

    int bandAtX (float x) const;
    juce::Rectangle<float> handleBounds (int band) const;
    juce::Rectangle<float> freqPill (int split) const;
    juce::Rectangle<float> slopeButton (int split) const;
    /** The "+ Split" tab of a band and the frequency it stands for; empty when there is no room for a split. */
    struct AddTab { juce::Rectangle<float> bounds; float hz = 0.0f; };
    AddTab addTabFor (int band) const;
    /** Where a band's header puts its parts; what doesn't fit the column is left out (range first, then S / M). */
    struct Header { juce::Rectangle<float> name, range, solo, mute; juce::String rangeText; bool visible = false, buttons = false; };
    Header headerFor (int band) const;
    bool flag (int band, const char* suffix) const { return proc.apvts.getRawParameterValue (ids::band (band, suffix))->load() > 0.5f; }
    bool isHeard (int band) const;
    juce::Colour colourOf (int band) const { return getBandColour (band, numBands); }
    juce::Colour handleColour (int band) const;
    int numSplits() const noexcept { return numBands - 1; }
    float lineY (float x) const;
    Hit hitTestAt (juce::Point<float>) const;

    void followBands();
    void updateHover (juce::Point<float>);
    void beginDrag (std::initializer_list<juce::RangedAudioParameter*>);
    void endDrag();
    void selectBand (int band);
    void rebuildResponses();
    void chainsChanged() override { repaintAll(); }
    void showBandMenu (int band, float x);
    void showSplitMenu (int split);
    void promptLevel (int band);
    void promptFrequency (int split);
    void resetParam (juce::RangedAudioParameter&);
    void toggleBandFlag (int band, const char* suffix, bool exclusive);

    void drawFront (juce::Graphics&);
    SpectrumRaster::Look spectrumLook() const;
    SpectrumRaster::Levels spectrumLevels() const;
    void drawSpectrum (juce::Graphics&);
    void drawResponses (juce::Graphics&);
    void drawSplitLines (juce::Graphics&);
    void drawScale (juce::Graphics&);
    void drawLevelLine (juce::Graphics&);
    void drawHandles (juce::Graphics&);
    void drawHeaders (juce::Graphics&);
    void drawSplitTabs (juce::Graphics&);
    void drawAddTabs (juce::Graphics&);
};

} // namespace stsplit
