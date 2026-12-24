// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// Timing for recordings (Milestone 17): the beat of an audio clip is found from its hits; making
// it steady or making the song follow it works through warp markers.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>

#include "model/ClipEdits.h"
#include "model/EditCommands.h"
#include "model/MidiTiming.h"
#include "model/Recording.h"
#include "model/TimelineEdits.h"
#include "model/Warp.h"

using namespace aether;

namespace
{
    constexpr Tick q = ticksPerQuarter;
    constexpr double rate = 48000.0;

    /** A recording (at the start of a 120 BPM song) of someone playing freely: a hit on every
        beat at `beatTime(b)` seconds (a low one at the start of each bar). */
    struct Recorded
    {
        Recorded (int bars, std::function<double (double)> beatTimeToUse) : beatTime (std::move (beatTimeToUse))
        {
            track = edit::addTrack (project, TrackKind::audio).getId();

            for (int b = 0; b < bars * 4; ++b)
            {
                const auto t = beatTime (b);
                times.push_back (t);
                hitList.push_back ({ (juce::int64) std::llround (t * rate), b % 4 == 0 ? 1.0f : 0.7f, b % 4 == 0 ? 0.9f : 0.1f });
            }

            const auto length = (juce::int64) std::llround ((beatTime (bars * 4) + 0.5) * rate);
            clipId = edit::addAudioClip (project, track, { "Audio/take.wav", "Take 1", rate, length }, 0);
            hits = [this] (const Clip&) { return hitList; };
        }

        Clip clip() const          { return clips::findClip (project, clipId); }
        TempoMap tempo() const     { return timeline::buildTempoMap (project); }

        /** When each hit plays now (seconds), through the clip's warp. */
        std::vector<double> hitSeconds() const
        {
            const auto c = clip();
            const auto map = tempo();
            const warp::ClipTiming timing (c);
            std::vector<double> result;
            for (const auto& h : hitList)
                result.push_back (map.ticksToSeconds ((Tick) std::llround (timing.tickAt (map, (double) (h.sample - c.getOffset())))));
            return result;
        }

        /** Where each hit is on the timeline now (ticks). */
        std::vector<Tick> hitTicks() const
        {
            const auto c = clip();
            const warp::ClipTiming timing (c);
            std::vector<Tick> result;
            for (const auto& h : hitList)
                result.push_back ((Tick) std::llround (timing.tickAt (tempo(), (double) (h.sample - c.getOffset()))));
            return result;
        }

        Project project;
        juce::String track, clipId;
        std::function<double (double)> beatTime;
        std::vector<double> times;
        std::vector<audioonsets::Hit> hitList;
        miditiming::AudioHits hits;
    };

    std::function<double (double)> speedingUp (double from, double to, double beats, double start)
    {
        return [=] (double beat)
        {
            const auto b = std::clamp (beat, 0.0, beats);
            const auto slope = (60.0 / to - 60.0 / from) / beats;
            auto t = start + 60.0 / from * b + 0.5 * slope * b * b;
            if (beat > beats) t += (beat - beats) * 60.0 / to;
            return t;
        };
    }

    miditiming::SteadyOptions atBpm (double bpm)
    {
        miditiming::SteadyOptions options;
        options.songBpm = bpm;
        return options;
    }
}

TEST_CASE ("The beat of a recording is found from its hits", "[timing][audio]")
{
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    CHECK (miditiming::usableClips (r.project, { r.clipId }).size() == 1);

    // Without its hits (audio not loaded), nothing to go on.
    CHECK_FALSE (miditiming::findBeat (r.project, { r.clipId }).found);

    const auto beat = miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits);
    REQUIRE (beat.found);
    CHECK (beat.slowestBpm == Catch::Approx (84.0).margin (4.0));
    CHECK (beat.fastestBpm == Catch::Approx (100.0).margin (4.0));
    CHECK (beat.downbeat == 0);

    // A looping clip is left alone.
    edit::setClipLooping (r.project, r.clipId, true);
    CHECK (miditiming::usableClips (r.project, { r.clipId }).isEmpty());
}

