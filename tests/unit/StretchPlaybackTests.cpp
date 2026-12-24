// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// Clips that follow the tempo or are transposed, played by the engine (Milestone 17): they're
// stretched in the background (StretchCache) and played from the stretched copy.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

#include "engine/AudioEngine.h"
#include "engine/StretchCache.h"
#include "engine/TimelineSync.h"
#include "model/ClipEdits.h"
#include "model/EditCommands.h"
#include "model/TimelineEdits.h"
#include "model/Warp.h"

using namespace aether;

namespace
{
    constexpr double rate = 48000.0;
    constexpr Tick q = ticksPerQuarter;

    /** 4 seconds: a short hit on every beat at 120 BPM (every half second), silence between. */
    std::shared_ptr<AudioData> beatHits()
    {
        auto data = std::make_shared<AudioData>();
        data->sampleRate = data->sourceRate = rate;
        data->samples.setSize (2, 192000);
        data->samples.clear();
        juce::Random random (3);

        for (int beat = 0; beat < 8; ++beat)
            for (int i = 0; i < 2400; ++i)
                for (int c = 0; c < 2; ++c)
                    data->samples.setSample (c, beat * 24000 + i, (random.nextFloat() * 2.0f - 1.0f) * 0.8f * std::exp ((float) -i / 400.0f));

        return data;
    }

    std::shared_ptr<AudioData> sine (double hz, int length)
    {
        auto data = std::make_shared<AudioData>();
        data->sampleRate = data->sourceRate = rate;
        data->samples.setSize (2, length);
        for (int i = 0; i < length; ++i)
            for (int c = 0; c < 2; ++c)
                data->samples.setSample (c, i, 0.4f * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate));
        return data;
    }

    std::vector<float> play (std::unique_ptr<TimelineSnapshot> timeline, int total)
    {
        AudioEngine engine;
        engine.prepare (rate, 512);
        engine.setTimeline (std::move (timeline));
        engine.play();

        std::vector<float> out ((size_t) total), l (512), r (512);
        for (int done = 0; done < total; done += 512)
        {
            const auto n = std::min (512, total - done);
            float* outputs[] = { l.data(), r.data() };
            engine.process (nullptr, 0, outputs, 2, n);
            std::copy (l.begin(), l.begin() + n, out.begin() + done);
        }

        return out;
    }

    /** Where each hit starts (as in the stretcher's tests): loud after a quiet stretch. */
    std::vector<double> onsets (const std::vector<float>& x)
    {
        constexpr int window = 96;
        std::vector<float> levels;
        for (size_t i = 0; i + window < x.size(); i += window)
        {
            double sum = 0.0;
            for (size_t j = i; j < i + window; ++j)
                sum += (double) x[j] * x[j];
            levels.push_back ((float) std::sqrt (sum / window));
        }

        std::vector<double> result;
        for (size_t k = 0; k < levels.size(); ++k)
        {
            bool quietBefore = k >= 15;
            for (size_t j = k >= 65 ? k - 65 : 0; j + 15 < k; ++j)
                quietBefore = quietBefore && levels[j] < 0.02f;

            if (levels[k] > 0.05f && (quietBefore || result.empty()))
            {
                float loudest = 0.0f;
                for (size_t j = k; j < std::min (levels.size(), k + 50); ++j)
                    loudest = std::max (loudest, levels[j]);

                auto at = k;
                while (levels[at] < 0.5f * loudest)
                    ++at;

                result.push_back ((double) at * window / rate);
                k = at + 50;
            }
        }

        return result;
    }

    double frequency (const std::vector<float>& x, int from, int to)
    {
        int crossings = 0;
        for (int i = from + 1; i < to; ++i)
            if ((x[(size_t) i - 1] < 0.0f) != (x[(size_t) i] < 0.0f))
                ++crossings;
        return crossings / 2.0 / ((to - from) / rate);
    }

    /** A held chord: any jump in it can be heard (and measured). */
    std::shared_ptr<AudioData> chord (int length)
    {
        auto data = std::make_shared<AudioData>();
        data->sampleRate = data->sourceRate = rate;
        data->samples.setSize (2, length);

        for (int i = 0; i < length; ++i)
        {
            double sum = 0.0, phase = 0.0;
            for (const auto hz : { 110.0, 164.8, 220.0, 277.2, 329.6 })
                sum += 0.08 * std::sin (juce::MathConstants<double>::twoPi * hz * i / rate + (phase += 0.7));

            for (int c = 0; c < 2; ++c)
                data->samples.setSample (c, i, (float) sum);
        }

        return data;
    }

    /** The biggest jump from one sample to the next around `at`, compared with the biggest in the
        half second before: about 1 if nothing happens there, much more if there's a click. */
    double clickAt (const std::vector<float>& x, int at)
    {
        const auto biggest = [&x] (int from, int to)
        {
            double jump = 0.0;
            for (int i = from; i < to; ++i)
                jump = std::max (jump, (double) std::abs (x[(size_t) i] - x[(size_t) i - 1]));
            return jump;
        };

        return biggest (at - 300, at + 300) / biggest (at - 24000, at - 1000);
    }

    struct Fixture
    {
        Fixture()
        {
            track = edit::addTrack (project, TrackKind::audio).getId();
            clipId = edit::addAudioClip (project, track, { "Audio/beats.wav", "beats", rate, 192000 }, 4 * q);   // at bar 2
        }

        std::unique_ptr<TimelineSnapshot> snapshot (bool stretch = true)
        {
            return buildTimelineSnapshot (project, rate, [this] (const juce::String&) { return audio; }, nullptr, {}, {}, {},
                                          stretch ? StretchResolver ([] (const StretchJob& job) { return job.render(); }) : StretchResolver());
        }

        Project project;
        juce::String track, clipId;
        std::shared_ptr<AudioData> audio = beatHits();
    };
}

