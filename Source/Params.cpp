#include "Params.h"

namespace stsplit
{

juce::String getBandName (int band, int numBands)
{
    if (band <= 0) return "Low";
    if (band >= numBands - 1) return "High";
    return numBands == 3 ? "Mid" : "Mid " + juce::String (band);
}

juce::Colour getBandColour (int band, int numBands)
{
    const juce::Colour low (0xffe6dccd), high (0xffa873f2);   // warm white low, purple high
    if (numBands <= 1) return low;
    return low.interpolatedWith (high, juce::jlimit (0.0f, 1.0f, (float) band / (float) (numBands - 1)));
}

namespace
{
    constexpr int kReleasedBands = 2;   // what 0.1 and 0.2 had

    /** A band's parameter. The host shows it under the band's present name; one that isn't in use is "Band 5 Level". */
    template <typename Base>
    struct BandParameter : Base
    {
        template <typename... Args>
        BandParameter (const juce::AudioParameterInt& numBands, int b, const juce::String& what, const juce::ParameterID& id, Args&&... args)
            : Base (id, what, std::forward<Args> (args)...), bands (numBands), band (b), suffix (" " + what) {}

        juce::String getName (int maxLength) const override   // any thread
        {
            const int n = bands.get();
            return ((band < n ? getBandName (band, n) : "Band " + juce::String (band + 1)) + suffix).substring (0, maxLength);
        }

        const juce::AudioParameterInt& bands;   // lives as long as this one: both belong to the processor
        const int band;
        const juce::String suffix;
    };
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    using namespace st::params;
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    // Set by adding and removing splits, which moves plug-ins along with it: nothing for an automation lane.
    auto numBands = std::make_unique<juce::AudioParameterInt> (juce::ParameterID { ids::numBands, 2 }, "Bands", kMinBands, kMaxBands, kReleasedBands,
                                                               juce::AudioParameterIntAttributes().withAutomatable (false));

    auto makeSplit = [] (int i, int hint)
    {
        return std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ids::crossover (i), hint }, "Split " + juce::String (i + 1) + " Frequency",
                                                            logarithmic (20.0f, 20000.0f), defaults::crossovers[i], hzAttributes());
    };
    auto makeBand = [&count = *numBands] (int b, int hint)
    {
        using Float = BandParameter<juce::AudioParameterFloat>;
        using Bool = BandParameter<juce::AudioParameterBool>;
        auto id = [b, hint] (const char* suffix) { return juce::ParameterID { ids::band (b, suffix), hint }; };
        auto group = std::make_unique<juce::AudioProcessorParameterGroup> ("band" + juce::String (b + 1),
                                                                           b < kReleasedBands ? getBandName (b, kReleasedBands) : "Band " + juce::String (b + 1), "|");
        group->addChild (std::make_unique<Float> (count, b, "Level", id ("level"), linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes()));
        group->addChild (std::make_unique<Float> (count, b, "Mix", id ("mix"), linear (0.0f, 100.0f, 0.01f), 100.0f, percentAttributes()));
        group->addChild (std::make_unique<Bool> (count, b, "Mute", id ("mute"), false));
        group->addChild (std::make_unique<Bool> (count, b, "Solo", id ("solo"), false));
        group->addChild (std::make_unique<Bool> (count, b, "Bypass", id ("bypass"), false));
        return group;
    };

    auto global = std::make_unique<juce::AudioProcessorParameterGroup> ("global", "Global", "|");
    global->addChild (makeFloat (ids::inputGain, "Input", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes()));
    global->addChild (makeFloat (ids::outputGain, "Output", linear (-24.0f, 24.0f, 0.01f), 0.0f, dbAttributes()));
    global->addChild (makeFloat (ids::mix, "Mix", linear (0.0f, 100.0f, 0.01f), 100.0f, percentAttributes()));
    global->addChild (makeChoice (ids::slope, "Split Slope", { "12 dB/oct", "24 dB/oct", "48 dB/oct" }, 1));
    global->addChild (makeSplit (0, 1));
    layout.add (std::move (global));
    for (int b = 0; b < kReleasedBands; ++b) layout.add (makeBand (b, 1));

    // Added in 0.3.0: more than one split. Only ever add below, with a higher hint for every release.
    auto splits = std::make_unique<juce::AudioProcessorParameterGroup> ("splits", "Splits", "|");
    splits->addChild (std::move (numBands));
    for (int i = kReleasedBands - 1; i < kMaxCrossovers; ++i) splits->addChild (makeSplit (i, 2));
    layout.add (std::move (splits));
    for (int b = kReleasedBands; b < kMaxBands; ++b) layout.add (makeBand (b, 2));

    // Added in 0.3.1: everything off, the power button of the card in the multiview
    layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { ids::bypass, 3 }, "Bypass", false));

    return layout;
}

} // namespace stsplit
