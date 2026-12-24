// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// Pitch correction (Milestone 18), checked on made-up voices whose pitch is exactly known.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <juce_dsp/juce_dsp.h>

#include "TestVoice.h"
#include "dsp/PitchCorrection.h"
#include "dsp/PitchTracker.h"
#include "dsp/Effect.h"
#include "model/Scales.h"

using namespace aether;
using namespace aether::dsp;
using Catch::Approx;
namespace pc = aether::dsp::pitchcorrection;

namespace
{
    constexpr double rate = 48000.0;
    using Settings = std::initializer_list<std::pair<int, float>>;

    EffectParameterValues settings (Settings changed = {})
    {
        EffectParameterValues v {};
        const auto list = pc::parameters();
        for (size_t i = 0; i < list.size(); ++i)
            v[i] = list[i].defaultValue;
        for (const auto& [index, value] : changed)
            v[(size_t) index] = value;
        return v;
    }

    /** What comes out, lined up with what went in. */
    struct Result
    {
        std::vector<float> left, right;
    };

    Result correct (const std::vector<float>& left, const std::vector<float>& right, const EffectParameterValues& v,
                    EffectContext context = {}, int block = 512, double sampleRate = rate, Effect* use = nullptr)
    {
        auto effect = createEffect (pc::typeId);
        auto& e = use != nullptr ? *use : *effect;
        context.sampleRate = sampleRate;
        e.prepare (sampleRate, 512);
        const auto latency = (size_t) e.getLatencySamples();
        auto l = left, r = right;
        l.resize (l.size() + latency, 0.0f);
        r.resize (r.size() + latency, 0.0f);

        for (size_t done = 0; done < l.size(); done += (size_t) block)
            e.process (l.data() + done, r.data() + done, (int) std::min ((size_t) block, l.size() - done), v, context);

        return { { l.begin() + (std::ptrdiff_t) latency, l.end() }, { r.begin() + (std::ptrdiff_t) latency, r.end() } };
    }

    std::vector<float> correct (const std::vector<float>& voice, Settings changed, EffectContext context = {}, double sampleRate = rate)
    {
        return correct (voice, voice, settings (changed), context, 512, sampleRate).left;
    }

    size_t at (double seconds, double sampleRate = rate)   { return (size_t) (seconds * sampleRate); }

    double rms (const std::vector<float>& x, double from, double to)
    {
        auto sum = 0.0;
        for (auto i = at (from); i < at (to); ++i)
            sum += (double) x[i] * x[i];
        return std::sqrt (sum / (double) (at (to) - at (from)));
    }

    /** The energy between two frequencies. */
    double band (const std::vector<float>& x, double from, double lowHz, double highHz)
    {
        constexpr int order = 13, size = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> data (size * 2, 0.0f);
        for (int i = 0; i < size; ++i)
            data[(size_t) i] = x[at (from) + (size_t) i] * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / size));
        fft.performFrequencyOnlyForwardTransform (data.data());

        auto sum = 0.0;
        for (int k = (int) (lowHz * size / rate); k < (int) (highHz * size / rate); ++k)
            sum += (double) data[(size_t) k] * data[(size_t) k];
        return sum;
    }

    std::uint16_t bits (std::initializer_list<int> notes)
    {
        auto b = 0;
        for (const auto n : notes) b |= 1 << n;
        return (std::uint16_t) b;
    }
}

//==============================================================================
TEST_CASE ("The pitch tracker hears the pitch of low and high voices", "[pitch]")
{
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        for (const auto note : { 38.0, 45.3, 52.0, 57.7, 64.0, 70.2, 76.0, 81.0 })
        {
            INFO ("note " << note << " at " << sampleRate << " Hz");
            const auto voice = test::sing (0.6, sampleRate, [&] (double) { return note; });
            PitchTracker tracker;
            tracker.prepare (sampleRate);
            tracker.push (voice.data(), (int) voice.size());

            const auto period = sampleRate / (440.0 * std::pow (2.0, (note - 69.0) / 12.0));
            for (auto t = 0.1; t < 0.5; t += 0.05)
            {
                const auto reading = tracker.at (t * sampleRate, (std::int64_t) voice.size());
                REQUIRE (reading.isPitched());
                CHECK (reading.period == Approx (period).epsilon (0.004));
                CHECK (std::abs ((double) reading.sample - t * sampleRate) < 0.012 * sampleRate);
            }
        }
    }
}

