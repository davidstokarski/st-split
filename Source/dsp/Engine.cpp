#include "Engine.h"

namespace stsplit
{

void Engine::prepare (double sampleRate, int maxBlockSize, int numChannels, int maxLatencySamples)
{
    sr = sampleRate;
    maxBlock = juce::jmax (1, maxBlockSize);
    numCh = juce::jlimit (1, 2, numChannels);
    maxLatency = juce::jmax (0, maxLatencySamples);

    crossover.prepare (sr, maxBlock, numCh);
    input.setSize (numCh, maxBlock, false, true, true);
    ramps.setSize (3, maxBlock, false, true, true);
    for (auto& b : bandBuffers) b.setSize (numCh, maxBlock, false, true, true);
    for (auto& b : dryBuffers) b.setSize (numCh, maxBlock, false, true, true);
    for (int b = 0; b < kMaxBands; ++b)
    {
        dryDelay[(size_t) b].prepare (numCh, maxLatency);
        alignDelay[(size_t) b].prepare (numCh, maxLatency);
    }
    tapIn.prepare (maxLatency, maxBlock);
    tapOut.prepare (maxLatency, maxBlock);

    inGain.prepare (sr, 20.0);
    outGain.prepare (sr, 20.0);
    for (int b = 0; b < kMaxBands; ++b)
    {
        level[(size_t) b].prepare (sr, 20.0);
        wetMix[(size_t) b].prepare (sr, 20.0);
        audible[(size_t) b].prepare (sr, 8.0);
    }

    applySettings();
    reset();
}

void Engine::reset() noexcept
{
    crossover.reset();
    for (auto& d : dryDelay) d.reset();
    for (auto& d : alignDelay) d.reset();
    tapIn.clear();
    tapOut.clear();

    inGain.setCurrentAndTarget (st::dsp::dbToGain (settings.inputGainDb));
    outGain.setCurrentAndTarget (st::dsp::dbToGain (settings.outputGainDb));
    for (int b = 0; b < kMaxBands; ++b)
    {
        const auto& s = settings.bands[(size_t) b];
        level[(size_t) b].setCurrentAndTarget (st::dsp::dbToGain (s.levelDb));
        wetMix[(size_t) b].setCurrentAndTarget (s.mix * settings.mix);
        audible[(size_t) b].setCurrentAndTarget (s.audible ? 1.0f : 0.0f);
        bandPeak[(size_t) b].store (0.0f);
    }
}

void Engine::setSettings (const EngineSettings& s) noexcept
{
    if (s == settings) return;   // called for every block: nothing below needs doing while nothing moves
    settings = s;
    applySettings();
}

void Engine::applySettings() noexcept
{
    const auto& s = settings;
    crossover.setNumBands (kMaxBands);
    crossover.setSlope (s.slope);
    for (int i = 0; i < kMaxCrossovers; ++i)
        crossover.setCrossoverFrequency (i, s.crossovers[(size_t) i]);

    inGain.setTarget (st::dsp::dbToGain (s.inputGainDb));
    outGain.setTarget (st::dsp::dbToGain (s.outputGainDb));
    for (int b = 0; b < kMaxBands; ++b)
    {
        const auto& band = s.bands[(size_t) b];
        level[(size_t) b].setTarget (st::dsp::dbToGain (band.levelDb));
        wetMix[(size_t) b].setTarget (band.mix * s.mix);
        audible[(size_t) b].setTarget (band.audible ? 1.0f : 0.0f);
    }
}

//==============================================================================
void Engine::Tap::prepare (int maxDelay, int maxBlockSize)
{
    line.assign ((size_t) (maxDelay + maxBlockSize), 0.0f);
    out.assign ((size_t) maxBlockSize, 0.0f);
    pending = 0;
}

void Engine::Tap::clear() noexcept
{
    std::fill_n (line.begin(), pending, 0.0f);
    pending = 0;
}

float* Engine::Tap::at (int delay, int n) noexcept
{
    jassert (delay >= 0 && delay + n <= (int) line.size());
    pending = juce::jmax (pending, delay + n);
    return line.data() + delay;
}

void Engine::Tap::finish (int n) noexcept
{
    std::copy_n (line.begin(), n, out.begin());
    const int rest = juce::jmax (0, pending - n);
    std::copy_n (line.begin() + n, rest, line.begin());
    std::fill (line.begin() + rest, line.begin() + pending, 0.0f);
    pending = rest;
}

void Engine::addToTaps (int band, const juce::AudioBuffer<float>& dry, const juce::AudioBuffer<float>& wet, int channels, int delay, int n) noexcept
{
    const int right = channels > 1 ? 1 : 0;   // mono: the same channel twice
    const float* dl = dry.getReadPointer (0);
    const float* dr = dry.getReadPointer (right);
    const float* wl = wet.getReadPointer (0);
    const float* wr = wet.getReadPointer (right);
    auto* in = tapIn.at (delay, n);
    auto* out = tapOut.at (delay, n);
    auto mx = wetMix[(size_t) band];   // a copy: the real one moves on in process()

    for (int i = 0; i < n; ++i)
    {
        const float d = 0.5f * (dl[i] + dr[i]);
        const float w = 0.5f * (wl[i] + wr[i]);
        in[i] += d;
        out[i] += d + mx.getNext() * (w - d);   // exactly d where the chain changed nothing
    }
}

//==============================================================================
void Engine::applyGain (st::dsp::LinearSmoother& gain, juce::AudioBuffer<float>& buffer, int channels, int n) noexcept
{
    const bool moves = gain.isSmoothing();
    const float now = gain.getCurrent();
    const float* ramp = ramps.getReadPointer (0);
    if (moves) gain.fillRamp (ramps.getWritePointer (0), n);
    for (int c = 0; c < channels; ++c)
    {
        auto* x = buffer.getWritePointer (c);
        if (moves) for (int i = 0; i < n; ++i) x[i] *= ramp[i];
        else       for (int i = 0; i < n; ++i) x[i] *= now;
    }
}

void Engine::process (juce::AudioBuffer<float>& io, int n, BandProcessor* chains, bool tapChains) noexcept
{
    jassert (n <= maxBlock);
    n = juce::jmin (n, maxBlock);
    const int ch = juce::jmin (numCh, io.getNumChannels());
    if (n <= 0 || ch <= 0) return;

    // ---- input gain into a private buffer (the crossover input must not alias its outputs); copy and gain in one pass
    if (inGain.isSmoothing())
    {
        for (int c = 0; c < ch; ++c)
            input.copyFrom (c, 0, io, c, 0, n);
        for (int c = ch; c < numCh; ++c)
            input.clear (c, 0, n);
        applyGain (inGain, input, numCh, n);
    }
    else
    {
        const float g = inGain.getCurrent();
        for (int c = 0; c < ch; ++c)
        {
            const float* src = io.getReadPointer (c);
            float* dst = input.getWritePointer (c);
            if (juce::exactlyEqual (g, 1.0f)) std::copy_n (src, n, dst);   // x * 1 is x
            else for (int i = 0; i < n; ++i) dst[i] = src[i] * g;
        }
        for (int c = ch; c < numCh; ++c)
            input.clear (c, 0, n);
    }

    juce::AudioBuffer<float> inView (input.getArrayOfWritePointers(), numCh, n);
    crossover.process (inView, bandBuffers.data(), n);

    // ---- every band arrives as late as the slowest chain
    std::array<int, kMaxBands> chainLatency {};
    int total = 0;
    for (int b = 0; b < kMaxBands; ++b)
    {
        const int l = chains != nullptr ? juce::jlimit (0, maxLatency, chains->getBandLatency (b)) : 0;
        total = juce::jmax (total, l);
        chainLatency[(size_t) b] = settings.bands[(size_t) b].bypass ? 0 : l;
    }
    latency = total;

    if (tapChains && ! tapped)   // whatever was under way when the taps were switched off
    {
        tapIn.clear();
        tapOut.clear();
    }
    tapped = tapChains;

    for (int b = 0; b < kMaxBands; ++b)
    {
        const auto bi = (size_t) b;
        juce::AudioBuffer<float> wet (bandBuffers[bi].getArrayOfWritePointers(), numCh, n);
        const bool bypass = settings.bands[bi].bypass;

        // A band whose chain is empty (and so has no latency) or is bypassed: dry and wet are the band itself, so no copies.
        const bool asItIs = chainLatency[bi] == 0 && (bypass || (chains != nullptr && chains->isBandEmpty (b)));
        juce::AudioBuffer<float> dry (asItIs ? bandBuffers[bi].getArrayOfWritePointers() : dryBuffers[bi].getArrayOfWritePointers(), numCh, n);
        if (! asItIs)
            for (int c = 0; c < numCh; ++c)
                dry.copyFrom (c, 0, wet, c, 0, n);

        bool processed = bypass;
        if (! bypass && chains != nullptr)
            processed = chains->processBand (b, wet, n);

        // Dry: aligned with the chain's output (a delay of 0 leaves it as it is and only keeps the line's history).
        dryDelay[bi].setDelay (chainLatency[bi]);
        dryDelay[bi].process (dry, n);

        if ((bypass || ! processed) && ! asItIs)
            for (int c = 0; c < numCh; ++c)
                wet.copyFrom (c, 0, dry, c, 0, n);

        if (tapChains)
            addToTaps (b, dry, wet, ch, total - chainLatency[bi], n);

        // out = audible * (dry + mix * (wet * level - dry)); bypass passes the band untouched.
        auto &lv = level[bi], &mx = wetMix[bi], &au = audible[bi];
        const bool moves = lv.isSmoothing() || mx.isSmoothing() || au.isSmoothing();
        const float l = lv.getCurrent(), m = mx.getCurrent(), a = au.getCurrent();
        const float* const ls = ramps.getReadPointer (0);
        const float* const ms = ramps.getReadPointer (1);
        const float* const as = ramps.getReadPointer (2);
        if (moves)
        {
            lv.fillRamp (ramps.getWritePointer (0), n);
            mx.fillRamp (ramps.getWritePointer (1), n);
            au.fillRamp (ramps.getWritePointer (2), n);
        }
        for (int c = 0; c < numCh; ++c)
        {
            auto* w = wet.getWritePointer (c);
            const auto* d = dry.getReadPointer (c);
            if (bypass && moves)  for (int i = 0; i < n; ++i) w[i] = d[i] * as[i];
            else if (bypass)      for (int i = 0; i < n; ++i) w[i] = d[i] * a;
            else if (moves)       for (int i = 0; i < n; ++i) w[i] = (d[i] + ms[i] * (w[i] * ls[i] - d[i])) * as[i];
            else                  for (int i = 0; i < n; ++i) w[i] = (d[i] + m * (w[i] * l - d[i])) * a;
        }

        alignDelay[bi].setDelay (total - chainLatency[bi]);
        alignDelay[bi].process (wet, n);

        float peak = 0.0f;
        for (int c = 0; c < ch; ++c)
        {
            // the first band is copied (0 + x is x), the others added; the peak on the way
            const float* w = wet.getReadPointer (c);
            float* o = io.getWritePointer (c);
            st::dsp::Float4 most = st::dsp::four (0.0f);
            int i = 0;
            if (b == 0)
                for (; i + 4 <= n; i += 4) { const auto v = st::dsp::load4 (w + i); st::dsp::store4 (o + i, v); most = st::dsp::larger (most, st::dsp::magnitude (v)); }
            else
                for (; i + 4 <= n; i += 4) { const auto v = st::dsp::load4 (w + i); st::dsp::store4 (o + i, st::dsp::load4 (o + i) + v); most = st::dsp::larger (most, st::dsp::magnitude (v)); }
            for (; i < n; ++i) { o[i] = b == 0 ? w[i] : o[i] + w[i]; peak = juce::jmax (peak, std::abs (w[i])); }
            for (int k = 0; k < 4; ++k) peak = juce::jmax (peak, st::dsp::lane (most, k));
        }
        bandPeak[bi].store (juce::jmax (peak, bandPeak[bi].load (std::memory_order_relaxed) * 0.9f), std::memory_order_relaxed);
    }

    if (tapChains)
    {
        tapIn.finish (n);
        tapOut.finish (n);
    }

    if (outGain.isSmoothing() || ! juce::exactlyEqual (outGain.getCurrent(), 1.0f))   // x * 1 is x
        applyGain (outGain, io, ch, n);
}

} // namespace stsplit
