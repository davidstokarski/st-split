// A tiny effect for ST Split's tests where there are no built-in Audio Units to host (Windows): a gain with an optional
// reported latency, two parameters and JUCE's generic editor. Built several times with different names (see ../CMakeLists.txt).
#include <juce_audio_utils/juce_audio_utils.h>

#ifndef FIXTURE_LATENCY
 #define FIXTURE_LATENCY 0
#endif

struct Fixture : juce::AudioProcessor
{
    Fixture() : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo()).withOutput ("Out", juce::AudioChannelSet::stereo())),
                state (*this, nullptr, "FIXTURE", { std::make_unique<juce::AudioParameterFloat> (juce::ParameterID ("amount", 1), "Amount", 0.0f, 1.0f, 0.5f),
                                                    std::make_unique<juce::AudioParameterFloat> (juce::ParameterID ("trim", 1), "Trim", 0.0f, 1.0f, 1.0f) })
    {
        setLatencySamples (FIXTURE_LATENCY);
    }

    void prepareToPlay (double, int) override
    {
        for (auto& r : ring) r.assign (FIXTURE_LATENCY + 1, 0.0f);
        pos = 0;
    }
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        const float gain = state.getRawParameterValue ("trim")->load();
        int p = pos;
        for (int c = 0; c < juce::jmin (2, buf.getNumChannels()); ++c)
        {
            auto* x = buf.getWritePointer (c);
            auto& r = ring[c];
            p = pos;
            for (int i = 0; i < buf.getNumSamples(); ++i)
            {
                r[(size_t) p] = x[i] * gain;
                p = (p + 1) % (int) r.size();
                x[i] = r[(size_t) p];   // the oldest sample: FIXTURE_LATENCY ago
            }
        }
        pos = p;
    }

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& m) override
    {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, m);
    }
    void setStateInformation (const void* d, int n) override
    {
        if (auto xml = getXmlFromBinary (d, n)) state.replaceState (juce::ValueTree::fromXml (*xml));
    }

    juce::AudioProcessorValueTreeState state;
    std::vector<float> ring[2];
    int pos = 0;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Fixture(); }