TEST_CASE ("The pitch tracker hears no pitch in noise, silence and between words", "[pitch]")
{
    // Sung, then an "s", silence, and sung again.
    const auto voice = test::sing (1.6, rate, [] (double t) { return t < 0.4 ? 57.0 : t < 0.8 ? -1.0 : t < 1.2 ? 0.0 : 60.0; });
    PitchTracker tracker;
    tracker.prepare (rate);
    int right = 0, wrong = 0;

    for (size_t done = 0; done + 480 <= voice.size(); done += 480)
    {
        tracker.push (voice.data() + done, 480);
        const auto now = (double) (done + 480 - (size_t) tracker.getDelay()) / rate;
        const auto pitched = tracker.at (now * rate, (std::int64_t) done + 480).isPitched();

        if ((now > 0.04 && now < 0.37) || (now > 1.23 && now < 1.5))
            right += pitched ? 1 : 0;
        else if (now > 0.43 && now < 1.17)
            wrong += pitched ? 1 : 0;
    }

    CHECK (right >= 58);     // (of 60)
    CHECK (wrong <= 1);      // (of 74)
}

TEST_CASE ("What the pitch tracker answers doesn't depend on the block size", "[pitch]")
{
    const auto voice = test::sing (0.5, rate, [] (double t) { return 55.0 + 2.0 * std::sin (12.0 * t); });
    PitchTracker one, other;
    one.prepare (rate);
    other.prepare (rate);

    for (size_t done = 0; done < voice.size(); done += 480)
        one.push (voice.data() + done, (int) std::min<size_t> (480, voice.size() - done));

    // Asked in the middle of things, it answers with what was known at that time.
    std::vector<PitchTracker::Reading> early;
    std::int64_t pushed = 0;
    for (size_t done = 0; done < voice.size(); done += 37)
    {
        const auto n = (int) std::min<size_t> (37, voice.size() - done);
        other.push (voice.data() + done, n);
        pushed += n;
        const auto now = (double) (pushed - other.getDelay());
        const auto a = other.at (now, pushed);

        if (now > 0.0 && pushed + 200 * other.getHop() > (std::int64_t) voice.size())
        {
            const auto b = one.at (now, pushed);
            CHECK (a.period == b.period);
            CHECK (a.sample == b.sample);
        }
    }
}

//==============================================================================
TEST_CASE ("Pitch correction picks the notes of the key", "[pitch]")
{
    using namespace pc;
    const auto major = scales::find ("major").notes, minor = scales::find ("minor").notes;

    // The song's key and scale, unless the effect has its own.
    CHECK (allowedNotes (settings(), 0, major) == bits ({ 0, 2, 4, 5, 7, 9, 11 }));
    CHECK (allowedNotes (settings(), 9, minor) == bits ({ 0, 2, 4, 5, 7, 9, 11 }));              // A minor: the same notes
    CHECK (allowedNotes (settings(), 7, major) == bits ({ 7, 9, 11, 0, 2, 4, 6 }));              // G major
    CHECK (allowedNotes (settings ({ { key, 8.0f } }), 0, major) == bits ({ 7, 9, 11, 0, 2, 4, 6 }));
    CHECK (allowedNotes (settings ({ { key, 1.0f }, { scale, 2.0f } }), 5, minor) == bits ({ 0, 2, 4, 5, 7, 9, 11 }));
    CHECK (allowedNotes (settings ({ { scale, 1.0f } }), 5, minor) == 0x0fff);
    CHECK (allowedNotes (settings ({ { scale, 10.0f }, { notes, (float) bits ({ 4, 9 }) } }), 5, minor) == bits ({ 4, 9 }));
    CHECK (allowedNotes (settings ({ { scale, 10.0f }, { notes, 0.0f } }), 5, minor) == 0x0fff);  // (none at all: all of them)
    CHECK (parameters()[(size_t) scale].choices.size() == ownNotesChoice + 1);

    // Every scale in its menu is the piano roll's scale of that name.
    const auto choices = parameters()[(size_t) scale].choices;
    for (int i = 1; i < ownNotesChoice; ++i)
    {
        bool found = false;
        for (const auto& s : scales::allScales)
            if (choices[i] == s.name)
            {
                found = true;
                CHECK (allowedNotes (settings ({ { key, 1.0f }, { scale, (float) i } }), 0, 0x0fff) == s.notes);
            }
        CHECK (found);
    }

    const auto c = bits ({ 0, 2, 4, 5, 7, 9, 11 });
    CHECK (nearestNote (c, 60.3) == 60);
    CHECK (nearestNote (c, 61.1) == 62);
    CHECK (nearestNote (c, 61.0) == 60);       // as near to either: the lower one
    CHECK (nearestNote (c, 71.6) == 72);
    CHECK (nearestNote (c, 0.4) == 0);
    CHECK (nearestNote (bits ({ 9 }), 64.0) == 69);
    CHECK (nearestNote (bits ({ 9 }), 62.0) == 57);
}

