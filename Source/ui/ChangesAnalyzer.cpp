#include "ChangesAnalyzer.h"

namespace stsplit
{

namespace
{
    constexpr float riseShare = 0.55f;        // of the way up per 1/60 s
    constexpr float fallDbPerSecond = 34.0f;
    constexpr float differenceSpeed = 14.0f;
    constexpr int smoothingPasses = 3;
    constexpr uint32_t minNewSamples = 128;
}

ChangesAnalyzer::ChangesAnalyzer (st::AnalyzerSource& b, st::AnalyzerSource& a) : before (b), after (a)
{
    window.resize ((size_t) fftSize);
    juce::dsp::WindowingFunction<float>::fillWindowingTables (window.data(), (size_t) fftSize, juce::dsp::WindowingFunction<float>::blackmanHarris, false);
    work.assign ((size_t) fftSize * 2, 0.0f);
    power.assign ((size_t) fftSize / 2 + 1, 0.0f);
    for (auto* v : { &input, &output, &outLevel, &targetIn, &targetOut }) v->assign ((size_t) numPoints, floorDb);
    difference.assign ((size_t) numPoints, 0.0f);
}

void ChangesAnalyzer::clear()
{
    for (auto* v : { &input, &output, &outLevel }) std::fill (v->begin(), v->end(), floorDb);
    std::fill (difference.begin(), difference.end(), 0.0f);
    primed = false;
}

void ChangesAnalyzer::map (double sampleRate)
{
    mappedRate = sampleRate;
    const float binHz = (float) sampleRate / (float) fftSize, step = std::pow (maxHz / minHz, 1.0f / (float) (numPoints - 1));
    const int top = fftSize / 2;
    for (int i = 0; i < numPoints; ++i)
    {
        auto& s = spans[(size_t) i];
        const float hz = minHz * std::pow (step, (float) i), lo = hz / std::sqrt (step) / binHz, hi = hz * std::sqrt (step) / binHz;
        s.valid = hz < 0.5f * (float) sampleRate;
        s.tilt = 4.5f * std::log2 (hz / 1000.0f);
        if (hi - lo < 1.0f)
        {
            const float at = juce::jlimit (0.0f, (float) top - 1.0f, hz / binHz);
            s.first = (int) at;
            s.last = s.first + 1;
            s.blend = at - (float) s.first;
        }
        else
        {
            s.first = juce::jlimit (0, top, (int) std::ceil (lo));
            s.last = juce::jlimit (s.first, top, (int) std::floor (hi));
            s.blend = -1.0f;
        }
    }
}

void ChangesAnalyzer::measure (const st::AnalyzerSource& source, uint32_t end, std::vector<float>& target)
{
    source.readFrom (end - (uint32_t) fftSize, work.data(), fftSize);
    juce::FloatVectorOperations::multiply (work.data(), window.data(), fftSize);
    std::fill (work.begin() + fftSize, work.end(), 0.0f);
    fft.performRealOnlyForwardTransform (work.data(), true);

    const float norm = juce::square (2.0f / ((float) fftSize * 0.35875f));   // coherent gain of the window
    for (size_t b = 0; b < power.size(); ++b)
        power[b] = norm * (juce::square (work[2 * b]) + juce::square (work[2 * b + 1])) + 1.0e-12f;

    for (int i = 0; i < numPoints; ++i)
    {
        const auto& s = spans[(size_t) i];
        if (! s.valid) { target[(size_t) i] = floorDb; continue; }
        float db;
        if (s.blend >= 0.0f)
        {
            // several points per bin: a smooth curve through the bins instead of straight pieces
            auto bin = [&] (int b) { return 10.0f * std::log10 (power[(size_t) juce::jlimit (0, fftSize / 2, b)]); };
            const float d0 = bin (s.first - 1), d1 = bin (s.first), d2 = bin (s.last), d3 = bin (s.last + 1), t = s.blend;
            db = d1 + 0.5f * t * (d2 - d0 + t * (2.0f * d0 - 5.0f * d1 + 4.0f * d2 - d3 + t * (3.0f * (d1 - d2) + d3 - d0)));
        }
        else
        {
            float sum = 0.0f;
            for (int b = s.first; b <= s.last; ++b) sum += power[(size_t) b];
            db = 10.0f * std::log10 (sum / (float) (s.last - s.first + 1));
        }
        target[(size_t) i] = db + s.tilt;
    }

    for (int pass = 0; pass < smoothingPasses; ++pass)
    {
        float previous = target[0];
        for (size_t i = 1; i + 1 < (size_t) numPoints; ++i)
        {
            const float current = target[i];
            target[i] = 0.25f * previous + 0.5f * current + 0.25f * target[i + 1];
            previous = current;
        }
    }
    // below the floor there is nothing to compare
    for (auto& db : target) db = juce::jmax (floorDb, db);
}

bool ChangesAnalyzer::update (double dt)
{
    const double rate = before.getSampleRate();
    if (rate <= 0.0) return false;
    if (std::abs (rate - mappedRate) > 0.5) map (rate);

    // The end of what both taps hold already (a block may be arriving right now: in first, then out).
    const uint32_t in = before.getHistoryPosition(), out = after.getHistoryPosition();
    const uint32_t end = (int32_t) (in - out) < 0 ? in : out;
    const uint32_t fresh = primed ? end - lastPosition : (uint32_t) fftSize;
    const bool arrived = primed && fresh > 0;

    pending += dt;
    idle = arrived ? 0.0 : idle + dt;
    if (! primed) { primed = true; lastPosition = end; idle = 1.0; }

    if (fresh < minNewSamples && idle < 0.12) return false;   // more is coming: hold, don't flicker

    if (idle < 0.12)
    {
        lastPosition = end;
        measure (before, end, targetIn);
        measure (after, end, targetOut);
    }
    else   // the transport stopped: let it fall
    {
        std::fill (targetIn.begin(), targetIn.end(), floorDb);
        std::fill (targetOut.begin(), targetOut.end(), floorDb);
    }

    const float since = (float) juce::jmin (0.25, pending);
    pending = 0.0;
    const float fall = fallDbPerSecond * since, rise = 1.0f - std::pow (1.0f - riseShare, juce::jmax (0.25f, since * 60.0f));
    const float follow = 1.0f - std::exp (-differenceSpeed * since);

    float moved = 0.0f;
    for (size_t i = 0; i < (size_t) numPoints; ++i)
    {
        auto ballistics = [&] (float& level, float target)
        {
            const float was = level;
            level = target > level ? level + (target - level) * rise : juce::jmax (target, level - fall);
            moved = juce::jmax (moved, std::abs (level - was));
        };
        ballistics (input[i], targetIn[i]);
        ballistics (outLevel[i], targetOut[i]);
        const float d = outLevel[i] - input[i];
        const float step = (d - difference[i]) * follow;
        difference[i] = std::abs (d - difference[i]) < 1.0e-3f ? d : difference[i] + step;
        moved = juce::jmax (moved, std::abs (step));
        output[i] = juce::jmax (floorDb, input[i] + difference[i]);
    }
    return moved > 1.0e-3f;
}

} // namespace stsplit
