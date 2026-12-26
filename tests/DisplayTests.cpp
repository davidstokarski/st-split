// The display's pictures: the analyser against the plain way of drawing it, and what is kept from one frame to the next
// against the same drawn anew.
#include "PluginEditor.h"
#include "PlainRaster.h"
#include "ui/PluginBrowser.h"
#include <st_shell/testing/st_test_app.h>
#include <st_shell/testing/st_gestures.h>

using namespace stsplit;

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    if (! ok) ++failures;
}

struct Difference { int most = 0, count = 0; juce::Point<int> where; };

/** The largest difference of a channel, and how many values are further apart than `allowed`. */
Difference compare (const juce::Image& x, const juce::Image& y, int allowed)
{
    const juce::Image::BitmapData a (x, juce::Image::BitmapData::readOnly), b (y, juce::Image::BitmapData::readOnly);
    Difference d;
    for (int row = 0; row < a.height; ++row)
        for (int col = 0; col < a.width; ++col)
            for (int c = 0; c < a.pixelStride; ++c)
            {
                const int diff = std::abs ((int) a.getPixelPointer (col, row)[c] - (int) b.getPixelPointer (col, row)[c]);
                if (diff > allowed) ++d.count;
                if (diff > d.most) { d.most = diff; d.where = { col, row }; }
            }
    return d;
}

juce::String describe (const Difference& d)
{
    return " (" + juce::String (d.count) + " values differ, at most by " + juce::String (d.most) + " at " + d.where.toString() + ")";
}

/** Levels like those of an analyser: soft hills with peaks, `loudest` at most. */
std::vector<float> levels (juce::Random& rng, float loudest, float rough)
{
    std::vector<float> db ((size_t) ChangesAnalyzer::numPoints);
    float hill[4], at[4];
    for (int k = 0; k < 4; ++k) { hill[k] = rng.nextFloat(); at[k] = rng.nextFloat() * 6.0f; }
    for (size_t i = 0; i < db.size(); ++i)
    {
        const float x = (float) i / (float) db.size();
        float v = 0.0f;
        for (int k = 0; k < 4; ++k) v += hill[k] * std::sin (at[k] + (float) (k + 1) * 3.0f * x);
        db[i] = juce::jlimit (ChangesAnalyzer::floorDb, 6.0f, loudest - 22.0f + 11.0f * v - rough * std::pow (rng.nextFloat(), 3.0f));
    }
    for (size_t i = 1; i + 1 < db.size(); ++i) db[i] = 0.25f * db[i - 1] + 0.5f * db[i] + 0.25f * db[i + 1];
    return db;
}

