#pragma once
#include "../Params.h"

namespace stsplit
{

/** What runs inside each band (the hosted plug-in chains). Implemented by ChainHost; tests use fakes. */
struct BandProcessor
{
    virtual ~BandProcessor() = default;
    /** Processing latency of band `band`'s chain in samples (constant while it doesn't change structure). */
    virtual int getBandLatency (int band) const noexcept = 0;
    /** Processes the band in place. Returns false if the chain could not run this block (e.g. it is being edited);
        the engine then substitutes the latency-aligned dry signal so the output stays continuous. */
    virtual bool processBand (int band, juce::AudioBuffer<float>& buffer, int numSamples) noexcept = 0;
    /** True if processBand (band, ...) would run and leave the buffer as it is (no plug-ins in the band), so the engine
        can skip copying it. */
    virtual bool isBandEmpty (int) const noexcept { return false; }
};

struct EngineSettings
{
    int numBands = kMinBands;   // the bands in use, from the bottom; `crossovers` and `bands` beyond them are ignored
    st::dsp::Crossover::Slope slope = st::dsp::Crossover::Slope::db24;
    std::array<float, kMaxCrossovers> crossovers {};
    float inputGainDb = 0.0f, outputGainDb = 0.0f, mix = 1.0f;

    struct Band
    {
        float levelDb = 0.0f, mix = 1.0f;
        bool bypass = false;   // skip the chain (band passes straight through)
        bool audible = true;   // mute / solo result

        ST_EQUAL_IF_ALL_MEMBERS_ARE (Band)
    };
    std::array<Band, kMaxBands> bands {};

    ST_EQUAL_IF_ALL_MEMBERS_ARE (EngineSettings)
};

/** Input gain → phase-coherent Linkwitz-Riley split → per band: chain (BandProcessor), latency-aligned dry/wet mix,
    level, mute/solo → per-band latency compensation so every band arrives together → sum → output gain.

    Latency: every band is delayed to the slowest chain (L = max band latency, bypassed bands included so toggling
    bypass doesn't change the latency reported to the host). Within a band the dry signal is delayed by the chain's
    own latency before mixing, so partial mix never combs.

    Another number of bands is another crossover network: the output dips for a few milliseconds around the switch, so that
    adding or removing a split never clicks. Everything else changes smoothly.

    Chain taps (optional, for the "Changes" analyser): what goes into the chains and what comes out of them, summed over
    the bands as mono. Both arrive with the engine's latency, so they line up with each other sample by sample.

    prepare(): message thread (allocates). process(): audio thread, allocation-free, numSamples <= maxBlockSize. */
class Engine
{
public:
    void prepare (double sampleRate, int maxBlockSize, int numChannels, int maxLatencySamples);
    void reset() noexcept;
    void setSettings (const EngineSettings&) noexcept;

    /** `tapChains`: also fill the chain taps. It never changes the audio written to `io`. */
    void process (juce::AudioBuffer<float>& io, int numSamples, BandProcessor* chains, bool tapChains = false) noexcept;

    /** Mono taps of the last process (..., true) call, `numSamples` long:
          in  = sum of the bands just before their chains (after the input gain)
          out = sum of dry + mix * (chain output - dry) per band, mix = band Mix * global Mix
        Band Level, mute / solo and the output gain are in neither. A bypassed band, an empty chain or one that couldn't
        run this block adds exactly the same to both. After switching the taps on they start from silence, so a band that
        is ahead of the slowest one shows up by that difference later. */
    const float* getChainInTap() const noexcept  { return tapIn.out.data(); }
    const float* getChainOutTap() const noexcept { return tapOut.out.data(); }

    /** Latency used by the last process() call (= the latency the host should be told). */
    int getLatencySamples() const noexcept { return latency; }
    int getMaxLatencySamples() const noexcept { return maxLatency; }
    int getMaxBlockSize() const noexcept { return maxBlock; }

    const st::dsp::Crossover& getCrossover() const noexcept { return crossover; }

    /** Peak level of each band's output (linear), for the UI. Any thread. */
    float getBandPeak (int band) const noexcept { return bandPeak[(size_t) band].load (std::memory_order_relaxed); }

private:
    void applySettings() noexcept;
    void snapBands() noexcept;
    void switchBands() noexcept;
    void render (juce::AudioBuffer<float>& io, int start, int numSamples, BandProcessor* chains, bool tapChains) noexcept;
    void applyGain (st::dsp::LinearSmoother&, juce::AudioBuffer<float>&, int channels, int numSamples) noexcept;

    double sr = 48000.0;
    int maxBlock = 0, numCh = 2, maxLatency = 0, latency = 0;
    EngineSettings settings;

    // Changing the number of bands: fade out, switch to `next`, fade in.
    EngineSettings next;
    bool changing = false, ran = false;     // ran: something was played since reset(), so there is something to fade
    int fadeLength = 1, fadePosition = 1;   // the output's gain is position / length

    st::dsp::Crossover crossover;
    juce::AudioBuffer<float> input;
    juce::AudioBuffer<float> ramps;   // gains that are moving, one value per sample
    std::array<juce::AudioBuffer<float>, st::dsp::Crossover::kMaxBands> bandBuffers;   // crossover writes all of them
    std::array<juce::AudioBuffer<float>, kMaxBands> dryBuffers;
    std::array<st::dsp::DelayLine, kMaxBands> dryDelay, alignDelay;
    std::array<int, kMaxBands> age {};   // samples the band's delay lines hold since it came into use; what is older is not its own

    st::dsp::LinearSmoother inGain, outGain;
    std::array<st::dsp::LinearSmoother, kMaxBands> level, wetMix, audible;
    std::array<std::atomic<float>, kMaxBands> bandPeak {};

    /** Sums the bands of one tap, each `delay` samples into the future, so one line aligns all of them. */
    struct Tap
    {
        std::vector<float> line, out;   // line: the sums still to come, next sample first
        int pending = 0;                // samples of `line` in use; the rest is zero

        void prepare (int maxDelay, int maxBlockSize);
        void clear() noexcept;
        float* at (int delay, int numSamples) noexcept;   // where to add a band that arrives `delay` samples from now
        void finish (int start, int numSamples) noexcept; // moves the next numSamples to `out`, from `start` on
    };
    Tap tapIn, tapOut;
    bool tapped = false;
    void addToTaps (int band, const juce::AudioBuffer<float>& dry, const juce::AudioBuffer<float>& wet, int channels, int delay, int numSamples) noexcept;
};

} // namespace stsplit