TEST_CASE ("Pitch correction moves a voice that's off to the note", "[pitch]")
{
    // Between a low man's voice and a high woman's, flat or sharp by up to 45 cents.
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        for (const auto& [note, off] : { std::pair { 41, 0.35 }, { 50, -0.4 }, { 57, 0.45 }, { 64, -0.3 }, { 72, 0.4 }, { 79, -0.45 } })
        {
            if (sampleRate != rate && note % 2 == 0)
                continue;                                    // (a few are enough at the other rates)

            INFO ("note " << note << " off by " << off << " at " << sampleRate << " Hz");
            const auto voice = test::sing (0.9, sampleRate, [n = note + off] (double) { return n; });
            const auto tuned = correct (voice, { { pc::speed, 100.0f }, { pc::humanize, 0.0f } }, {}, sampleRate);

            for (const auto t : { 0.15, 0.4, 0.7 })
            {
                CHECK (test::noteOf (voice, sampleRate, at (t, sampleRate), note + off) == Approx (note + off).margin (0.02));
                CHECK (test::noteOf (tuned, sampleRate, at (t, sampleRate), note) == Approx (note).margin (0.02));
            }
        }
    }
}

TEST_CASE ("Pitch correction leaves everything alone that doesn't need it, to the last bit", "[pitch]")
{
    // An "s", a hiss and silence: no pitch, so nothing happens to them, however strong it's set.
    const auto hiss = test::sing (0.5, rate, [] (double t) { return t < 0.3 ? -1.0 : 0.0; });
    CHECK (correct (hiss, { { pc::speed, 100.0f } }) == hiss);

    // A voice, with Amount at 0.
    auto voice = test::sing (0.8, rate, [] (double t) { return 60.3 + 0.5 * std::sin (30.0 * t); });
    CHECK (correct (voice, { { pc::amount, 0.0f }, { pc::speed, 100.0f } }) == voice);

    // Mix at 0: only the sound as it came in.
    CHECK (correct (voice, { { pc::mix, 0.0f }, { pc::speed, 100.0f }, { pc::transpose, 7.0f } }) == voice);

    // Between words, consonants come out exactly where and as they were.
    auto words = test::sing (1.2, rate, [] (double t) { return t < 0.4 ? 57.4 : t < 0.6 ? -1.0 : t < 0.8 ? 0.0 : 59.6; });
    const auto tuned = correct (words, { { pc::speed, 100.0f } });
    for (auto i = at (0.43); i < at (0.78); ++i)
        REQUIRE (tuned[i] == words[i]);
}

TEST_CASE ("Pitch correction keeps the vowel and the loudness when it moves a voice far", "[pitch]")
{
    const auto voice = test::sing (0.9, rate, [] (double) { return 57.0; });

    for (const auto semitones : { -12.0f, -5.0f, 7.0f, 12.0f })
    {
        INFO (semitones);
        const auto moved = correct (voice, { { pc::speed, 100.0f }, { pc::transpose, semitones } });
        CHECK (test::noteOf (moved, rate, at (0.5), 57.0 + semitones) == Approx (57.0 + semitones).margin (0.03));

        // The "ah" keeps its strongest resonances, at 730 and 1090 Hz, where they were. (Played
        // faster or slower instead, they'd move with the pitch.)
        const auto resonances = [] (const std::vector<float>& x) { return band (x, 0.4, 600.0, 1250.0) / band (x, 0.4, 100.0, 5000.0); };
        CHECK (resonances (moved) > 0.6 * resonances (voice));
        const auto third = [] (const std::vector<float>& x) { return band (x, 0.4, 2050.0, 2800.0) / band (x, 0.4, 1400.0, 1950.0); };
        CHECK (third (moved) > 0.3 * third (voice));

        const auto louder = 20.0 * std::log10 (rms (moved, 0.2, 0.8) / rms (voice, 0.2, 0.8));
        CHECK (louder > -2.5);
        CHECK (louder < 2.0);
    }

    // The character moves the resonances, not the pitch.
    const auto small = correct (voice, { { pc::amount, 0.0f }, { pc::character, 100.0f } });
    CHECK (test::noteOf (small, rate, at (0.5), 57.0) == Approx (57.0).margin (0.02));
    CHECK (band (small, 0.4, 950.0, 1250.0) > band (small, 0.4, 600.0, 850.0) * 1.5);
    CHECK (band (voice, 0.4, 950.0, 1250.0) < band (voice, 0.4, 600.0, 850.0));
}

