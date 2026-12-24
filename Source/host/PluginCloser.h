#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace stsplit
{

/** Destroys a hosted plug-in that nothing uses any more: out of the audio snapshot, its editor closed, its listeners removed.

    An Audio Unit is stopped at once but destroyed a moment later (about 0.15 s), from the message loop. macOS passes an Audio Unit's
    parameter changes on through a block it queues there, which holds a bare pointer to the listener it is for. If the parameters move
    again while such a block runs, the next one is queued already, but the listener counts as idle: closed right then, it is freed under
    the queued block, and macOS throws (std::bad_function_call) and takes the DAW down. A few rounds of the loop later nothing is queued.

    Any other plug-in is destroyed before this returns. */
void closePlugin (std::unique_ptr<juce::AudioPluginInstance>);

/** How many are still waiting to be destroyed. */
int getNumPluginsClosing();

} // namespace stsplit
