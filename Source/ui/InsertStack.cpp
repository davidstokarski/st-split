#include "InsertStack.h"
#include "PluginBrowser.h"

namespace stsplit
{

namespace
{
    const juce::String dragPrefix = "st-split-slot:";

    constexpr float meterMinDb = -54.0f, meterFallDb = 26.0f;   // per second
}

//==============================================================================
InsertSlot::InsertSlot (InsertStack& s, const ChainHost::SlotInfo& i) : stack (s), info (i)
{
    juce::String tip = info.name + "  (" + info.manufacturer + ", " + info.format + ")";
    if (info.status == ChainHost::Status::failed)
        tip << "\n" << info.error << ". Its settings are kept; reinstall it and reopen the session.";
    else
    {
        if (info.latencySamples > 0)
            tip << "\nLatency " << juce::String (1000.0 * info.latencySamples / juce::jmax (1.0, stack.getProcessor().getSampleRate()), 1) << " ms";
        tip << "\nClick to open. " << st::platform::kAltKey << "-click bypasses, " << st::platform::kCmdKey << "-click removes, drag to reorder or move to another band.";
    }
    setTooltip (tip);
}

juce::Rectangle<float> InsertSlot::powerBox() const
{
    return juce::Rectangle<float> (13.0f, 13.0f).withCentre ({ 13.6f, (float) getHeight() * 0.5f });
}

juce::Rectangle<float> InsertSlot::removeBox() const
{
    return juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ (float) getWidth() - 18.0f, (float) getHeight() * 0.5f });
}

juce::Rectangle<float> InsertSlot::meterBox() const
{
    return juce::Rectangle<float> (27.2f, 2.4f).withCentre ({ (float) getWidth() - 12.8f - 13.6f, (float) getHeight() * 0.5f });
}

InsertSlot::Part InsertSlot::partAt (juce::Point<float> p) const
{
    if (! isMouseOver (true)) return Part::none;
    if (powerBox().expanded (5.0f).contains (p)) return Part::power;
    if (removeBox().expanded (4.0f).contains (p)) return Part::remove;
    return Part::body;
}

bool InsertSlot::tick (double dt, float peak)
{
    hoverAmt.setTarget (isMouseOver (true) && ! dragging ? 1.0f : 0.0f);
    if (hoverAmt.tick (dt, 18.0f)) repaint();

    meterDb = juce::jmax (-100.0f, meterDb - meterFallDb * (float) dt, isRunning() ? juce::Decibels::gainToDecibels (peak, -100.0f) : -100.0f);
    const float v = juce::jlimit (0.0f, 1.0f, (meterDb - meterMinDb) / -meterMinDb);
    if (std::abs (v - shownMeter) * meterBox().getWidth() <= 0.2f && ! (v <= 0.0f && shownMeter > 0.0f)) return false;
    shownMeter = v;
    return true;
}

void InsertSlot::paint (juce::Graphics& g)
{
    still.draw (g, *this, getLocalBounds(), { hoverAmt.current, hoverPart, editorOpen, dragging, divider, forDragImage, stack.getColour() },
                [this] (juce::Graphics& p) { paintRow (p); });

    if (shownMeter <= 0.0f || ! isRunning() || (hoverAmt.current > 0.5f && ! forDragImage)) return;
    const auto m = meterBox();
    g.setColour (stack.getColour().withAlpha (0.88f * strength()));
    g.fillRoundedRectangle (m.withWidth (juce::jmax (2.4f, m.getWidth() * shownMeter)), 1.2f);
}