void rasterTests()
{
    std::cout << "Analyser picture\n";
    const juce::Rectangle<float> area (0.0f, 48.0f, 1040.0f, 578.0f);
    const juce::Colour hues[] = { juce::Colour (0xfff0e6d2), juce::Colour (0xffb28cff), juce::Colour (0xff70d0e0), juce::Colour (0xffe08070), juce::Colour (0xff90d070), juce::Colour (0xffd0a0c0) };
    juce::Random rng (77);
    for (const float scale : { 1.0f, 1.5f, 2.0f })
    {
        SpectrumRaster quick;
        plain::SpectrumRaster slow;
        quick.setGeometry (area, 20.0f, 20000.0f, -84.0f);
        slow.setGeometry (area, 20.0f, 20000.0f, -84.0f);
        Difference worst;
        int emptyAbove = 0;
        for (int round = 0; round < 24; ++round)
        {
            // loud and quiet by turns, silence, a flat top at 0 dB; the comparison, one line, two lines
            const float loudest = round % 8 == 7 ? -140.0f : round % 8 == 3 ? 40.0f : -50.0f * rng.nextFloat();
            const auto in = levels (rng, loudest, 30.0f * rng.nextFloat());
            auto out = levels (rng, loudest, 20.0f);
            for (size_t i = 0; i < out.size(); ++i) out[i] = round % 3 == 0 ? out[i] : juce::jmax (ChangesAnalyzer::floorDb, in[i] + 9.0f * std::sin (0.03f * (float) i + (float) round));
            if (round % 6 == 2) out = in;

            SpectrumRaster::Look look;
            look.body = juce::Colour (0xff8a8a92);
            look.line = juce::Colour (0xffc8c8d0);
            look.numBands = 2 + round % 5;
            for (int b = 0; b < look.numBands; ++b)
            {
                look.bands[(size_t) b] = hues[b];
                look.strength[(size_t) b] = 0.3f + 0.7f * rng.nextFloat();
                if (b > 0) look.splits[(size_t) b - 1] = area.getWidth() * ((float) b + 0.4f * rng.nextFloat()) / (float) look.numBands;
            }

            const bool compares = round % 4 != 1, ghost = ! compares && round % 8 == 5;
            auto draw = [&] (auto&& paint)
            {
                juce::Image img (juce::Image::ARGB, juce::roundToInt (area.getWidth() * scale), juce::roundToInt (area.getBottom() * scale), true);
                juce::Graphics g (img);
                g.addTransform (juce::AffineTransform::scale (scale));
                paint (g);
                return img;
            };
            const float top = quick.update (look, { &in, compares ? &out : nullptr, ghost ? &out : nullptr });
            const auto a = draw ([&] (juce::Graphics& g) { quick.draw (g, look, { &in, compares ? &out : nullptr, ghost ? &out : nullptr }); });
            slow.markDirty();
            const auto b = draw ([&] (juce::Graphics& g) { slow.draw (g, look, in, compares ? &out : nullptr, ghost ? &out : nullptr); });
            const auto d = compare (a, b, 3);   // several faint lines over each other, each of them rounded
            worst.count += d.count;
            if (d.most > worst.most) { worst.most = d.most; worst.where = d.where; }

            // only what is below `top` is repainted (nothing is known about it before the first picture)
            if (round > 0)
                for (int y = 0; y < (int) (top * scale); ++y)
                    for (int x = 0; x < b.getWidth(); ++x) emptyAbove += b.getPixelAt (x, y).getAlpha() > 1 ? 1 : 0;
        }
        check (worst.count == 0, "looks like the plain one at " + juce::String (scale, 1) + "x" + describe (worst));
        check (emptyAbove == 0, "... and nothing is drawn above where it says it begins (" + juce::String (emptyAbove) + " pixels)");
    }
}

void keptPictureTests()
{
    std::cout << "Kept pictures of the display\n";
    StSplitProcessor p;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> owner (p.createEditor());
    owner->setSize (StSplitEditor::designWidth, StSplitEditor::designHeight);
    owner->setVisible (true);
    auto& e = *dynamic_cast<StSplitEditor*> (owner.get());
    auto& d = e.getDisplay();

    auto picture = [&d]
    {
        juce::Image img (juce::Image::ARGB, d.getWidth() * 2, d.getHeight() * 2, true);
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (2.0f));
        d.paint (g);
        return img;
    };
    juce::Random rng (5);
    juce::AudioBuffer<float> noise (2, 400);
    juce::MidiBuffer midi;
    auto play = [&]
    {
        for (int k = 0; k < 4; ++k)
        {
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < noise.getNumSamples(); ++i) noise.setSample (c, i, 0.3f * (rng.nextFloat() - 0.5f));
            p.processBlock (noise, midi);
        }
    };
    auto same = [&] (const juce::String& after)
    {
        // as in a window: a picture every few frames while things move, then they stand still and only the music goes on
        for (int i = 0; i < 90; ++i)
        {
            play();
            d.frame (1.0 / 30.0);
            if (i % 9 == 0 || i > 86) picture();
        }
        const auto kept = picture();
        d.resized();   // drops everything that was kept
        const auto anew = picture();
        const auto diff = compare (kept, anew, 10);
        check (diff.count == 0, "up to date after " + after + describe (diff));
    };
    auto set = [&p] (const juce::String& id, float plain) { auto& prm = p.param (id); prm.setValueNotifyingHost (prm.convertTo0to1 (plain)); };
    auto point = [&d] (float x, float y) { d.mouseMove (st::testing::mouseEvent (d, { x, y })); };

    same ("opening");
    e.selectBand (1);                                               same ("selecting a band");
    set (ids::band (0, "level"), -7.0f);                            same ("a level");
    set (ids::crossover (0), 900.0f);                               same ("moving a split");
    set (ids::slope, 2.0f);                                         same ("another slope");
    set (ids::band (0, "solo"), 1.0f);                              same ("solo");
    set (ids::band (0, "solo"), 0.0f);                              same ("solo off");
    set (ids::band (1, "mute"), 1.0f);                              same ("mute");
    set (ids::band (1, "mute"), 0.0f);
    set (ids::band (1, "bypass"), 1.0f);                            same ("bypassing a band");
    set (ids::band (1, "bypass"), 0.0f);                            same ("... no more");
    point (300.0f, 380.0f);                                         same ("pointing at a band");
    point (640.0f, SplitDisplay::headerY + 34.0f);                  same ("pointing where a split could go");
    point (760.0f, SplitDisplay::headerY + 34.0f);                  same ("... and further along");
    d.mouseExit (st::testing::mouseEvent (d, {}));                  same ("the pointer gone");
    p.addSplit (4000.0f);                                           same ("adding a split");
    set (ids::crossover (1), 3000.0f);                              same ("moving the new one");
    p.removeSplit (1, 1);                                           same ("removing it");
    using Mode = SplitDisplay::AnalyzerMode;
    const auto usual = d.getAnalyzerMode();
    for (auto [mode, name] : { std::pair { Mode::post, "Post" }, { Mode::preAndPost, "Pre + Post" }, { Mode::off, "no analyser" }, { Mode::changes, "Changes" } })
    {
        p.uiState.setProperty ("analyzer", (int) mode, nullptr);
        d.setAnalyzerMode (mode);                                   same (name);
    }
    p.uiState.setProperty ("analyzer", (int) usual, nullptr);
    p.presets.loadPreset (0);                                       same ("a preset");
    owner->setSize (StSplitEditor::designWidth * 3 / 4, StSplitEditor::designHeight * 3 / 4);
                                                                    same ("a smaller window");

    // the glass of the plug-in browser: blurred anew when the scene moved, and only then
    const int still = d.getSceneVersion();
    d.frame (1.0 / 60.0);
    for (int i = 0; i < 200; ++i) d.frame (1.0 / 30.0);   // nothing plays: the analyser falls
    const int fallen = d.getSceneVersion();
    for (int i = 0; i < 50; ++i) d.frame (1.0 / 30.0);
    check (fallen != still && d.getSceneVersion() == fallen, "the scene comes to rest in silence");
    set (ids::band (0, "mute"), 1.0f);
    d.frame (1.0 / 60.0);
    check (d.getSceneVersion() != fallen, "... and wakes when a band is muted");
}

