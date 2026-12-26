#pragma once
#include "SplitDisplay.h"
#include "Style.h"

namespace stsplit
{

class InsertStack;

/** One hosted plug-in as a row of its band's rack: power icon (band colour while it runs), name, and on the right a
    small level meter, or "Off" / "Not installed". Hovering swaps the right side for a remove button.
    Click opens the plug-in's window, the power icon or Option-click bypasses, Cmd-click removes, drag reorders or
    moves it to another band, right-click for more. */
class InsertSlot : public juce::Component, public juce::SettableTooltipClient
{
public:
    InsertSlot (InsertStack&, const ChainHost::SlotInfo&);

    const juce::String& getUid() const noexcept { return info.uid; }
    void setEditorOpen (bool b) { if (editorOpen != b) { editorOpen = b; repaint(); } }
    void setHasDivider (bool b) { if (divider != b) { divider = b; repaint(); } }
    /** Moves the meter and the hover light; `peak` = the plug-in's output peak since the last frame (linear). Returns true
        if the meter (getMeterArea) has to be painted again. */
    bool tick (double dt, float peak);
    juce::Rectangle<int> getMeterArea() const { return meterBox().expanded (1.5f).getSmallestIntegerContainer(); }

    void paint (juce::Graphics&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { hoverPart = Part::none; repaint(); }
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    enum class Part { none, power, body, remove };
    InsertStack& stack;
    ChainHost::SlotInfo info;
    bool editorOpen = false, dragging = false, divider = false, forDragImage = false;
    Part hoverPart = Part::none, downPart = Part::none;
    st::Animated hoverAmt;
    float meterDb = -100.0f, shownMeter = 0.0f;

    /** What the row shows besides the level (`info` stays as it is: another state makes another row). It is kept as a
        picture, because the analyser moves behind the row in every frame. */
    struct Look
    {
        float hover;
        Part hoverPart;
        bool editorOpen, dragging, divider, forDragImage;
        juce::Colour colour;
        bool operator== (const Look&) const = default;
    };
    st::StillPicture<Look> still;
    void paintRow (juce::Graphics&);
    float strength() const { return dragging && ! forDragImage ? 0.35f : 1.0f; }

    juce::Rectangle<float> powerBox() const;
    juce::Rectangle<float> removeBox() const;
    juce::Rectangle<float> meterBox() const;
    bool isRunning() const { return info.status == ChainHost::Status::ready && ! info.bypassed; }
    Part partAt (juce::Point<float>) const;
    void showContextMenu();
};

//==============================================================================
/** A band's plug-in rack, lying on one pane of smoked glass (GlassPane) inside the band's column: its plug-ins top to
    bottom (signal order), then "Add plug-in", which is always there until the band is full. The whole rack is a drop
    target for rows dragged from any band. The editor positions it over its band every frame. */
class InsertStack : public juce::Component, public juce::DragAndDropTarget, private ChainHost::Listener
{
public:
    InsertStack (StSplitProcessor&, int band);
    ~InsertStack() override;

    int getBand() const noexcept { return band; }
    juce::Colour getColour() const { return getBandColour (band, proc.getNumBands()); }
    StSplitProcessor& getProcessor() noexcept { return proc; }

    /** Height of the rack's glass (glides when plug-ins come and go). The component itself is taller while a row is
        being dragged, so a short rack is easy to hit. */
    int getGlassHeight() const { return juce::roundToInt (height.current); }
    static constexpr int minDropHeight = 180;
    /** The "Add plug-in" row (local coordinates); empty once the band is full. */
    juce::Rectangle<int> getAddRowBounds() const { return showsAddSlot() ? slotBounds (slots.size()) : juce::Rectangle<int>(); }
    /** Once per display frame: moves rows, meters and lights. */
    void tick (double dt);
    void setOpenEditors (const juce::StringArray& uids);

    std::function<void (const juce::String& uid)> onOpenEditor;
    std::function<void (int band)> onSelected;

    /** Opens the plug-in menu; the choice is inserted at `index`. Null target = at the mouse. */
    void showAddMenu (int index, juce::Component* target);

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool hitTest (int x, int y) override;

    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragEnter (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

    /** A row is 25 px; a full rack shrinks its rows a little so it ends above the level pills' travel. */
    static constexpr float rowHeight = 25.0f, padding = 2.4f, maxHeight = SplitDisplay::stackBottom - SplitDisplay::stackTop;
    static constexpr float cornerRadius = 10.4f;

private:
    StSplitProcessor& proc;
    const int band;
    bool addHover = false;
    st::Animated height, addAmt;
    std::map<juce::String, st::Animated> rowY;   // by slot uid: a moved plug-in glides to its new row
    int dropIndex = -1;
    bool dropRefused = false;
    juce::StringArray openEditors;
    juce::OwnedArray<InsertSlot> slots;
    struct AddLook { float hover; bool first; bool operator== (const AddLook&) const = default; };
    st::StillPicture<AddLook> addRow;
    void paintAddRow (juce::Graphics&, juce::Rectangle<float> row);

    int numRows() const { return juce::jmin (kMaxSlots, slots.size() + 1); }
    float currentRowHeight() const { return juce::jmin (rowHeight, (maxHeight - 2.0f * padding) / (float) numRows()); }
    float rowTop (int index) const { return padding + currentRowHeight() * (float) index; }
    juce::Rectangle<int> slotBounds (int index) const;
    bool showsAddSlot() const { return slots.size() < kMaxSlots; }
    bool isAddRowAt (juce::Point<int> p) const { return getAddRowBounds().contains (p); }
    int indexForY (float y) const;
    void rebuild();
    void chainsChanged() override { rebuild(); }
};

} // namespace stsplit