TEST_CASE ("Making a recording steady stretches every beat onto the grid", "[timing][audio]")
{
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    const auto beat = miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits);
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, beat, atBpm (90.0), r.hits));
    CHECK (r.project.getUndoManager().getUndoDescription() == "Make timing steady");

    // The song is at 90 and the recording follows it, each hit on its beat.
    CHECK (r.tempo().getTempoPoints().size() == 1);
    CHECK (r.tempo().tempoAt (0) == Catch::Approx (90.0));
    CHECK (warp::followsTempo (r.clip()));
    CHECK (warp::markersOf (r.clip()).size() >= 30);

    const auto ticks = r.hitTicks();
    const auto first = ticks.front();
    CHECK (first % (4 * q) == 0);   // bar 1 of the playing on a bar line
    for (size_t k = 0; k < ticks.size(); ++k)
    {
        INFO ("beat " << k);
        CHECK (std::abs (ticks[k] - (first + (Tick) k * q)) < q / 100);
    }

    // Opened again, it finds the beat as played, not the steady one.
    const auto again = miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits);
    CHECK (again.bpm == Catch::Approx (beat.bpm).margin (0.01));
    CHECK (miditiming::wasFixed (r.project, { r.clipId }, r.hits));
}

TEST_CASE ("The song's tempo can follow a recording, which keeps its time", "[timing][audio]")
{
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    const auto beat = miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits);
    REQUIRE (edit::makeTempoFollow (r.project, { r.clipId }, beat, {}, r.hits));
    CHECK (timeline::getNumTempoChanges (r.project) >= 8);

    // Every hit sounds when it was played, and the recording isn't stretched at all.
    const auto seconds = r.hitSeconds();
    for (size_t k = 0; k < seconds.size(); ++k)
        CHECK (seconds[k] == Catch::Approx (r.times[k]).margin (0.001));

    CHECK_FALSE (warp::needsStretching (r.clip(), r.tempo()));
    CHECK (warp::followsTempo (r.clip()));

    // The bars follow it: the low hits are on bar lines.
    const auto ticks = r.hitTicks();
    for (size_t k = 0; k < ticks.size(); k += 4)
    {
        const auto position = r.tempo().ticksToBarBeat (ticks[k]);
        const auto fromBar = position.beat == 0 ? position.tickInBeat : position.tickInBeat - r.tempo().beatLengthAt (ticks[k]);
        CHECK (std::abs ((double) fromBar) < 0.03 * q);
    }
}

TEST_CASE ("Fixing a recording again starts from how it was played; it can be put back", "[timing][audio]")
{
    // Following straight away...
    Recorded reference (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    REQUIRE (edit::makeTempoFollow (reference.project, { reference.clipId },
                                    miditiming::findBeat (reference.project, { reference.clipId }, 0.0, reference.hits), {}, reference.hits));

    // ...is what following gives after making it steady at 90 first.
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits), atBpm (90.0), r.hits));
    REQUIRE (edit::makeTempoFollow (r.project, { r.clipId }, miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits), {}, r.hits));

    const auto referenceTempo = reference.tempo();
    const auto& expected = referenceTempo.getTempoPoints();
    const auto got = r.tempo();
    REQUIRE (got.getTempoPoints().size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        CHECK (std::abs (got.getTempoPoints()[i].tick - expected[i].tick) <= 1);
        CHECK (got.getTempoPoints()[i].bpm == Catch::Approx (expected[i].bpm).margin (0.002));
    }

    const auto seconds = r.hitSeconds();
    for (size_t k = 0; k < seconds.size(); ++k)
        CHECK (seconds[k] == Catch::Approx (r.times[k]).margin (0.001));

    // Put back: at the start, at its own speed, the song at 120 again.
    REQUIRE (edit::putBackAsPlayed (r.project, { r.clipId }, r.hits));
    CHECK (r.clip().getStart() == 0);
    CHECK_FALSE (warp::followsTempo (r.clip()));
    CHECK (warp::markersOf (r.clip()).empty());
    CHECK (r.tempo().getTempoPoints().size() == 1);
    CHECK (r.tempo().tempoAt (0) == Catch::Approx (120.0));
    CHECK_FALSE (miditiming::wasFixed (r.project, { r.clipId }, r.hits));
}

