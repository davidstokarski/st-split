#include "PluginCloser.h"
#include <algorithm>
#include <cstdlib>
#include <vector>

#if JUCE_MAC
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace stsplit
{

#if JUCE_MAC
namespace
{
    /** The Audio Units that are waiting to be destroyed. Never deleted itself. (Our code stays loaded after a host has closed the last
        ST Split, as macOS never unloads a binary with Objective-C classes.) */
    class ClosingRoom
    {
    public:
        static ClosingRoom& get()
        {
            static auto* room = new ClosingRoom();
            return *room;
        }

        void add (std::unique_ptr<juce::AudioPluginInstance> plugin)
        {
            const juce::ScopedLock sl (lock);
            waiting.push_back ({ std::move (plugin), 0 });
            // A DAW that quits closes the session and is gone before the next round. Registered for every plug-in, now that everything it
            // has loaded is there: what is registered last is called first, so its own globals still exist by then.
            std::atexit ([] { get().processEnds(); });
            if (timer != nullptr) return;

            juceInUse = std::make_unique<juce::ScopedJuceInitialiser_GUI>();   // the last ST Split may be gone before they are
            CFRunLoopTimerContext context { 0, this, nullptr, nullptr, nullptr };
            timer = CFRunLoopTimerCreate (kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + interval, interval, 0, 0,
                                          [] (CFRunLoopTimerRef, void* room) { static_cast<ClosingRoom*> (room)->nextRound(); }, &context);
            // Only in the mode that macOS queues its blocks in, so they have always had their turn before the next round (a juce::Timer
            // also runs while a menu is open, when they don't).
            CFRunLoopAddTimer (CFRunLoopGetMain(), timer, kCFRunLoopDefaultMode);
        }

        int getNumWaiting() const
        {
            const juce::ScopedLock sl (lock);
            return (int) waiting.size();
        }

    private:
        static constexpr double interval = 0.05;
        static constexpr int numRounds = 3;

        struct Closing
        {
            std::unique_ptr<juce::AudioPluginInstance> plugin;
            int rounds;
        };

        juce::CriticalSection lock;
        std::vector<Closing> waiting;
        CFRunLoopTimerRef timer = nullptr;
        std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juceInUse;

        void nextRound()
        {
            {
                const juce::ScopedLock sl (lock);
                for (auto& c : waiting) ++c.rounds;
            }
            close (numRounds);
        }

        /** No message loop runs any more, so nothing that is queued there does: they can be closed at once. */
        void processEnds()
        {
            if (juce::MessageManager::existsAndIsCurrentThread()) close (0);
        }

        /** Destroys those that have waited for so many rounds. */
        void close (int rounds)
        {
            std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juceDone;   // destroyed last
            std::vector<Closing> done;                                   // destroyed without the lock: this is the plug-ins' own code
            const juce::ScopedLock sl (lock);
            const auto firstDone = std::stable_partition (waiting.begin(), waiting.end(), [rounds] (const Closing& c) { return c.rounds < rounds; });
            done.assign (std::make_move_iterator (firstDone), std::make_move_iterator (waiting.end()));
            waiting.erase (firstDone, waiting.end());

            if (waiting.empty() && timer != nullptr)
            {
                CFRunLoopTimerInvalidate (timer);
                CFRelease (timer);
                timer = nullptr;
                juceDone = std::move (juceInUse);
            }
        }
    };
}
#endif

void closePlugin (std::unique_ptr<juce::AudioPluginInstance> plugin)
{
    if (plugin == nullptr) return;

   #if JUCE_MAC
    if (plugin->getAudioUnitClient() != nullptr)
    {
        plugin->setPlayHead (nullptr);   // the host's, for the block it was given in
        plugin->releaseResources();
        ClosingRoom::get().add (std::move (plugin));
    }
   #endif
}

int getNumPluginsClosing()
{
   #if JUCE_MAC
    return ClosingRoom::get().getNumWaiting();
   #else
    return 0;
   #endif
}

} // namespace stsplit