void InsertSlot::paintRow (juce::Graphics& g)
{
    const auto& t = st::Theme::get();
    const auto white = juce::Colours::white;
    const auto colour = stack.getColour();
    const bool failed = info.status == ChainHost::Status::failed, loading = info.status == ChainHost::Status::loading;
    const float hover = hoverAmt.current;
    const auto r = getLocalBounds().toFloat();

    if (forDragImage)
    {
        g.setColour (t.bg3.withAlpha (0.96f));
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (white.withAlpha (0.2f));
        g.drawRoundedRectangle (r.reduced (0.5f), 6.5f, 1.0f);
    }
    else if (divider)
    {
        g.setColour (white.withAlpha (0.08f));
        g.fillRect (11.2f, 0.0f, r.getWidth() - 22.4f, 0.8f);
    }

    // a row lights up under the pointer, and stays faintly lit while its plug-in's window is open
    const auto light = r.reduced (3.5f, 1.8f);
    if (editorOpen && ! forDragImage)
    {
        g.setColour (colour.withAlpha (0.13f));
        g.fillRoundedRectangle (light, 6.4f);
    }
    if (hover > 0.01f && ! forDragImage)
    {
        g.setColour (white.withAlpha (0.055f * hover));
        g.fillRoundedRectangle (light, 6.4f);
    }

    const float seen = strength();
    const bool hotPower = hoverPart == Part::power, hotRemove = hoverPart == Part::remove;
    const auto off = t.textFaint.interpolatedWith (t.bg1, 0.2f);
    const auto powerInk = failed ? t.danger : info.bypassed || loading ? (hotPower ? t.text : off) : colour.interpolatedWith (white, hotPower ? 0.45f : 0.1f);
    st::icons::draw (g, st::icons::Icon::power, powerBox(), powerInk.withMultipliedAlpha (seen), 1.75f);

    // right side: meter or state, replaced by the remove button while hovered
    auto text = r.withTrimmedLeft (28.8f).withTrimmedRight (46.0f);
    const auto state = failed ? juce::String ("Not installed") : info.bypassed ? juce::String ("Off") : juce::String();
    const bool removable = hover > 0.5f && ! forDragImage;
    g.setFont (st::fonts::medium (11.0f));
    const float stateW = state.isEmpty() ? 0.0f : st::fonts::stringWidth (g.getCurrentFont(), state) + 2.0f;
    const bool roomForState = r.getWidth() - 28.8f - 20.0f - stateW > 58.0f;   // else the tooltip says it
    if (removable)
    {
        g.setOpacity (1.0f);
        st::icons::draw (g, st::icons::Icon::close, removeBox(), (hotRemove ? t.text : style::quietInk()).withMultipliedAlpha ((hover - 0.5f) * 2.0f), 1.9f);
        text = r.withTrimmedLeft (28.8f).withTrimmedRight (32.0f);
    }
    else if (state.isNotEmpty())
    {
        text = r.withTrimmedLeft (28.8f).withTrimmedRight (roomForState ? 20.0f + stateW : 12.0f);
        if (roomForState)
        {
            g.setColour ((failed ? t.danger : t.textFaint).withMultipliedAlpha (seen));
            g.drawText (state, r.withTrimmedRight (12.8f), juce::Justification::centredRight, false);
        }
    }
    else if (! loading)
    {
        const auto m = meterBox();
        g.setColour (juce::Colours::black.withAlpha (0.42f * seen));
        g.fillRoundedRectangle (m, 1.2f);
    }

    auto name = info.name;
    if (loading) name << "  " << style::ellipsis();
    g.setFont (st::fonts::semibold (12.8f));
    g.setColour ((failed ? t.danger : info.bypassed || loading ? off : t.text).withMultipliedAlpha (seen));
    g.drawText (name, text, juce::Justification::centredLeft, true);
}

void InsertSlot::mouseMove (const juce::MouseEvent& e)
{
    const auto p = partAt (e.position);
    if (p != hoverPart) { hoverPart = p; repaint(); }
}

void InsertSlot::mouseDown (const juce::MouseEvent& e)
{
    downPart = partAt (e.position);
    dragging = false;
    if (stack.onSelected) stack.onSelected (stack.getBand());
    if (e.mods.isPopupMenu()) { downPart = Part::none; showContextMenu(); }
}