TEST_CASE ("Trims and cuts made after a timing fix survive the next one", "[timing][audio]")
{
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    const auto beat = [&] { return miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits); };
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, beat(), atBpm (90.0), r.hits));

    // Bar 1 of the playing cut off the start, bars 7 and 8 off the end.
    const auto ticks = r.hitTicks();
    REQUIRE (edit::trimClipStart (r.project, r.clipId, ticks[4] - q / 8));
    REQUIRE (edit::trimClipEnd (r.project, r.clipId, ticks[24] - q / 8));
    const auto offset = r.clip().getOffset(), end = offset + r.clip().getDuration();
    CHECK (offset > r.hitList[3].sample);
    CHECK (end < r.hitList[24].sample);
    CHECK (miditiming::wasFixed (r.project, { r.clipId }, r.hits));

    // Fixed again at another tempo: the same part, its beats on the grid.
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, beat(), atBpm (100.0), r.hits));
    CHECK (r.clip().getOffset() == offset);
    CHECK (r.clip().getOffset() + r.clip().getDuration() == end);

    const auto fixed = r.hitTicks();
    for (size_t k = 4; k < 24; ++k)
    {
        INFO ("beat " << k);
        CHECK (std::abs (fixed[k] - fixed[4] - (Tick) (k - 4) * q) < q / 100);
    }

    // Following the playing, the same; and each hit sounds when it was played.
    REQUIRE (edit::makeTempoFollow (r.project, { r.clipId }, beat(), {}, r.hits));
    CHECK (r.clip().getOffset() == offset);
    CHECK (r.clip().getOffset() + r.clip().getDuration() == end);
    for (size_t k = 4; k < 24; ++k)
        CHECK (r.hitSeconds()[k] == Catch::Approx (r.times[k]).margin (0.001));

    // Put back: what's left of it is where it was, at its own speed.
    REQUIRE (edit::putBackAsPlayed (r.project, { r.clipId }, r.hits));
    CHECK (r.clip().getOffset() == offset);
    CHECK (r.clip().getOffset() + r.clip().getDuration() == end);
    CHECK_FALSE (warp::followsTempo (r.clip()));
    CHECK (r.tempo().tempoAt (0) == Catch::Approx (120.0));
    for (size_t k = 4; k < 24; ++k)
        CHECK (r.hitSeconds()[k] == Catch::Approx (r.times[k]).margin (0.001));
}

TEST_CASE ("Both halves of a cut recording can be fixed again", "[timing][audio]")
{
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits), atBpm (90.0), r.hits));
    const auto right = edit::splitClip (r.project, r.clipId, r.hitTicks()[16] - q / 8);
    REQUIRE (right.isNotEmpty());
    const juce::StringArray both { r.clipId, right };

    const auto clipOf = [&] (const juce::String& id) { return clips::findClip (r.project, id); };
    const auto cut = clipOf (right).getOffset();
    const auto wholeEnd = cut + clipOf (right).getDuration();

    // (Each half has only its own hits.)
    CHECK (miditiming::playedNotes (r.project, both, r.hits).size() == r.hitList.size());

    REQUIRE (edit::makeTimingSteady (r.project, both, miditiming::findBeat (r.project, both, 0.0, r.hits), atBpm (104.0), r.hits));
    CHECK (clipOf (r.clipId).getOffset() + clipOf (r.clipId).getDuration() == cut);
    CHECK (clipOf (right).getOffset() == cut);
    CHECK (std::abs (clipOf (r.clipId).getEnd (r.tempo()) - clipOf (right).getStart()) <= 1);

    // Every hit on its beat, in whichever half it is.
    const warp::ClipTiming left (clipOf (r.clipId)), rightTiming (clipOf (right));
    Tick first = 0;
    for (size_t k = 0; k < r.hitList.size(); ++k)
    {
        const auto s = r.hitList[k].sample;
        const auto tick = (Tick) std::llround (s < cut ? left.tickAt (r.tempo(), (double) (s - clipOf (r.clipId).getOffset()))
                                                       : rightTiming.tickAt (r.tempo(), (double) (s - cut)));
        if (k == 0)
            first = tick;
        INFO ("beat " << k);
        CHECK (std::abs (tick - first - (Tick) k * q) < q / 100);
    }

    // Put back: the two halves of the recording as it was.
    REQUIRE (edit::putBackAsPlayed (r.project, both, r.hits));
    CHECK (clipOf (r.clipId).getStart() == 0);
    CHECK (clipOf (r.clipId).getOffset() == 0);
    CHECK (clipOf (right).getOffset() == cut);
    CHECK (clipOf (right).getOffset() + clipOf (right).getDuration() == wholeEnd);
    CHECK (r.tempo().ticksToSeconds (clipOf (right).getStart()) == Catch::Approx ((double) cut / rate).margin (0.0001));
}