TEST_CASE ("Robotic correction steps to the new note at once; gentle correction keeps slides and vibrato", "[pitch]")
{
    // Sung 30 cents flat: C, then a quick slide to D, held with a vibrato of 40 cents.
    const auto sung = [] (double t)
    {
        const auto slide = std::clamp ((t - 0.5) / 0.06, 0.0, 1.0);
        return 59.7 + 2.0 * slide + (t > 0.7 ? 0.4 * std::sin (juce::MathConstants<double>::twoPi * 5.5 * (t - 0.7)) : 0.0);
    };
    const auto voice = test::sing (1.9, rate, sung);
    const auto wobble = [] (const std::vector<float>& x)
    {
        auto low = 1000.0, high = 0.0, sum = 0.0;
        int count = 0;
        for (auto t = 0.95; t < 1.7; t += 0.01, ++count)
        {
            const auto note = test::noteOf (x, rate, at (t), 62.0);
            low = std::min (low, note);
            high = std::max (high, note);
            sum += note;
        }
        return std::pair { high - low, sum / count };
    };

    EffectContext cMajor;
    cMajor.songScale = scales::find ("major").notes;

    const auto robotic = correct (voice, { { pc::speed, 100.0f }, { pc::humanize, 0.0f } }, cMajor);
    CHECK (test::noteOf (robotic, rate, at (0.44), 60.0) == Approx (60.0).margin (0.03));
    CHECK (test::noteOf (robotic, rate, at (0.61), 62.0) == Approx (62.0).margin (0.05));
    CHECK (wobble (robotic).first < 0.08);
    CHECK (wobble (robotic).second == Approx (62.0).margin (0.02));

    const auto natural = correct (voice, {}, cMajor);
    CHECK (test::noteOf (natural, rate, at (0.44), 60.0) == Approx (60.0).margin (0.06));
    CHECK (wobble (natural).first > 0.5);                                  // still a vibrato...
    CHECK (wobble (natural).second == Approx (62.0).margin (0.08));        // ...around the right note
}

TEST_CASE ("At gentle settings a wide vibrato doesn't jump between two notes", "[pitch]")
{
    // E with a vibrato of 70 cents: at its lowest it's nearer to D#.
    const auto voice = test::sing (1.6, rate, [] (double t) { return 63.95 + 0.7 * std::sin (juce::MathConstants<double>::twoPi * 5.5 * t); });
    const auto natural = correct (voice, { { pc::humanize, 0.0f } });
    auto sum = 0.0, most = 0.0;
    int count = 0;

    for (auto t = 0.4; t < 1.4; t += 0.005, ++count)
    {
        const auto before = test::noteOf (voice, rate, at (t), 64.0), after = test::noteOf (natural, rate, at (t), 64.0);
        most = std::max (most, std::abs (after - before));
        sum += after;
    }

    CHECK (most < 0.35);                                  // it moves with the singer
    CHECK (sum / count == Approx (64.0).margin (0.12));
}

TEST_CASE ("Transposing makes a harmony that stays in the key", "[pitch]")
{
    // C D E F G A B C, a little off, in C major.
    constexpr int scale[] { 60, 62, 64, 65, 67, 69, 71, 72 };
    const auto voice = test::sing (3.2, rate, [&] (double t) { return scale[std::min (7, (int) (t / 0.4))] + 0.2 * std::sin (9.0 * t); });
    EffectContext context;
    context.songKey = 0;
    context.songScale = scales::find ("major").notes;

    const auto check = [&] (float transpose, float speed, std::initializer_list<int> expected)
    {
        INFO ("transposed by " << transpose << " at speed " << speed);
        const auto harmony = correct (voice, { { pc::transpose, transpose }, { pc::speed, speed }, { pc::humanize, 0.0f } }, context);
        int i = 0;
        for (const auto note : expected)
        {
            INFO ("note " << i);
            CHECK (test::noteOf (harmony, rate, at (0.4 * i + 0.25), note) == Approx (note).margin (speed == 100.0f ? 0.03 : 0.2));
            ++i;
        }
    };

    check (4.0f, 100.0f, { 64, 65, 67, 69, 71, 72, 74, 76 });     // thirds: E F G A B C D E
    check (4.0f, 60.0f, { 64, 65, 67, 69, 71, 72, 74, 76 });
    check (-8.0f, 100.0f, { 52, 53, 55, 57, 59, 60, 62, 64 });    // sixths below
    check (7.0f, 100.0f, { 67, 69, 71, 72, 74, 76, 77, 79 });     // fifths
}