void InsertSlot::mouseDrag (const juce::MouseEvent& e)
{
    if (downPart != Part::body || dragging || e.getDistanceFromDragStart() < 5) return;
    if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
    {
        forDragImage = true;
        auto image = createComponentSnapshot (getLocalBounds(), true, 2.0f);
        forDragImage = false;
        image.multiplyAllAlphas (0.9f);
        dragging = true;
        container->startDragging (dragPrefix + info.uid, this, juce::ScaledImage (image, 2.0));
        repaint();
    }
}

void InsertSlot::mouseUp (const juce::MouseEvent& e)
{
    const bool wasDragging = dragging;
    dragging = false;
    repaint();
    if (wasDragging || downPart == Part::none || partAt (e.position) != downPart) return;

    auto& chains = stack.getProcessor().getChains();
    const auto uid = info.uid;
    auto safe = juce::Component::SafePointer<InsertStack> (&stack);
    auto bypass = [&chains, uid, b = ! info.bypassed, safe] { if (safe != nullptr) chains.setSlotBypassed (uid, b); };
    auto remove = [&chains, uid, safe] { if (safe != nullptr) chains.removeSlot (uid); };

    // Logic's modifiers: Option-click bypasses, Cmd-click removes.
    if (downPart == Part::power || (downPart == Part::body && e.mods.isAltDown())) { juce::MessageManager::callAsync (bypass); return; }
    if (downPart == Part::remove || (downPart == Part::body && e.mods.isCommandDown())) { juce::MessageManager::callAsync (remove); return; }
    if (info.status == ChainHost::Status::ready && stack.onOpenEditor) stack.onOpenEditor (uid);
}

void InsertSlot::showContextMenu()
{
    auto& chains = stack.getProcessor().getChains();
    const auto uid = info.uid;
    const int band = stack.getBand();
    auto safe = juce::Component::SafePointer<InsertStack> (&stack);

    juce::PopupMenu m;
    m.addSectionHeader (info.name);
    m.addItem ("Open editor", info.status == ChainHost::Status::ready, false,
               [safe, uid] { if (safe != nullptr && safe->onOpenEditor) safe->onOpenEditor (uid); });
    m.addItem ("Bypass", true, info.bypassed, [&chains, uid, b = ! info.bypassed, safe] { if (safe != nullptr) chains.setSlotBypassed (uid, b); });
    m.addSeparator();
    const int numBands = stack.getProcessor().getNumBands();
    for (int other = 0; other < numBands; ++other)
        if (other != band)
            m.addItem ("Move to " + getBandName (other, numBands) + " band", chains.canAdd (other), false,
                       [&chains, uid, other, safe] { if (safe != nullptr) chains.moveSlot (uid, other, kMaxSlots); });
    m.addItem ("Replace with" + style::ellipsis(), [self = juce::Component::SafePointer<InsertSlot> (this), &chains, uid, safe, name = info.name]
    {
        if (safe == nullptr || self == nullptr) return;
        PluginBrowser::show (*self, self->getLocalBounds(), chains.getCatalog(), safe->getBand(), safe->getColour(), "Replace", name,
                             [&chains, uid, safe] (const juce::PluginDescription& d) { if (safe != nullptr) chains.replacePlugin (uid, d); });
    });
    m.addSeparator();
    m.addItem ("Remove", [&chains, uid, safe] { if (safe != nullptr) chains.removeSlot (uid); });
    st::showMenu (m, nullptr, {}, true);
}

//==============================================================================
InsertStack::InsertStack (StSplitProcessor& p, int b) : proc (p), band (b)
{
    setOpaque (false);
    proc.getChains().addListener (this);
    rebuild();
    height.snap (height.target);
    for (auto& [uid, y] : rowY) y.snap (y.target);
    resized();
}