TEST_CASE ("What a timing fix leaves out before the song's start comes back", "[timing][audio]")
{
    // A long lead-in: steady at a much faster tempo, bar 1 of the playing goes so early that some
    // of the lead-in would be before the song.
    Recorded r (4, speedingUp (60.0, 60.0, 16.0, 0.9));
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits), atBpm (180.0), r.hits));
    const auto all = r.hitList.front().sample;

    // (From a song record as 0.18.0 wrote it too: it doesn't say which sample the fix started with.)
    for (const auto old : { false, true })
    {
        INFO ("old " << old);
        if (old)
            r.clip().getState().getChildWithName (ids::PlayedTiming).removeProperty (ids::fixedOffset, nullptr);

        const auto played = miditiming::playedNotes (r.project, { r.clipId }, r.hits);
        REQUIRE (played.size() == r.times.size());
        for (size_t k = 0; k < played.size(); ++k)
            CHECK (played[k].seconds == Catch::Approx (r.times[k]).margin (0.0001));
    }

    REQUIRE (edit::putBackAsPlayed (r.project, { r.clipId }, r.hits));
    CHECK (r.clip().getOffset() == 0);
    CHECK (r.clip().getStart() == 0);
    CHECK (all > 0);
}

TEST_CASE ("Recordings fixed together stay together when the song's tempo was changed in between", "[timing][audio]")
{
    // Two parts, the second from bar 3 of a 120 BPM song (4 s in), both played with the metronome.
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    std::vector<audioonsets::Hit> hitList;
    for (int k = 0; k < 32; ++k)
        hitList.push_back ({ 24000 * k + 2000, k % 4 == 0 ? 1.0f : 0.7f, k % 4 == 0 ? 0.9f : 0.1f });
    const miditiming::AudioHits hits = [&hitList] (const Clip&) { return hitList; };

    const auto a = edit::addAudioClip (project, track, { "Audio/a.wav", "a", rate, 32 * 24000 }, 0);
    const auto b = edit::addAudioClip (project, track, { "Audio/b.wav", "b", rate, 32 * 24000 }, 8 * q);
    const juce::StringArray both { a, b };
    const auto apart = [&]
    {
        const auto notes = miditiming::playedNotes (project, { b }, hits);
        return notes.front().seconds - miditiming::playedNotes (project, { a }, hits).front().seconds;
    };
    REQUIRE (apart() == Catch::Approx (4.0).margin (0.0001));

    REQUIRE (edit::makeTimingSteady (project, both, miditiming::findBeat (project, both, 0.0, hits), {}, hits));
    edit::setTempo (project, 0, 60.0);
    CHECK (apart() == Catch::Approx (4.0).margin (0.0001));

    REQUIRE (edit::makeTimingSteady (project, both, miditiming::findBeat (project, both, 0.0, hits), {}, hits));
    CHECK (apart() == Catch::Approx (4.0).margin (0.0001));   // (it was 8 s from then on)
}

