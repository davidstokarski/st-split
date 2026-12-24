#pragma once
#include <st_shell/st_shell.h>

namespace stsplit
{

/** One split point = two bands; every further one divides a band. IDs follow ST Sat: "xover_<n>", "b<n>_<suffix>",
    both counted from the bottom, so band n lies between split n - 1 and split n. How many are in use is `num_bands`;
    the parameters of the rest keep their defaults. */
constexpr int kMinBands = 2;
constexpr int kMaxBands = 6;
constexpr int kMaxCrossovers = kMaxBands - 1;
/** Hosted plug-ins per band. */
constexpr int kMaxSlots = 8;

namespace ids
{
    inline const juce::String inputGain  = "in_gain";
    inline const juce::String outputGain = "out_gain";
    inline const juce::String mix        = "mix";
    inline const juce::String slope      = "xover_slope";
    inline const juce::String numBands   = "num_bands";
    inline const juce::String bypass     = "bypass";

    inline juce::String crossover (int i) { return "xover_" + juce::String (i + 1); }

    // Per-band parameter suffixes. Full ID: "b<n>_<suffix>", n = 1..kMaxBands
    inline const juce::StringArray bandSuffixes { "level", "mix", "mute", "solo", "bypass" };
    inline juce::String band (int b, const juce::String& suffix) { return "b" + juce::String (b + 1) + "_" + suffix; }
}

namespace defaults
{
    constexpr float crossovers[kMaxCrossovers] = { 400.0f, 1500.0f, 4000.0f, 7500.0f, 12000.0f };
}

/** Band names shown in the UI: "Low", "High", and "Mid" ("Mid 1", "Mid 2"...) in between. */
juce::String getBandName (int band, int numBands);
/** Identity colour of a band (warm for the bottom, cool for the top). */
juce::Colour getBandColour (int band, int numBands);

/** The first 15 parameters are those of 0.1 and 0.2, in their order; everything since then follows with a higher version
    hint (Logic sorts by it), so automation of older sessions still finds its parameter. Band parameters are named after
    what the band is at the moment ("High Level"): the processor tells the host when that changes. */
juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

} // namespace stsplit
