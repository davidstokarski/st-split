// Editor tests that go through the real mouse path: "Add plug-in" in both racks, whichever band is selected.
#include "PluginEditor.h"
#include "ui/PluginBrowser.h"
#include <st_shell/testing/st_test_app.h>

using namespace stsplit;

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    if (! ok) ++failures;
}

/** Clicks whatever component is under a point of the editor, as the mouse would. Returns that component. */
juce::Component* click (juce::Component& editor, juce::Point<int> at)
{
    auto* target = editor.getComponentAt (at);
    if (target == nullptr) return nullptr;
    const auto p = target->getLocalPoint (&editor, at).toFloat();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys::leftButtonModifier,
                              juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation, juce::MouseInputSource::defaultRotation,
                              juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY, target, target, now, p, now, 1, false);
    target->mouseDown (e);
    target->mouseUp (e);
    return target;
}

/** True if something light is painted in the row (the plus and the words), as the window shows it. */
bool rowIsDrawn (juce::Component& editor, InsertStack& stack)
{
    const auto row = editor.getLocalArea (&stack, stack.getAddRowBounds());
    if (row.isEmpty()) return false;
    const auto img = editor.createComponentSnapshot (row, true, 1.0f);
    int light = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth() / 2; ++x)
            light += img.getPixelAt (x, y).getBrightness() > 0.45f ? 1 : 0;
    return light > 40;
}

void closeBrowser()
{
    if (auto* b = PluginBrowser::getOpen()) b->keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
}
}

int uiTests (const juce::PluginDescription& effect)
{
    failures = 0;
    std::cout << "Add plug-in\n";
    StSplitProcessor p;
    auto& chains = p.getChains();
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);

    std::unique_ptr<juce::AudioProcessorEditor> owner (p.createEditor());
    owner->setSize (StSplitEditor::designWidth, StSplitEditor::designHeight);
    owner->setVisible (true);   // getComponentAt only finds visible components; there is no window
    auto& e = *dynamic_cast<StSplitEditor*> (owner.get());

    auto addRowCentre = [&] (int band) { auto& s = e.getStack (band); return e.getLocalPoint (&s, s.getAddRowBounds().getCentre()); };
    const int numBands = p.getNumBands();
    auto names = [numBands] (int band) { return getBandName (band, numBands); };

    // Empty, partly filled, one short of full; every band, whichever band is selected.
    for (const int count : { 0, 2, kMaxSlots - 1 })
    {
        for (int b = 0; b < numBands; ++b)
            while (chains.getNumSlots (b) < count) chains.addPlugin (b, chains.getNumSlots (b), effect);

        for (int selected = 0; selected < numBands; ++selected)
            for (int band = 0; band < numBands; ++band)
            {
                e.selectBand (selected);
                e.settle();
                const auto what = names (band) + ", " + names (selected) + " selected, " + juce::String (count) + " plug-ins: ";
                check (rowIsDrawn (e, e.getStack (band)), what + "the row is there");
                const bool hit = click (e, addRowCentre (band)) == &e.getStack (band);
                auto* browser = PluginBrowser::getOpen();
                check (hit && browser != nullptr && browser->getBand() == band, what + "a click opens the browser for " + names (band));
                check (e.getSelectedBand() == band, what + "... and selects it");
                closeBrowser();
            }
    }

    // What is chosen goes into the band that was clicked.
    for (int band = 0; band < numBands; ++band)
    {
        const int other = (band + 1) % numBands, before = chains.getNumSlots (other);
        e.selectBand (other);
        e.settle();
        click (e, addRowCentre (band));
        if (auto* browser = PluginBrowser::getOpen())
        {
            browser->setQuery (effect.name);
            browser->insertHighlighted();
        }
        check (chains.getNumSlots (band) == kMaxSlots && chains.getNumSlots (other) == (band == 0 ? before : kMaxSlots),
               "the chosen plug-in goes into " + names (band) + " while " + names (other) + " was selected");
        check (e.getStack (band).getAddRowBounds().isEmpty(), names (band) + " is full: the row is gone");
    }

    // ... and it is back as soon as there is room again.
    chains.removeSlot (chains.getSlots (0).front().uid);
    e.settle();
    check (rowIsDrawn (e, e.getStack (0)), "removing a plug-in brings the row back");

    // Dropping rows: into the other band, and to another place in the same one.
    std::cout << "Drag and drop\n";
    for (int b = 0; b < numBands; ++b)
        while (chains.getNumSlots (b) > 2 - b) chains.removeSlot (chains.getSlots (b).back().uid);   // two in Low, one in High
    e.settle();
    auto drop = [&] (int band, const juce::String& uid, float y)
    {
        auto& s = e.getStack (band);
        const juce::DragAndDropTarget::SourceDetails d ("st-split-slot:" + uid, &s, juce::Point<float> (60.0f, y).roundToInt());
        const bool taken = s.isInterestedInDragSource (d);
        s.itemDragEnter (d);
        s.itemDragMove (d);
        s.itemDropped (d);
        st::pumpMessages (0.05);
        e.settle();
        return taken;
    };
    const auto first = chains.getSlots (0)[0].uid, second = chains.getSlots (0)[1].uid, high = chains.getSlots (1)[0].uid;
    check (drop (0, first, 70.0f) && chains.getSlots (0)[0].uid == second && chains.getSlots (0)[1].uid == first, "a row dropped lower down comes after the others");
    check (drop (1, first, 2.0f) && chains.findBand (first) == 1 && chains.getSlots (1)[0].uid == first && chains.getSlots (1)[1].uid == high,
           "a row dropped at the top of the other band goes first there");
    check (e.getSelectedBand() == 1, "... and that band is selected");
    check (rowIsDrawn (e, e.getStack (0)) && rowIsDrawn (e, e.getStack (1)), "both racks still offer Add plug-in");

    // the tab under a split names the slope that is set
    auto& slope = p.param (ids::slope);
    const auto slopes = slope.getAllValueStrings();
    check (slopes.size() == 3, "three slopes, found " + juce::String (slopes.size()));
    for (int i = 0; i < slopes.size(); ++i)
        check (SplitDisplay::slopeLabel (i) + "/oct" == slopes[i], "the tab says " + SplitDisplay::slopeLabel (i) + " at " + slopes[i]);
    return failures;
}