TEST_CASE ("Quantizing a recording moves its hits onto the grid", "[timing][audio]")
{
    // Played at 120 with the metronome, a little loosely: every 8th note, up to 15 ms early or late.
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    std::vector<audioonsets::Hit> hitList;
    juce::Random random (4);

    for (int k = 0; k < 32; ++k)
    {
        const auto t = 0.5 + 0.25 * k + (random.nextDouble() * 2.0 - 1.0) * 0.015;
        hitList.push_back ({ (juce::int64) std::llround (t * rate), 0.8f, 0.2f });
    }

    const auto clipId = edit::addAudioClip (project, track, { "Audio/loose.wav", "Loose", rate, 10 * 48000 }, 0);
    const miditiming::AudioHits hits = [&hitList] (const Clip&) { return hitList; };
    const auto endBefore = clips::findClip (project, clipId).getEnd (timeline::buildTempoMap (project));

    REQUIRE (edit::quantizeAudioClips (project, { clipId }, hits, GridSize::eighth, 1.0, 0.0));
    CHECK (project.getUndoManager().getUndoDescription() == "Quantize");

    const auto clip = clips::findClip (project, clipId);
    const auto tempo = timeline::buildTempoMap (project);
    const warp::ClipTiming timing (clip);
    for (size_t k = 0; k < hitList.size(); ++k)
    {
        const auto tick = (Tick) std::llround (timing.tickAt (tempo, (double) hitList[k].sample));
        INFO ("hit " << k);
        CHECK (std::abs (tick - (Tick) (q + (Tick) k * q / 2)) <= 2);
    }

    CHECK (clip.getStart() == 0);
    CHECK (clip.getEnd (tempo) == endBefore);
    CHECK (warp::needsStretching (clip, tempo));
}

namespace
{
    /** A recording with these hits (seconds from its start, strength) on a 120 BPM song. */
    struct HitClip
    {
        HitClip (std::vector<std::pair<double, float>> at, double seconds, Tick start)
        {
            for (const auto& [t, strength] : at)
                hitList.push_back ({ (juce::int64) std::llround (t * rate), strength, 0.2f });

            const auto track = edit::addTrack (project, TrackKind::audio).getId();
            clipId = edit::addAudioClip (project, track, { "Audio/hits.wav", "Hits", rate, (juce::int64) std::llround (seconds * rate) }, start);
            hits = [this] (const Clip&) { return hitList; };
        }

        Clip clip() const        { return clips::findClip (project, clipId); }
        TempoMap tempo() const   { return timeline::buildTempoMap (project); }

        /** Where hit `k` plays now, in quarter notes. */
        double beatOf (size_t k) const
        {
            return warp::ClipTiming (clip()).tickAt (tempo(), (double) (hitList[k].sample - clip().getOffset())) / (double) q;
        }

        Project project;
        juce::String clipId;
        std::vector<audioonsets::Hit> hitList;
        miditiming::AudioHits hits;
    };
}

