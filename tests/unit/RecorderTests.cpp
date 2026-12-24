// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// What becomes of a whole recording (audio and MIDI) with punch in/out on: nothing that was played is
// thrown away without asking. (Where clips go is tested in RecordingModelTests and MidiEngineTests; what
// happens when a device or the disk gives up, in AudioDeviceServiceTests and RecordingEngineTests.)

#include <functional>
#include <limits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/AudioEngine.h"
#include "engine/Recorder.h"
#include "engine/TimelineSync.h"
#include "model/ClipEdits.h"
#include "model/EditCommands.h"
#include "model/MidiClips.h"
#include "model/NoteEdits.h"
#include "model/Recording.h"
#include "model/TimelineEdits.h"

using namespace aether;

namespace
{
    constexpr double rate = 48000.0;
    constexpr Tick bar = 4 * ticksPerQuarter;   // 2 seconds at 120 BPM

    /** A song with punch in/out on for its second bar, a microphone, and a piano that plays a note
        on every beat. */
    struct Booth
    {
        Booth()
        {
            folder.createDirectory();
            engine.prepare (rate, 480);
            vocals = edit::addTrack (project, TrackKind::audio, -1, true, "Vocals").getId();
            keys = edit::addTrack (project, TrackKind::midi, -1, true, "Keys").getId();
            edit::setLoopRange (project, bar, 2 * bar);
            edit::setPunch (project, true);
            recorder.onFinished = [this] (const juce::StringArray& ids) { clipIds = ids; };
            recorder.onProblem = [this] (const juce::String& problem) { problems.add (problem); };
            recorder.askToKeep = [this] (std::function<void (bool)> a) { answer = std::move (a); };
        }

        ~Booth()   { folder.deleteRecursively(); }

        void process (int blocks, bool playNotes = true)   // (100 a second)
        {
            std::vector<float> in (480, 0.25f), l (480), r (480);
            const float* inputs[] = { in.data() };
            float* outputs[] = { l.data(), r.data() };

            for (int i = 0; i < blocks; ++i, ++block)
            {
                if (playNotes && block % 50 == 0)
                    engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 60 + block / 50, (juce::uint8) 100));
                if (playNotes && block % 50 == 25)
                    engine.sendLiveMidi (juce::MidiMessage::noteOff (1, 60 + block / 50));

                sync.flush();
                engine.process (inputs, 1, outputs, 2, 480);
                engine.collectGarbage();
                recorder.poll();
            }
        }

        /** Records the song's first `seconds`. */
        void record (double seconds, bool playNotes = true)
        {
            block = 0;
            REQUIRE (recorder.start() == "");
            process ((int) (seconds * 100.0), playNotes);
            recorder.stop();
            process (3, false);
            REQUIRE_FALSE (recorder.isActive());
        }

        Clip clipOn (const juce::String& trackId) const
        {
            const auto all = clips::clipsOnTrack (project.findTrack (trackId).getState());
            REQUIRE (all.size() == 1);
            return all[0];
        }

        int numFiles() const   { return folder.getChildFile ("Audio").getNumberOfChildFiles (juce::File::findFiles); }

        juce::ScopedJuceInitialiser_GUI juceInit;   // the audio file cache needs JUCE's message thread
        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("aether-recorder-test-" + juce::Uuid().toString());
        ProjectLocation location { folder.getChildFile ("Song.aether") };
        Project project;
        juce::String vocals, keys;
        AudioEngine engine;
        AudioFileCache cache;
        TimelineSync sync { project, engine, cache, [this] { return location; } };
        Recorder recorder { project, engine, sync, [this] { return location; }, [] { return 0; }, [] { return 1; }, [] { return 0; } };
        juce::StringArray clipIds, problems;
        std::function<void (bool)> answer;
        int block = 0;
    };
}

TEST_CASE ("Punch in/out shows only what's inside the region, and keeps the rest out of sight", "[recording][punch]")
{
    Booth booth;
    edit::setArmed (booth.project, { booth.vocals, booth.keys }, true);
    booth.record (6.0);   // three bars, of which it's the second

    CHECK (booth.clipIds.size() == 2);
    CHECK_FALSE (booth.answer);
    CHECK (booth.problems.isEmpty());

    const auto vocals = booth.clipOn (booth.vocals), keys = booth.clipOn (booth.keys);
    CHECK (vocals.getStart() == bar);
    CHECK (keys.getStart() == bar);
    CHECK (keys.getLengthTicks() == bar);

    const auto heard = [&keys]
    {
        std::vector<int> pitches;
        for (const auto& n : midi::audibleNotes (keys))
            pitches.push_back (n.pitch);
        return pitches;
    };

    CHECK (heard() == std::vector<int> { 64, 65, 66, 67 });

    // Dragging the clip's edges brings back what was played before and after, in its place.
    edit::trimClipStart (booth.project, keys.getId(), 0);
    edit::trimClipEnd (booth.project, keys.getId(), 3 * bar);
    CHECK (heard() == std::vector<int> { 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71 });

    const auto notes = midi::audibleNotes (keys);
    for (size_t i = 0; i < notes.size(); ++i)
        CHECK (std::abs (notes[i].start - (Tick) i * ticksPerQuarter) <= ticksPerQuarter / 50);   // (within a block: 10 ms)

    // The recording is one undo step.
    for (int i = 0; i < 3; ++i)
        booth.project.getUndoManager().undo();
    CHECK (clips::clipsOnTrack (booth.project.findTrack (booth.keys).getState()).isEmpty());
    CHECK (clips::clipsOnTrack (booth.project.findTrack (booth.vocals).getState()).isEmpty());
}