TEST_CASE ("A clip that follows the tempo plays on the song's beats at another tempo", "[stretch][engine]")
{
    Fixture f;
    REQUIRE (edit::setFollowTempo (f.project, { f.clipId }, true));
    edit::setTempo (f.project, 0, 90.0);   // a beat is now 2/3 s; the clip starts at 4 beats: 2.667 s

    auto timeline = f.snapshot();
    REQUIRE (timeline->tracks.size() == 1);
    REQUIRE (timeline->tracks[0].clips.size() == 1);
    CHECK (timeline->tracks[0].clips[0].duration == Catch::Approx (8.0 * 2.0 / 3.0 * rate).margin (2.0));

    const auto out = play (std::move (timeline), (int) (11.0 * rate));
    const auto hits = onsets (out);
    REQUIRE (hits.size() == 8);

    for (size_t beat = 0; beat < hits.size(); ++beat)
    {
        INFO ("beat " << beat);
        CHECK (hits[beat] == Catch::Approx ((4.0 + (double) beat) * 2.0 / 3.0).margin (0.008));
    }

    // Without the stretched copy (not ready yet), it plays as it is, from the same place.
    const auto plain = onsets (play (f.snapshot (false), (int) (8.0 * rate)));
    REQUIRE (plain.size() == 8);
    CHECK (plain[1] - plain[0] == Catch::Approx (0.5).margin (0.004));
}

TEST_CASE ("A clip at its own tempo isn't stretched at all", "[stretch][engine]")
{
    Fixture f;
    REQUIRE (edit::setFollowTempo (f.project, { f.clipId }, true));

    int asked = 0;
    auto timeline = buildTimelineSnapshot (f.project, rate, [&f] (const juce::String&) { return f.audio; }, nullptr, {}, {}, {},
                                           [&asked] (const StretchJob& job) { ++asked; return job.render(); });
    CHECK (asked == 0);
    REQUIRE (timeline->tracks[0].clips.size() == 1);
    CHECK (timeline->tracks[0].clips[0].audio == f.audio.get());
}

TEST_CASE ("A transposed clip plays higher, at the same speed", "[stretch][engine]")
{
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto clip = edit::addAudioClip (project, track, { "Audio/a440.wav", "a440", rate, 96000 }, 0);
    REQUIRE (edit::setClipTranspose (project, { clip }, 12.0));
    const auto a440 = sine (440.0, 96000);

    auto timeline = buildTimelineSnapshot (project, rate, [&a440] (const juce::String&) { return a440; }, nullptr, {}, {}, {},
                                           [] (const StretchJob& job) { return job.render(); });
    REQUIRE (timeline->tracks[0].clips.size() == 1);
    CHECK (timeline->tracks[0].clips[0].duration == 96000);

    const auto out = play (std::move (timeline), 96000);
    CHECK (frequency (out, 30000, 70000) == Catch::Approx (880.0).margin (8.0));
}