TEST_CASE ("Quantizing puts the first and last hits on the grid too", "[timing][audio]")
{
    // Cut right at its first hit, 30 ms after beat 4 (at 120 BPM): the clip's start goes with it.
    {
        HitClip h ({ { 0.004, 0.9f }, { 0.48, 0.8f }, { 1.01, 0.9f } }, 1.5, 4 * q + (Tick) (0.03 * 2 * q));
        const auto end = h.clip().getEnd (h.tempo());
        REQUIRE (edit::quantizeAudioClips (h.project, { h.clipId }, h.hits, GridSize::eighth, 1.0, 0.0));
        CHECK (h.beatOf (0) == Catch::Approx (4.0).margin (0.001));
        CHECK (h.beatOf (1) == Catch::Approx (5.0).margin (0.001));
        CHECK (h.beatOf (2) == Catch::Approx (6.0).margin (0.001));
        CHECK (h.clip().getOffset() == 0);   // nothing cut off
        CHECK (h.clip().getStart() == Catch::Approx (4.0 * (double) q - 0.008 * (double) q).margin (100.0));
        CHECK (h.clip().getEnd (h.tempo()) == end);
    }

    // The first hit 15 ms after the clip's start, which is on the beat: a little of the silence
    // before it goes before the beat, instead of being squeezed to nothing.
    {
        HitClip h ({ { 0.015, 0.9f }, { 0.51, 0.8f } }, 1.0, 4 * q);
        REQUIRE (edit::quantizeAudioClips (h.project, { h.clipId }, h.hits, GridSize::eighth, 1.0, 0.0));
        CHECK (h.beatOf (0) == Catch::Approx (4.0).margin (0.001));
        CHECK (h.beatOf (1) == Catch::Approx (5.0).margin (0.001));
        CHECK (h.clip().getStart() == Catch::Approx (4.0 * (double) q - 0.03 * (double) q).margin (100.0));
    }

    // The same at the very start of the song: trimmed, but for a moment before the attack.
    {
        HitClip h ({ { 0.015, 0.9f }, { 0.51, 0.8f } }, 1.0, 0);
        REQUIRE (edit::quantizeAudioClips (h.project, { h.clipId }, h.hits, GridSize::eighth, 1.0, 0.0));
        CHECK (h.clip().getStart() == 0);
        CHECK (h.clip().getOffset() == h.hitList[0].sample - 96);   // 2 ms
        CHECK (h.beatOf (0) == Catch::Approx (0.004).margin (0.001));
        CHECK (h.beatOf (1) == Catch::Approx (1.0).margin (0.001));
        CHECK (h.clip().getOffset() + h.clip().getDuration() == 48000);

        h.project.getUndoManager().undo();
        CHECK (h.clip().getOffset() == 0);
        CHECK (warp::markersOf (h.clip()).empty());
    }

    // A last hit moved later, right at the end: the end moves along, so its sound isn't squeezed.
    {
        HitClip h ({ { 0.0, 0.9f }, { 0.46, 0.9f } }, 0.49, 4 * q);
        REQUIRE (edit::quantizeAudioClips (h.project, { h.clipId }, h.hits, GridSize::eighth, 1.0, 0.0));
        CHECK (h.beatOf (1) == Catch::Approx (5.0).margin (0.001));
        CHECK (h.clip().getEnd (h.tempo()) == Catch::Approx (5.06 * (double) q).margin (100.0));
    }
}

TEST_CASE ("Quantizing gives each line of the grid the hit meant for it", "[timing][audio]")
{
    // Eighths with quiet 16ths between, and a grace note just before one: the clear ones go on the
    // eighths; the others keep their place between them.
    HitClip h ({ { 0.51, 0.9f }, { 0.63, 0.3f }, { 0.74, 0.9f }, { 0.88, 0.3f }, { 0.955, 0.25f }, { 1.012, 0.9f }, { 1.26, 0.9f } }, 2.0, 0);
    REQUIRE (edit::quantizeAudioClips (h.project, { h.clipId }, h.hits, GridSize::eighth, 1.0, 0.0));
    CHECK (h.beatOf (0) == Catch::Approx (1.0).margin (0.001));
    CHECK (h.beatOf (2) == Catch::Approx (1.5).margin (0.001));
    CHECK (h.beatOf (5) == Catch::Approx (2.0).margin (0.001));
    CHECK (h.beatOf (6) == Catch::Approx (2.5).margin (0.001));
    CHECK (h.beatOf (1) == Catch::Approx (1.0 + 0.5 * 0.12 / 0.23).margin (0.01));
    CHECK (h.beatOf (3) == Catch::Approx (1.5 + 0.5 * 0.14 / 0.272).margin (0.01));
    CHECK (h.beatOf (4) == Catch::Approx (1.5 + 0.5 * 0.215 / 0.272).margin (0.01));
}