TEST_CASE ("Tuning moves the notes it corrects to", "[pitch]")
{
    // A song that's 30 cents sharp, sung in tune with it: nothing to do.
    const auto voice = test::sing (0.8, rate, [] (double) { return 62.3; });
    const auto tuned = correct (voice, { { pc::speed, 100.0f }, { pc::humanize, 0.0f }, { pc::tuning, 30.0f } });
    CHECK (test::noteOf (tuned, rate, at (0.5), 62.0) == Approx (62.3).margin (0.02));

    const auto other = test::sing (0.8, rate, [] (double) { return 62.1; });
    const auto flat = correct (other, { { pc::speed, 100.0f }, { pc::humanize, 0.0f }, { pc::tuning, -30.0f } });
    CHECK (test::noteOf (flat, rate, at (0.5), 62.0) == Approx (61.7).margin (0.02));
}

TEST_CASE ("Pitch correction moves both sides alike, and one side alone", "[pitch]")
{
    const auto voice = test::sing (0.8, rate, [] (double) { return 57.4; });
    const std::vector<float> nothing (voice.size(), 0.0f);
    auto quieter = voice, opposite = voice;
    for (auto& x : quieter) x *= 0.5f;
    for (auto& x : opposite) x = -x;
    const auto v = settings ({ { pc::speed, 100.0f }, { pc::humanize, 0.0f } });

    const auto panned = correct (voice, quieter, v);
    for (auto i = at (0.2); i < at (0.6); i += 7)
        REQUIRE (panned.right[i] == Approx (0.5f * panned.left[i]).margin (1.0e-5));

    CHECK (test::noteOf (correct (nothing, voice, v).right, rate, at (0.5), 57.0) == Approx (57.0).margin (0.02));
    CHECK (rms (correct (nothing, voice, v).left, 0.0, 0.8) == 0.0);
    CHECK (test::noteOf (correct (voice, opposite, v).left, rate, at (0.5), 57.0) == Approx (57.0).margin (0.02));
}

TEST_CASE ("What pitch correction does doesn't depend on the block size", "[pitch]")
{
    const auto voice = test::sing (0.9, rate, [] (double t) { return t > 0.4 && t < 0.5 ? 0.0 : 55.0 + 2.0 * std::sin (7.0 * t); });
    const auto v = settings ({ { pc::speed, 80.0f }, { pc::transpose, 5.0f }, { pc::character, 30.0f }, { pc::mix, 70.0f } });
    const auto usual = correct (voice, voice, v, {}, 512);

    for (const auto block : { 1, 33, 256, 480 })
    {
        INFO (block);
        CHECK (correct (voice, voice, v, {}, block).left == usual.left);
    }
}

TEST_CASE ("The pitch correction's window sees what was sung and where it went", "[pitch]")
{
    const auto effect = createEffect (pc::typeId);
    const auto voice = test::sing (1.0, rate, [] (double t) { return t < 0.6 ? 57.4 : 0.0; });
    correct (voice, voice, settings ({ { pc::speed, 100.0f }, { pc::transpose, 12.0f } }), {}, 512, rate, effect.get());

    std::vector<PitchMoment> moments;
    const auto next = effect->getPitchMoments (0, moments);
    CHECK (next == (std::int64_t) moments.size());
    CHECK (std::abs ((int) moments.size() - Effect::pitchMomentsPerSecond) <= 4);
    CHECK (moments[30].sung == Approx (57.4f).margin (0.03f));
    CHECK (moments[30].corrected == Approx (69.0f).margin (0.03f));
    CHECK (moments[80].sung == 0.0f);
    CHECK (moments[80].corrected == 0.0f);

    // Next time only what's new.
    CHECK (effect->getPitchMoments (next, moments) == next);
    CHECK ((std::int64_t) moments.size() == next);

    // Other effects have nothing to show, and no delay.
    const auto reverb = createEffect ("reverb");
    reverb->prepare (rate, 512);
    CHECK (reverb->getPitchMoments (0, moments) == 0);
    CHECK (reverb->getLatencySamples() == 0);
}

TEST_CASE ("Pitch correction's presets leave the key alone", "[pitch]")
{
    const auto list = pc::parameters();
    for (const auto& p : list)
        CHECK (p.keptByPresets == (p.id.toString() == "key" || p.id.toString() == "scale" || p.id.toString() == "notes" || p.id.toString() == "tuning"));

    CHECK (list[(size_t) pc::notes].hidden);

    for (const auto& preset : pc::presets())
    {
        INFO (preset.name);
        REQUIRE (preset.values.size() == list.size());
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].keptByPresets)
                CHECK (preset.values[i] == list[i].defaultValue);
    }
}