TEST_CASE ("A recording that never reached the punch region is kept or deleted, as you choose", "[recording][punch]")
{
    Booth booth;
    edit::setArmed (booth.project, { booth.vocals, booth.keys }, true);
    booth.record (1.5);

    REQUIRE (booth.answer);   // asked, and nothing decided yet
    CHECK (booth.clipIds.isEmpty());
    CHECK (booth.numFiles() == 1);

    SECTION ("Kept: all of it, where it was played")
    {
        booth.answer (true);
        CHECK (booth.clipIds.size() == 2);
        CHECK (booth.clipOn (booth.vocals).getStart() == 0);
        CHECK (booth.clipOn (booth.keys).getStart() == 0);
        CHECK (midi::audibleNotes (booth.clipOn (booth.keys)).size() == 3);

        booth.answer (false);   // (an answer counts once)
        CHECK (booth.numFiles() == 1);
    }

    SECTION ("Deleted")
    {
        booth.answer (false);
        CHECK (booth.clipIds.isEmpty());
        CHECK (booth.numFiles() == 0);
        CHECK (clips::clipsOnTrack (booth.project.findTrack (booth.vocals).getState()).isEmpty());
    }
}

TEST_CASE ("Notes played only outside the punch region aren't lost either", "[recording][punch]")
{
    Booth booth;
    edit::setArmed (booth.project, { booth.keys }, true);
    REQUIRE (booth.recorder.start() == "");
    booth.process (190);          // four notes in the first bar...
    booth.process (210, false);   // ...and none in the second
    booth.recorder.stop();
    booth.process (3, false);

    REQUIRE (booth.answer);
    booth.answer (true);
    CHECK (midi::audibleNotes (booth.clipOn (booth.keys)).size() == 4);
}

TEST_CASE ("Closing the song while recording outside the punch region keeps the recording", "[recording][punch]")
{
    Booth booth;
    edit::setArmed (booth.project, { booth.keys }, true);
    REQUIRE (booth.recorder.start() == "");
    booth.process (100);

    // (The engine has stopped, but the recorder only hears of it when the song is closed.)
    booth.engine.stop();
    std::vector<float> l (480), r (480);
    float* outputs[] = { l.data(), r.data() };
    booth.engine.process (nullptr, 0, outputs, 2, 480);
    CHECK (booth.recorder.finishNow (0));

    // There's no time for a question then.
    CHECK_FALSE (booth.answer);
    CHECK (booth.clipIds.size() == 1);
    CHECK (midi::audibleNotes (booth.clipOn (booth.keys)).size() == 2);
}

TEST_CASE ("Recording after the punch region isn't started, as nothing would come of it", "[recording][punch]")
{
    Booth booth;
    edit::setArmed (booth.project, { booth.keys }, true);
    booth.engine.locate (2 * bar);
    booth.process (2, false);

    CHECK (booth.recorder.start().contains ("Punch in/out is on"));
    CHECK_FALSE (booth.recorder.isActive());

    // Before its end there's something to record.
    booth.engine.locate (2 * bar - ticksPerQuarter);
    booth.process (2, false);
    booth.record (1.0);
    CHECK (booth.clipIds.size() == 1);

    // Without punch, anywhere.
    edit::setPunch (booth.project, false);
    booth.engine.locate (4 * bar);
    booth.process (2, false);
    booth.record (1.0);
    CHECK (booth.clipIds.size() == 1);
}

TEST_CASE ("While recording, the part that's kept is known", "[recording][punch]")
{
    Booth booth;
    edit::setArmed (booth.project, { booth.keys }, true);
    CHECK (booth.recorder.getRangeToKeep().isEmpty());

    REQUIRE (booth.recorder.start() == "");
    booth.process (10);
    CHECK (booth.recorder.getRangeToKeep() == juce::Range<std::int64_t> (96000, 192000));
    booth.recorder.stop();
    booth.process (3, false);
    CHECK (booth.recorder.getRangeToKeep().isEmpty());

    edit::setPunch (booth.project, false);
    booth.engine.locate (0);
    booth.process (2, false);
    REQUIRE (booth.recorder.start() == "");
    booth.process (10);
    CHECK (booth.recorder.getRangeToKeep() == juce::Range<std::int64_t> (0, std::numeric_limits<std::int64_t>::max()));
    booth.recorder.stop();
    booth.process (3, false);

    // In a loop: from where it started, until it goes round.
    edit::setLoopEnabled (booth.project, true);
    booth.engine.locate (0);
    booth.process (2, false);
    REQUIRE (booth.recorder.start() == "");
    booth.process (390);
    CHECK (booth.recorder.getRangeToKeep().getStart() == 0);
    booth.process (20);
    CHECK (booth.recorder.getRangeToKeep() == juce::Range<std::int64_t> (96000, 192000));
}

TEST_CASE ("When no notes came in, Aether says so", "[recording][midi]")
{
    Booth booth;
    edit::setPunch (booth.project, false);
    edit::setArmed (booth.project, { booth.keys }, true);

    booth.record (4.0, false);
    REQUIRE (booth.problems.size() == 1);
    CHECK (booth.problems[0].contains ("No notes came in"));

    // Not after a false start, nor when something else was recorded.
    booth.problems.clear();
    booth.record (1.0, false);
    CHECK (booth.problems.isEmpty());

    edit::setArmed (booth.project, { booth.vocals }, true);
    booth.record (4.0, false);
    CHECK (booth.problems.isEmpty());
    CHECK (booth.clipIds.size() == 1);
}