InsertStack::~InsertStack()
{
    proc.getChains().removeListener (this);
}

void InsertStack::tick (double dt)
{
    const bool gliding = height.tick (dt, 16.0f);
    bool moving = gliding;
    for (auto& [uid, y] : rowY) moving |= y.tick (dt, 16.0f);
    if (moving) { resized(); repaint(); }

    addAmt.setTarget (addHover ? 1.0f : 0.0f);
    if (addAmt.tick (dt, 18.0f)) repaint();

    // the meters that moved, in one go: a few tiny areas cost the system more than one around them
    juce::Rectangle<int> meters;
    for (auto* s : slots)
        if (s->tick (dt, proc.getChains().readSlotPeak (s->getUid()))) meters = meters.getUnion (s->getMeterArea() + s->getPosition());
    if (! meters.isEmpty()) repaint (meters);
}

void InsertStack::setOpenEditors (const juce::StringArray& uids)
{
    openEditors = uids;
    for (auto* s : slots) s->setEditorOpen (openEditors.contains (s->getUid()));
}

void InsertStack::rebuild()
{
    slots.clear();
    std::map<juce::String, st::Animated> kept;
    const auto infos = proc.getChains().getSlots (band);
    for (auto& s : infos)
    {
        auto* slot = slots.add (new InsertSlot (*this, s));
        slot->setEditorOpen (openEditors.contains (s.uid));
        slot->setHasDivider (slots.size() > 1);
        addAndMakeVisible (slot);
    }
    for (int i = 0; i < slots.size(); ++i)
    {
        const auto& uid = slots[i]->getUid();
        auto& y = kept[uid];
        if (auto it = rowY.find (uid); it != rowY.end()) y = it->second;
        else y.snap (rowTop (i));
        y.setTarget (rowTop (i));
    }
    rowY = std::move (kept);
    height.setTarget (2.0f * padding + currentRowHeight() * (float) numRows());
    resized();
    repaint();
}

void InsertStack::showAddMenu (int index, juce::Component* target)
{
    if (! proc.getChains().canAdd (band)) return;
    auto safe = juce::Component::SafePointer<InsertStack> (this);
    auto& anchor = target != nullptr ? *target : *static_cast<juce::Component*> (this);
    const auto area = target != nullptr ? target->getLocalBounds() : slotBounds (juce::jmin (slots.size(), kMaxSlots - 1));
    PluginBrowser::show (anchor, area, proc.getChains().getCatalog(), band, getColour(),
                         "Add to " + getBandName (band, proc.getNumBands()), proc.getBandRangeText (band),
                         [safe, index] (const juce::PluginDescription& d)
    {
        if (auto* self = safe.getComponent())
        {
            const auto uid = self->proc.getChains().addPlugin (self->band, index, d);
            if (uid.isNotEmpty() && self->onOpenEditor && self->proc.getChains().getInstance (uid) != nullptr)
                self->onOpenEditor (uid);
        }
    });
}

juce::Rectangle<int> InsertStack::slotBounds (int index) const
{
    const int y = juce::roundToInt (rowTop (index));
    return { 0, y, getWidth(), juce::roundToInt (rowTop (index + 1)) - y };
}

void InsertStack::resized()
{
    for (int i = 0; i < slots.size(); ++i)
    {
        const auto it = rowY.find (slots[i]->getUid());
        const auto row = slotBounds (i);
        slots[i]->setBounds (row.withY (it != rowY.end() ? juce::roundToInt (it->second.current) : row.getY()));
    }
}

bool InsertStack::hitTest (int x, int y)
{
    // Only the rack itself takes the mouse: the display underneath stays usable.
    if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor (this))
        if (container->isDragAndDropActive()) return true;
    return juce::Rectangle<int> (0, 0, getWidth(), getGlassHeight()).contains (x, y);
}

