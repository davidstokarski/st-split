#include "PluginWindow.h"

#if JUCE_MAC
 #include <CoreGraphics/CoreGraphics.h>
 #include <objc/message.h>
#endif

namespace stsplit
{

PluginWindow::PluginWindow (juce::AudioPluginInstance& instance, const juce::String& title, std::function<void()> onCloseRequested)
    : juce::DocumentWindow (title, st::Theme::get().bg1, juce::DocumentWindow::closeButton),
      onClose (std::move (onCloseRequested))
{
    juce::AudioProcessorEditor* editor = instance.hasEditor() ? instance.createEditorAndMakeActive() : nullptr;
    if (editor == nullptr)
    {
        auto* generic = new juce::GenericAudioProcessorEditor (instance);
        generic->setSize (juce::jmax (360, generic->getWidth()), juce::jmax (240, generic->getHeight()));
        editor = generic;
    }

    setUsingNativeTitleBar (true);
    setContentOwned (editor, true);
    setResizable (editor->isResizable(), false);
    setAlwaysOnTop (true);
}

PluginWindow::~PluginWindow()
{
    clearContentComponent();   // the editor goes first, while its plug-in is still alive
}

bool PluginWindow::isUserAtWork()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - lastLook >= 50.0)
    {
        lastLook = now;
        atWork = look();
    }
    return atWork;
}

bool PluginWindow::look() const
{
   #if JUCE_MAC
    const auto* peer = getPeer();
    if (peer == nullptr) return false;
    // In front (a menu of the plug-in's may reach beyond the window), or under the pointer: scrolling needs no click. The peer's own
    // isFocused() says no while a view of the plug-in has the keyboard.
    auto* view = static_cast<id> (peer->getNativeHandle());
    auto* window = reinterpret_cast<id (*) (id, SEL)> (objc_msgSend) (view, sel_registerName ("window"));
    const bool inFront = window != nullptr && reinterpret_cast<BOOL (*) (id, SEL)> (objc_msgSend) (window, sel_registerName ("isKeyWindow"));
    if (! inFront && ! getScreenBounds().contains (juce::Desktop::getMousePosition())) return false;

    for (const auto type : { kCGEventLeftMouseDown, kCGEventLeftMouseUp, kCGEventLeftMouseDragged, kCGEventKeyDown, kCGEventScrollWheel, kCGEventRightMouseDown, kCGEventRightMouseUp })
        if (CGEventSourceSecondsSinceLastEventType (kCGEventSourceStateCombinedSessionState, type) < 1.0) return true;
   #endif
    return false;
}

} // namespace stsplit