TEST_CASE ("Stretched clips are made in the background, and the newest one wins", "[stretch][cache]")
{
    Fixture f;
    REQUIRE (edit::setFollowTempo (f.project, { f.clipId }, true));
    edit::setTempo (f.project, 0, 100.0);

    StretchCache cache;
    const auto clip = clips::findClip (f.project, f.clipId);
    const auto job = StretchJob::make (clip, timeline::buildTempoMap (f.project), f.audio);

    // Asked the first time: nothing yet, it's being made.
    auto result = cache.get (job);
    CHECK (result.audio == nullptr);
    CHECK (cache.isPreparing (f.clipId));
    cache.waitUntilIdle();

    result = cache.get (job);
    REQUIRE (result.audio != nullptr);
    CHECK (result.isExact());
    CHECK (result.offset == 0);
    CHECK (result.audio->samples.getNumSamples() == (int) job.outputLength + StretchJob::tailLength (rate));
    CHECK_FALSE (cache.isBusy());

    // The same job again (another clip at the same tempo, or after an undo): the same result.
    CHECK (StretchJob::make (clip, timeline::buildTempoMap (f.project), f.audio).key == job.key);

    // Another tempo: meanwhile, the clip's previous result.
    edit::setTempo (f.project, 0, 80.0);
    const auto slower = StretchJob::make (clip, timeline::buildTempoMap (f.project), f.audio);
    CHECK (slower.key != job.key);
    result = cache.get (slower);
    CHECK (result.audio != nullptr);
    CHECK_FALSE (result.isExact());
    REQUIRE (result.earlier != nullptr);
    CHECK (result.earlier->key == job.key);
    cache.waitUntilIdle();
    CHECK (cache.get (slower).isExact());
    CHECK (cache.getNumMade() == 2);

    // Forgetting what isn't used any more.
    cache.keepOnly ({ slower.key });
    CHECK (cache.getNumEntries() == 1);
}

TEST_CASE ("Cutting a stretched clip can't be heard", "[stretch][engine]")
{
    const auto bpm = GENERATE (90.0, 140.0);
    const auto semitones = GENERATE (0.0, 3.0);
    CAPTURE (bpm, semitones);

    const auto held = chord (8 * 48000);   // 16 beats at 120 BPM
    const auto song = [&] (bool cut)
    {
        Project project;
        const auto track = edit::addTrack (project, TrackKind::audio).getId();
        const auto clip = edit::addAudioClip (project, track, { "Audio/chord.wav", "chord", rate, 8 * 48000 }, 0);
        edit::setFollowTempo (project, { clip }, true);
        edit::setClipTranspose (project, { clip }, semitones);
        edit::setTempo (project, 0, bpm);

        if (cut)
        {
            const auto second = edit::splitClip (project, clip, 5 * q);
            REQUIRE (second.isNotEmpty());
            REQUIRE (edit::splitClip (project, second, 9 * q + 12345).isNotEmpty());
        }

        auto timeline = buildTimelineSnapshot (project, rate, [&held] (const juce::String&) { return held; }, nullptr, {}, {}, {},
                                               [] (const StretchJob& job) { return job.render(); });
        CHECK (timeline->tracks[0].clips.size() == (cut ? 3u : 1u));
        return play (std::move (timeline), (int) (15.0 * 60.0 / bpm * rate));
    };

    const auto whole = song (false), cut = song (true);

    // It sounds just the same as before it was cut: as loud, all along (every 20 ms).
    const auto level = [] (const std::vector<float>& x, size_t from)
    {
        double sum = 0.0;
        for (size_t i = from; i < from + 960; ++i)
            sum += (double) x[i] * x[i];
        return std::sqrt (sum / 960.0);
    };

    auto difference = 0.0;
    for (size_t i = 4800; i + 960 < whole.size(); i += 960)
        difference = std::max (difference, std::abs (juce::Decibels::gainToDecibels (level (cut, i) / level (whole, i))));

    CHECK (difference < 1.0);
    CHECK (clickAt (cut, (int) (5.0 * 60.0 / bpm * rate)) < 1.6);
    CHECK (clickAt (cut, (int) ((9.0 + 12345.0 / ticksPerQuarter) * 60.0 / bpm * rate)) < 1.6);
}