TEST_CASE ("A recording quantized after a timing fix still remembers how it was played", "[timing][audio]")
{
    Recorded r (8, speedingUp (84.0, 100.0, 32.0, 0.6));
    REQUIRE (edit::makeTimingSteady (r.project, { r.clipId }, miditiming::findBeat (r.project, { r.clipId }, 0.0, r.hits), atBpm (90.0), r.hits));

    // Cut just before a hit, then moved off its line with less than full strength... quantizing
    // moves the clip's start with its first hit.
    REQUIRE (edit::trimClipStart (r.project, r.clipId, r.hitTicks()[4] - 5000));
    REQUIRE (edit::quantizeAudioClips (r.project, { r.clipId }, r.hits, GridSize::bar, 1.0, 0.0));
    CHECK (miditiming::wasFixed (r.project, { r.clipId }, r.hits));

    REQUIRE (edit::putBackAsPlayed (r.project, { r.clipId }, r.hits));
    for (size_t k = 4; k < r.times.size(); ++k)
        CHECK (r.hitSeconds()[k] == Catch::Approx (r.times[k]).margin (0.001));
}

TEST_CASE ("Another take keeps a fixed clip's place; its timing starts from how that take was played", "[timing][audio][takes]")
{
    // Two passes of a 4-bar loop at 120 BPM (8 s each) in one file, the second played 10 ms later.
    constexpr juce::int64 pass = 8 * 48000;
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    std::vector<audioonsets::Hit> hitList;
    for (int take = 0; take < 2; ++take)
        for (int k = 0; k < 16; ++k)
            hitList.push_back ({ take * (pass + 480) + 24000 * k + 1200, k % 4 == 0 ? 1.0f : 0.7f, k % 4 == 0 ? 0.9f : 0.1f });

    const auto id = edit::addAudioClip (project, track, { "Audio/takes.wav", "Takes", rate, 2 * pass }, 8 * q);
    auto state = clips::findClip (project, id).getState();
    state.setProperty (ids::duration, pass, nullptr);
    state.setProperty (ids::contentLength, pass, nullptr);
    state.setProperty (ids::takes, 2, nullptr);
    state.setProperty (ids::takeLength, pass, nullptr);
    state.setProperty (ids::take, 0, nullptr);

    const miditiming::AudioHits hits = [&hitList] (const Clip&) { return hitList; };
    REQUIRE (edit::makeTimingSteady (project, { id }, miditiming::findBeat (project, { id }, 0.0, hits), atBpm (120.0), hits));
    const auto clip = clips::findClip (project, id);
    const auto start = clip.getStart(), end = clip.getEnd (timeline::buildTempoMap (project));
    const auto offset = clip.getOffset();
    const auto before = warp::markersOf (clip);

    REQUIRE (edit::setClipTake (project, id, 1));
    CHECK (clip.getStart() == start);
    CHECK (std::abs (clip.getEnd (timeline::buildTempoMap (project)) - end) <= 1);
    CHECK (clip.getOffset() == offset + pass);
    const auto after = warp::markersOf (clip);
    REQUIRE (after.size() == before.size());
    for (size_t i = 0; i < after.size(); ++i)
        CHECK (after[i] == warp::Marker { before[i].sample + pass, before[i].tick });

    // Its hits as played: from where the clip was recorded (bar 3: 4 s), the second pass's.
    const auto played = miditiming::playedNotes (project, { id }, hits);
    REQUIRE (played.size() == 16);
    CHECK (played.front().seconds == Catch::Approx (4.0 + 1680.0 / rate).margin (0.0001));

    // Put back: that take where the recording was. Undo goes back through all of it.
    REQUIRE (edit::putBackAsPlayed (project, { id }, hits));
    CHECK (clip.getStart() == 8 * q);
    CHECK (clip.getOffset() == pass);
    CHECK (clip.getDuration() == pass);

    for (int i = 0; i < 2; ++i)
        project.getUndoManager().undo();
    CHECK (clip.getTake() == 0);
    CHECK (warp::markersOf (clip) == before);
}