/** The rows of a rack are pictures too: one that has been there all along against one made just now. */
void rackTests (const juce::PluginDescription& effect)
{
    std::cout << "Kept rows of the racks\n";
    StSplitProcessor p;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    auto& chains = p.getChains();
    InsertStack rack (p, 1);
    juce::StringArray open;
    auto draw = [] (InsertStack& s)
    {
        s.setBounds (0, 0, 230, s.getGlassHeight());
        juce::Image img;
        for (int i = 0; i < 3; ++i) img = s.createComponentSnapshot (s.getLocalBounds(), true, 2.0f);   // from the second on it is kept
        return img;
    };
    auto same = [&] (const juce::String& after)
    {
        st::pumpMessages (0.02);
        for (int i = 0; i < 90; ++i) { rack.tick (1.0 / 60.0); if (i % 9 == 0) draw (rack); }
        InsertStack anew (p, 1);
        anew.setOpenEditors (open);
        anew.tick (0.001);
        const auto a = draw (rack), b = draw (anew);
        const bool sameSize = a.getBounds() == b.getBounds();
        const auto d = sameSize ? compare (a, b, 10) : Difference {};
        check (sameSize && d.count == 0, "up to date after " + after + describe (d));
    };
    same ("opening");
    const auto first = chains.addPlugin (1, 0, effect);     same ("adding a plug-in");
    const auto second = chains.addPlugin (1, 1, effect);    same ("another");
    chains.setSlotBypassed (first, true);                   same ("bypassing one");
    chains.moveSlot (first, 1, 2);                          same ("moving it down");
    open.add (second); rack.setOpenEditors (open);          same ("opening its window");
    p.addSplit (6000.0f);                                   same ("a split: the band has another colour");
    chains.removeSlot (first);                              same ("removing it");
}
}

int runDisplayTests (const juce::PluginDescription& effect)
{
    failures = 0;
    rasterTests();
    keptPictureTests();
    rackTests (effect);
    std::cout << (failures == 0 ? juce::String ("display: all passed") : juce::String (failures) + " FAILURES in the display tests") << "\n";
    return failures;
}
