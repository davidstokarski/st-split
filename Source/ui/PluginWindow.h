#pragma once
#include "../Params.h"

namespace stsplit
{

/** A hosted plug-in's own editor in a floating window (always on top, so it stays above the host's plug-in
    windows). Plug-ins without an editor get JUCE's generic parameter editor. The window must be deleted before
    its plug-in instance: the owner closes it from ChainHost::Listener::slotRemoved. */
class PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (juce::AudioPluginInstance&, const juce::String& title, std::function<void()> onCloseRequested);
    ~PluginWindow() override;

    void closeButtonPressed() override { if (onClose) onClose(); }

    /** Whether the user has clicked, dragged, scrolled or typed in here within the last second. The plug-in's view is none of JUCE's, so
        this asks macOS. Elsewhere it is always false: there only what a plug-in reports as a gesture counts as an edit.
        May be asked all the time (a plug-in that reports its meters): it looks 20 times a second at most. */
    bool isUserAtWork();

private:
    std::function<void()> onClose;
    double lastLook = 0.0;
    bool atWork = false;
    bool look() const;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginWindow)
};

} // namespace stsplit