TEST_CASE ("A stretched part that carries on into an unstretched one doesn't click", "[stretch][engine]")
{
    // At 90 BPM for two bars, then at the recording's own 120: cut there, the first part is
    // stretched and the second plays as it is.
    const auto held = chord (8 * 48000);
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto clip = edit::addAudioClip (project, track, { "Audio/chord.wav", "chord", rate, 8 * 48000 }, 0);
    edit::setFollowTempo (project, { clip }, true);
    edit::setTempo (project, 0, 90.0);
    edit::addTempoChange (project, 8 * q, 120.0);
    const auto second = edit::splitClip (project, clip, 8 * q);
    REQUIRE (second.isNotEmpty());

    const auto snapshot = [&]
    {
        return buildTimelineSnapshot (project, rate, [&held] (const juce::String&) { return held; }, nullptr, {}, {}, {},
                                      [] (const StretchJob& job) { return job.render(); });
    };

    auto timeline = snapshot();
    REQUIRE (timeline->tracks[0].clips.size() == 2);
    CHECK (timeline->tracks[0].clips[0].audio != held.get());
    CHECK (timeline->tracks[0].clips[1].audio == held.get());

    const auto join = (int) (8.0 * 60.0 / 90.0 * rate);
    CHECK (clickAt (play (std::move (timeline), join + 48000), join) < 1.6);

    // Your own fades there stay as they are.
    REQUIRE (edit::setClipFades (project, second, 4800, 0));
    timeline = snapshot();
    CHECK (timeline->tracks[0].clips[0].start + timeline->tracks[0].clips[0].duration == join);
    CHECK (timeline->tracks[0].clips[1].fadeIn == 4800);
}

TEST_CASE ("Trimming, cutting, moving and copying a stretched clip has nothing to make again", "[stretch][cache]")
{
    Fixture f;
    REQUIRE (edit::setFollowTempo (f.project, { f.clipId }, true));
    edit::setTempo (f.project, 0, 100.0);

    StretchCache cache;
    std::vector<StretchJob> jobs;
    const auto build = [&]
    {
        jobs.clear();
        return buildTimelineSnapshot (f.project, rate, [&f] (const juce::String&) { return f.audio; }, nullptr, {}, {}, {},
                                      [&] (const StretchJob& job) { jobs.push_back (job); return cache.get (job); });
    };

    const auto beat = 60.0 / 100.0;   // seconds
    const auto checkHits = [&] (double first, size_t count)
    {
        const auto hits = onsets (play (build(), (int) (24.0 * beat * rate)));
        REQUIRE (hits.size() == count);
        for (size_t i = 0; i < hits.size(); ++i)
        {
            INFO ("hit " << i);
            CHECK (hits[i] == Catch::Approx ((first + (double) i) * beat).margin (0.008));
        }
    };

    build();
    cache.waitUntilIdle();
    REQUIRE (cache.getNumMade() == 1);
    checkHits (4.0, 8);

    // Trimmed at both ends: it plays the part it needs of what's there.
    REQUIRE (edit::trimClipStart (f.project, f.clipId, 5 * q));
    REQUIRE (edit::trimClipEnd (f.project, f.clipId, 11 * q));
    checkHits (5.0, 6);
    CHECK (cache.get (jobs.back()).isExact());

    // Cut in two and the second half moved a bar later.
    const auto second = edit::splitClip (f.project, f.clipId, 8 * q);
    REQUIRE (second.isNotEmpty());
    checkHits (5.0, 6);
    REQUIRE (jobs.size() == 1);   // two clips, stretched as one
    CHECK (jobs.back().clipIds.size() == 2);

    REQUIRE (edit::setClipPosition (f.project, second, 12 * q, f.track));
    build();
    CHECK (jobs.size() == 2);
    CHECK_FALSE (cache.isBusy());

    // A copy, and undoing it all.
    REQUIRE (edit::duplicateClips (f.project, { f.clipId, second }).size() == 2);
    build();
    CHECK_FALSE (cache.isBusy());
    for (int i = 0; i < 5; ++i)
        f.project.getUndoManager().undo();
    checkHits (4.0, 8);

    cache.waitUntilIdle();
    CHECK (cache.getNumMade() == 1);

    // Another tempo does need it.
    edit::setTempo (f.project, 0, 80.0);
    build();
    CHECK (cache.isBusy());
    cache.waitUntilIdle();
    CHECK (cache.getNumMade() == 2);
}

