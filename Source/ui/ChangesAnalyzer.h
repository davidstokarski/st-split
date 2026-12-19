#pragma once
#include "../PluginProcessor.h"

namespace stsplit
{

/** Compares the sound going into the plug-in chains with what comes out of them, for the display's "Changes" view.

    The processor's two taps are written by the same audio block, so the analyser reads the same span of samples from
    both: where the plug-ins change nothing the two spectra are identical and the difference is exactly zero. Levels
    get the usual analyser ballistics, the difference a little extra smoothing so it doesn't flicker.

    Same frequency points, tilt (4.5 dB/oct) and dB scale as the other analysers (st::SpectrumAnalyzer). Message thread. */
class ChangesAnalyzer
{
public:
    ChangesAnalyzer (st::AnalyzerSource& before, st::AnalyzerSource& after);

    static constexpr int numPoints = 340;
    static constexpr float minHz = 15.0f, maxHz = 24000.0f, floorDb = -96.0f;

    /** Once per display frame. Returns true if anything changed. */
    bool update (double dt);
    void clear();

    /** Level going into the plug-ins / coming out of them, per point. */
    const std::vector<float>& getInputDb() const noexcept  { return input; }
    const std::vector<float>& getOutputDb() const noexcept { return output; }

private:
    static constexpr int order = 12, fftSize = 1 << order;
    st::AnalyzerSource& before;
    st::AnalyzerSource& after;
    juce::dsp::FFT fft { order };
    std::vector<float> window, work, power;
    std::vector<float> input, output, outLevel, difference, targetIn, targetOut;

    /** Bins of a point: the power average of first..last, or a curve through the neighbouring bins where those are wider. */
    struct Span { int first = 0, last = 0; float blend = -1.0f, tilt = 0.0f; bool valid = false; };
    std::array<Span, (size_t) numPoints> spans;
    double mappedRate = 0.0, pending = 0.0, idle = 0.0;
    uint32_t lastPosition = 0;
    bool primed = false;

    void map (double sampleRate);
    void measure (const st::AnalyzerSource&, uint32_t end, std::vector<float>& target);
};

} // namespace stsplit