void InsertStack::paint (juce::Graphics& g)
{
    if (! showsAddSlot()) return;
    const auto row = slotBounds (slots.size());
    addRow.draw (g, *this, row, { addAmt.current, slots.isEmpty() }, [&] (juce::Graphics& p) { paintAddRow (p, row.toFloat()); });
}

void InsertStack::paintAddRow (juce::Graphics& g, juce::Rectangle<float> row)
{
    const auto& t = st::Theme::get();
    const float hover = addAmt.current;
    if (! slots.isEmpty())
    {
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.fillRect (11.2f, row.getY(), row.getWidth() - 22.4f, 0.8f);
    }
    if (hover > 0.01f)
    {
        g.setColour (juce::Colours::white.withAlpha (0.055f * hover));
        g.fillRoundedRectangle (row.reduced (3.5f, 1.8f), 6.4f);
    }
    const auto ink = t.textDim.interpolatedWith (t.text, hover);
    st::icons::draw (g, st::icons::Icon::plus, juce::Rectangle<float> (13.0f, 13.0f).withCentre ({ 13.6f, row.getCentreY() }), ink, 1.75f);
    g.setColour (ink);
    g.setFont (st::fonts::semibold (12.4f));
    g.drawText ("Add plug-in", row.withTrimmedLeft (28.8f), juce::Justification::centredLeft, true);
}

void InsertStack::paintOverChildren (juce::Graphics& g)
{
    if (dropIndex < 0) return;
    const float y = juce::jmax (1.0f, rowTop (dropIndex) - 1.0f);
    g.setColour (dropRefused ? st::Theme::get().danger : getColour());
    g.fillRoundedRectangle (8.0f, y, (float) getWidth() - 16.0f, 2.0f, 1.0f);
}

void InsertStack::mouseMove (const juce::MouseEvent& e)
{
    const bool over = isAddRowAt (e.getPosition());
    if (over != addHover)
    {
        addHover = over;
        setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }
}

void InsertStack::mouseExit (const juce::MouseEvent&)
{
    addHover = false;
}

void InsertStack::mouseUp (const juce::MouseEvent& e)
{
    if (onSelected) onSelected (band);   // the browser below adds to this band, whichever one was selected
    if (isAddRowAt (e.getPosition()) && isAddRowAt (e.getMouseDownPosition()))
        showAddMenu (slots.size(), nullptr);
}

//==============================================================================
int InsertStack::indexForY (float y) const
{
    int i = 0;
    for (auto* s : slots)
        if (y > (float) s->getBounds().getCentreY()) ++i;
    return i;
}

bool InsertStack::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith (dragPrefix);
}

void InsertStack::itemDragEnter (const SourceDetails& d)
{
    itemDragMove (d);
}

void InsertStack::itemDragMove (const SourceDetails& d)
{
    const auto uid = d.description.toString().fromFirstOccurrenceOf (dragPrefix, false, false);
    const bool fromHere = proc.getChains().findBand (uid) == band;
    const int idx = indexForY (d.localPosition.toFloat().y);
    const bool refused = ! fromHere && ! proc.getChains().canAdd (band);
    if (idx != dropIndex || refused != dropRefused)
    {
        dropIndex = idx;
        dropRefused = refused;
        repaint();
    }
}

void InsertStack::itemDragExit (const SourceDetails&)
{
    dropIndex = -1;
    repaint();
}

void InsertStack::itemDropped (const SourceDetails& d)
{
    const auto uid = d.description.toString().fromFirstOccurrenceOf (dragPrefix, false, false);
    const int idx = dropIndex >= 0 ? dropIndex : slots.size();
    dropIndex = -1;
    repaint();
    if (onSelected) onSelected (band);

    auto safe = juce::Component::SafePointer<InsertStack> (this);
    juce::MessageManager::callAsync ([safe, uid, idx]
    {
        if (auto* self = safe.getComponent())
            self->proc.getChains().moveSlot (uid, self->band, idx);
    });
}

} // namespace stsplit