TEST_CASE ("A cut loop is stretched once, whichever repeat its parts play", "[stretch][cache]")
{
    Project project;   // 120 BPM
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto loop = edit::addAudioClip (project, track, { "Audio/beats.wav", "beats", rate, 192000 }, 0);
    REQUIRE (edit::setClipLooping (project, loop, true));
    REQUIRE (edit::setFollowTempo (project, { loop }, true));
    REQUIRE (edit::trimClipEnd (project, loop, 32 * q));   // 4 times 8 beats
    edit::setTempo (project, 0, 150.0);

    const auto audio = beatHits();
    StretchCache cache;
    const auto build = [&]
    {
        return buildTimelineSnapshot (project, rate, [&audio] (const juce::String&) { return audio; }, nullptr, {}, {}, {},
                                      [&] (const StretchJob& job) { return cache.get (job); });
    };

    build();
    cache.waitUntilIdle();

    // Cut in the middle of the third repeat, and the second part moved on by two beats.
    const auto second = edit::splitClip (project, loop, 19 * q);
    REQUIRE (second.isNotEmpty());
    build();
    CHECK_FALSE (cache.isBusy());
    REQUIRE (edit::setClipPosition (project, second, 21 * q, track));
    const auto hits = onsets (play (build(), (int) (35.0 * 0.4 * rate)));
    CHECK_FALSE (cache.isBusy());
    CHECK (cache.getNumMade() == 1);

    // 19 hits, a gap of two beats, then the other 13.
    REQUIRE (hits.size() == 32);
    for (size_t i = 0; i < hits.size(); ++i)
    {
        INFO ("hit " << i);
        CHECK (hits[i] == Catch::Approx ((double) (i < 19 ? i : i + 2) * 0.4).margin (0.008));
    }
}

TEST_CASE ("Clips that share a stretched copy don't stop each other's", "[stretch][cache]")
{
    Fixture f;
    REQUIRE (edit::setFollowTempo (f.project, { f.clipId }, true));
    const auto copy = edit::duplicateClips (f.project, { f.clipId })[0];
    edit::setTempo (f.project, 0, 100.0);

    StretchCache cache;
    const auto job = [&] (const juce::String& id)
    {
        return StretchJob::make (clips::findClip (f.project, id), timeline::buildTempoMap (f.project), f.audio);
    };

    // Both wait for the same one.
    const auto first = job (f.clipId), second = job (copy);
    REQUIRE (first.key == second.key);
    cache.get (first);
    cache.get (second);
    CHECK (cache.isPreparing (f.clipId));
    CHECK (cache.isPreparing (copy));

    // One of them is changed: it waits for its own, the other still gets the first.
    REQUIRE (edit::setClipTranspose (f.project, { f.clipId }, 2.0));
    cache.get (job (f.clipId));
    cache.waitUntilIdle();
    CHECK (cache.get (second).isExact());
    CHECK (cache.get (job (f.clipId)).isExact());
    CHECK (cache.getNumMade() == 2);
    CHECK_FALSE (cache.isPreparing (copy));
}

TEST_CASE ("Drum hits stay as short as they were when a clip is slowed down", "[stretch][engine]")
{
    // A tick of 15 ms on each beat, over nothing: how long is each one heard?
    const auto length = [] (const std::vector<float>& x, int from, int to)
    {
        double total = 0.0;
        for (int i = from; i < to; ++i)
            total += (double) x[(size_t) i] * x[(size_t) i];

        double sum = 0.0;
        for (int i = from; i < to; ++i)
            if ((sum += (double) x[(size_t) i] * x[(size_t) i]) > 0.9 * total)
                return (double) (i - from) / rate;
        return 0.0;
    };

    Fixture f;
    const auto natural = length (play (f.snapshot(), (int) (4.4 * rate)), (int) (2.5 * rate), (int) (2.9 * rate));   // (its second beat)
    REQUIRE (edit::setFollowTempo (f.project, { f.clipId }, true));
    edit::setTempo (f.project, 0, 80.0);
    const auto slower = play (f.snapshot(), (int) (7.0 * rate));
    const auto beat = 0.75;

    for (int k = 5; k < 9; ++k)
    {
        INFO ("beat " << k);
        CHECK (length (slower, (int) (k * beat * rate), (int) ((k * beat + 0.5) * rate)) < natural * 1.6);
    }
}
