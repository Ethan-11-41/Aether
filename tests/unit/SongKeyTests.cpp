// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// The song's key (Milestone 18): finding it from notes and from recordings, and what pitch
// correction and its presets do with it.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "TestVoice.h"
#include "dsp/EffectTypes.h"
#include "dsp/NotesHeard.h"
#include "dsp/PitchCorrection.h"
#include "engine/KeySearch.h"
#include "io/AudioImport.h"
#include "model/Automation.h"
#include "model/ClipEdits.h"
#include "model/DrumPatterns.h"
#include "model/EditCommands.h"
#include "model/MidiClips.h"
#include "model/Mixer.h"
#include "model/NoteEdits.h"
#include "model/SongKey.h"
#include "model/Warp.h"

using namespace aether;
using Catch::Approx;
using songkey::Key;

namespace
{
    constexpr double rate = 48000.0;
    constexpr Tick q = ticksPerQuarter;

    // Tunes everyone knows (long out of copyright), as MIDI notes a quarter long.
    const std::vector<int> twinkleInC { 60, 60, 67, 67, 69, 69, 67, 67, 65, 65, 64, 64, 62, 62, 60, 60,
                                        67, 67, 65, 65, 64, 64, 62, 62, 67, 67, 65, 65, 64, 64, 62, 62,
                                        60, 60, 67, 67, 69, 69, 67, 67, 65, 65, 64, 64, 62, 62, 60, 60 };
    const std::vector<int> godRestYeInEMinor { 64, 64, 71, 71, 69, 67, 66, 62, 64, 66, 67, 69, 71, 71,
                                               64, 64, 71, 71, 69, 67, 66, 62, 64, 66, 67, 69, 71, 71,
                                               71, 72, 69, 71, 72, 74, 76, 71, 69, 67, 64, 66, 67, 69, 69, 67, 69, 71, 72, 71, 71, 69, 67, 66, 64, 64 };

    std::vector<NoteData> quarters (const std::vector<int>& pitches, int higher = 0)
    {
        std::vector<NoteData> notes;
        for (size_t i = 0; i < pitches.size(); ++i)
            notes.push_back ({ pitches[i] + higher, 100, (Tick) i * q, q });
        return notes;
    }

    struct Song
    {
        explicit Song (const std::vector<NoteData>& notes = {}, TrackKind kind = TrackKind::midi)
        {
            track = edit::addTrack (project, kind).getId();
            if (! notes.empty())
                clip = edit::addMidiClip (project, track, "Tune", 0, (Tick) notes.size() * q, notes);
        }

        Project project;
        juce::String track, clip;
    };

    juce::AudioBuffer<float> asBuffer (const std::vector<float>& sound)
    {
        juce::AudioBuffer<float> b (1, (int) sound.size());
        std::copy (sound.begin(), sound.end(), b.getWritePointer (0));
        return b;
    }

    /** Chords of plucked notes (each with six overtones), one a second, `cents` out of tune. */
    juce::AudioBuffer<float> chords (const std::vector<std::vector<int>>& pitches, double cents)
    {
        juce::AudioBuffer<float> b (2, (int) (rate * (double) pitches.size()));
        b.clear();

        for (size_t c = 0; c < pitches.size(); ++c)
            for (const auto pitch : pitches[c])
                for (int overtone = 1; overtone <= 6; ++overtone)
                {
                    const auto step = juce::MathConstants<double>::twoPi * overtone * 440.0 * std::pow (2.0, (pitch - 69 + cents / 100.0) / 12.0) / rate;
                    for (int i = 0; i < (int) rate; ++i)
                        for (int ch = 0; ch < 2; ++ch)
                            b.addSample (ch, (int) (rate * (double) c) + i,
                                         (float) (0.08 / overtone * std::sin (step * i) * std::exp (-2.0 * i / rate) * std::min (1.0, i / 200.0)));
                }

        return b;
    }

    // F# minor: i VI III VII, i iv v i.
    const std::vector<std::vector<int>> chordsInFSharpMinor { { 54, 61, 66, 69 }, { 50, 62, 66, 69 }, { 57, 61, 64, 69 }, { 52, 59, 64, 68 },
                                                              { 54, 61, 66, 69 }, { 47, 59, 62, 66 }, { 49, 61, 64, 68 }, { 54, 61, 66, 69 } };

    /** "Twinkle" in E flat, sung as people do: every note a little off (up to 30 cents), with a
        vibrato, an "s" here and there and pauses to breathe. */
    std::vector<float> singer()
    {
        return test::sing (0.45 * (double) twinkleInC.size(), rate, [] (double t)
        {
            const auto n = (size_t) (t / 0.45);
            const auto into = t - 0.45 * (double) n;

            if (n >= twinkleInC.size() || into > 0.4)
                return n % 8 == 7 ? 0.0 : (n % 3 == 0 ? -1.0 : 0.0);

            const auto off = 0.3 * std::sin (12.9898 * (double) n);
            return twinkleInC[n] + 3 + off + 0.35 * std::sin (juce::MathConstants<double>::twoPi * 5.5 * t);
        });
    }

    struct TempFolder
    {
        TempFolder()
            : folder (juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("aether-tests").getNonexistentChildFile ("key", {}, false))
        {
            folder.getChildFile ("Audio").createDirectory();
        }

        ~TempFolder()  { folder.deleteRecursively(); }
        juce::File folder;
    };

    /** Saves a sound in the project's folder and puts it on a new track. Returns the clip's id. */
    juce::String addRecording (Project& project, const juce::File& folder, const juce::String& name, const juce::AudioBuffer<float>& sound)
    {
        const auto file = folder.getChildFile ("Audio").getChildFile (name + ".wav");
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (rate).withNumChannels (sound.getNumChannels()).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (sound, 0, sound.getNumSamples());
        writer.reset();

        const auto track = edit::addTrack (project, TrackKind::audio).getId();
        return edit::addAudioClip (project, track, { "Audio/" + name + ".wav", name, rate, sound.getNumSamples() }, 0);
    }
}

TEST_CASE ("The key of a tune is found from its notes, whatever the key", "[key]")
{
    for (int higher = 0; higher < 12; ++higher)
    {
        INFO (higher << " semitones up");

        const Song major (quarters (twinkleInC, higher));
        const auto inMajor = songkey::find ({ songkey::notesIn (major.project) });
        REQUIRE (inMajor);
        CHECK (inMajor->key == Key { higher, "major" });
        CHECK (inMajor->fit == Approx (1.0));

        const Song minor (quarters (godRestYeInEMinor, higher));
        const auto inMinor = songkey::find ({ songkey::notesIn (minor.project) });
        REQUIRE (inMinor);
        CHECK (inMinor->key == Key { (4 + higher) % 12, "minor" });
        CHECK (inMinor->sure);
    }

    CHECK (Key { 3, "major" }.getName() == "Eb major");
    CHECK (Key { 6, "minor" }.getName() == "F# minor");
    CHECK (Key { 0, "major" }.getNotes() == 0b101010110101);
    CHECK (Key { 9, "minor" }.getNotes() == Key { 0, "major" }.getNotes());
}

TEST_CASE ("The key finder says when there's too little to go by", "[key]")
{
    CHECK_FALSE (songkey::find ({}));
    CHECK_FALSE (songkey::find ({ songkey::notesIn (Song().project) }));

    // One chord could be in several keys.
    const Song chord (quarters ({ 60, 64, 67, 72 }));
    const auto found = songkey::find ({ songkey::notesIn (chord.project) });
    REQUIRE (found);
    CHECK_FALSE (found->sure);
    CHECK (found->next.getNotes() != found->key.getNotes());
    CHECK_FALSE (songkey::isPlenty (songkey::notesIn (chord.project)));

    // A wrong note or two don't matter.
    auto notes = quarters (twinkleInC);
    notes[5].pitch = 70;
    notes[20].pitch = 63;
    const auto withWrongNotes = songkey::find ({ songkey::notesIn (Song (notes).project) });
    REQUIRE (withWrongNotes);
    CHECK (withWrongNotes->key == Key { 0, "major" });
    CHECK (withWrongNotes->fit < 1.0);
    CHECK (withWrongNotes->fit > 0.9);
}

TEST_CASE ("Drums and muted tracks don't count for the key; repeats do", "[key]")
{
    Song song (quarters ({ 60, 62, 64, 65 }));
    const auto four = songkey::notesIn (song.project);
    CHECK (four.weight == Approx (4.0));
    CHECK (four.amounts[0] == Approx (1.0));
    CHECK (four.amounts[50] == Approx (1.0));

    const auto drums = edit::addDrumTrack (song.project).getId();
    edit::addMidiClip (song.project, drums, "Beat", 0, 4 * q, quarters ({ 36, 37, 38, 39 }));
    CHECK (songkey::notesIn (song.project).weight == Approx (4.0));

    const auto muted = edit::addTrack (song.project, TrackKind::midi).getId();
    edit::addMidiClip (song.project, muted, "Idea", 0, 4 * q, quarters ({ 61, 63, 66, 68 }));
    CHECK (songkey::notesIn (song.project).weight == Approx (8.0));
    edit::setMuted (song.project, { muted }, true);
    CHECK (songkey::notesIn (song.project).weight == Approx (4.0));

    // Very short notes count for something, and a drone doesn't drown the tune.
    std::vector<NoteData> uneven { { 60, 100, 0, q / 64 }, { 62, 100, q, 100 * q } };
    const auto weights = songkey::notesIn (Song (uneven).project);
    CHECK (weights.amounts[0] == Approx (0.25));
    CHECK (weights.amounts[20] <= 4.0);

    // A pattern that repeats.
    REQUIRE (edit::setPatternLooping (song.project, song.clip, true));
    REQUIRE (edit::trimClipEnd (song.project, song.clip, 16 * q));
    CHECK (songkey::notesIn (song.project).weight == Approx (16.0));
}

TEST_CASE ("The key of a recording is found, also when it's out of tune", "[key]")
{
    for (const auto cents : { 0.0, -35.0, 40.0 })
    {
        INFO (cents << " cents");
        const auto sound = chords (chordsInFSharpMinor, cents);
        const auto heard = dsp::notesheard::listen (sound, rate, 0, sound.getNumSamples());
        CHECK_FALSE (heard.isOneVoice());
        CHECK (heard.soundSeconds > 7.0);

        const auto found = songkey::find ({ songkey::evidenceOf (heard) });
        REQUIRE (found);
        CHECK (found->key.getNotes() == Key { 6, "minor" }.getNotes());
        CHECK (found->fit > 0.9);      // (overtones are heard as notes too)
    }

    // Played higher than recorded.
    const auto sound = chords (chordsInFSharpMinor, 0.0);
    dsp::notesheard::Heard higher;
    higher.add (dsp::notesheard::listen (sound, rate, 0, sound.getNumSamples()), 3.0);
    CHECK (songkey::find ({ songkey::evidenceOf (higher) })->key.getNotes() == Key { 9, "minor" }.getNotes());
}

TEST_CASE ("The key of a voice is found, sung a little off with a vibrato", "[key]")
{
    const auto sound = asBuffer (singer());
    const auto heard = dsp::notesheard::listen (sound, rate, 0, sound.getNumSamples());
    CHECK (heard.isOneVoice());
    CHECK (heard.clearSeconds > 0.8 * heard.soundSeconds);

    const auto found = songkey::find ({ songkey::evidenceOf (heard) });
    REQUIRE (found);
    CHECK (found->key == Key { 3, "major" });

    // Nothing to hear.
    juce::AudioBuffer<float> silence (1, (int) rate);
    silence.clear();
    CHECK_FALSE (songkey::find ({ songkey::evidenceOf (dsp::notesheard::listen (silence, rate, 0, (int) rate)) }));
    CHECK_FALSE (songkey::find ({ songkey::evidenceOf (dsp::notesheard::listen (silence, rate, (int) rate - 5, 1000)) }));

    // It gives up when it's told to.
    const auto stopped = dsp::notesheard::listen (sound, rate, 0, sound.getNumSamples(), [] { return true; });
    CHECK (stopped.soundSeconds == 0.0);
}

TEST_CASE ("What to listen to: what the song plays, once, and only so much of it", "[key]")
{
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto a = edit::addAudioClip (project, track, { "Audio/Song.wav", "Song", 44100.0, 44100 * 25 }, 0);
    auto parts = songkey::partsToHear (project);
    REQUIRE (parts.size() == 3);
    CHECK (parts[1].file == "Audio/Song.wav");
    CHECK (parts[1].startSeconds == Approx (10.0));
    CHECK (parts[2].seconds == Approx (5.0));

    // A copy says nothing new; the same part played higher does.
    const auto copies = edit::duplicateClips (project, { a });
    REQUIRE (copies.size() == 1);
    CHECK (songkey::partsToHear (project).size() == 3);
    REQUIRE (edit::setClipTranspose (project, copies, 2.0));
    parts = songkey::partsToHear (project);
    REQUIRE (parts.size() == 6);
    CHECK (parts.back().semitones == Approx (2.0));

    // Aether's own sound effects and muted tracks aren't listened to.
    clips::findClip (project, copies[0]).getState().setProperty (ids::soundEffect, "riser-noise", nullptr);
    CHECK (songkey::partsToHear (project).size() == 3);
    edit::setMuted (project, { track }, true);
    CHECK (songkey::partsToHear (project).empty());

    // An hour of recordings: some of everything.
    const auto big = edit::addTrack (project, TrackKind::audio).getId();
    for (int i = 0; i < 6; ++i)
        edit::addAudioClip (project, big, { "Audio/Take " + juce::String (i) + ".wav", "Take", 48000.0, 48000 * 600 }, i * 2000 * q);

    parts = songkey::partsToHear (project, 240.0);
    auto total = 0.0;
    std::set<juce::String> files;
    for (const auto& p : parts)
    {
        total += p.seconds;
        files.insert (p.file);
    }
    CHECK (total == Approx (240.0).margin (10.0));
    CHECK (files.size() == 6);
}

TEST_CASE ("The song's key is looked for in the background, in its notes or its recordings", "[key]")
{
    TempFolder temp;
    const ProjectLocation location (temp.folder.getChildFile ("Song.aether"));
    AudioFileCache audioFiles;
    audioFiles.setTargetSampleRate (rate);
    KeySearch search (audioFiles);
    std::optional<KeySearch::Result> result;
    int answers = 0;
    const auto done = [&] (const KeySearch::Result& r) { result = r; ++answers; };

    Song song;
    addRecording (song.project, temp.folder, "Guitar", chords (chordsInFSharpMinor, -20.0));

    // Still loading: it says so.
    search.start (song.project, location, done);
    CHECK (search.isBusy());
    CHECK (answers == 0);
    search.waitUntilDone();
    REQUIRE (result);
    CHECK_FALSE (search.isBusy());
    CHECK ((result->stillLoading || result->heardRecordings));

    audioFiles.waitUntilIdle();
    search.start (song.project, location, done);
    search.waitUntilDone();
    CHECK (answers == 2);
    CHECK (result->heardRecordings);
    CHECK_FALSE (result->stillLoading);
    REQUIRE (result->found);
    CHECK (result->found->key.getNotes() == Key { 6, "minor" }.getNotes());

    // Plenty of MIDI notes: no need to listen.
    edit::addMidiClip (song.project, song.track, "Tune", 0, 64 * q, quarters (twinkleInC));
    search.start (song.project, location, done);
    search.waitUntilDone();
    CHECK_FALSE (result->heardRecordings);
    CHECK (result->found->key == Key { 0, "major" });

    // Starting again replaces an earlier search, and a stopped one never answers.
    answers = 0;
    search.start (song.project, location, done);
    search.start (song.project, location, done);
    search.waitUntilDone();
    CHECK (answers == 1);
    search.start (song.project, location, done);
    search.stop();
    search.waitUntilDone();
    CHECK (answers == 1);
    CHECK_FALSE (search.isBusy());

    // A project with nothing in it.
    search.start (Project(), location, done);
    search.waitUntilDone();
    CHECK_FALSE (result->found);
}

TEST_CASE ("Setting the song's key, and the notes a pitch correction moves to", "[key][pitch]")
{
    Project project;
    auto& undo = project.getUndoManager();
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto id = edit::addInsert (project, track, "pitch");
    const auto insert = mixer::findInsert (project, id);
    REQUIRE (insert.isValid());

    // Without a key, every note is allowed.
    CHECK (songkey::notesOf (project, insert) == 0x0fff);

    // With its own key, it leaves the song's alone; "Find the key" makes it follow the song.
    edit::setInsertParameter (project, id, "key", 3.0f);
    edit::setInsertParameter (project, id, "scale", 2.0f);
    CHECK (songkey::notesOf (project, insert) == Key { 2, "major" }.getNotes());
    undo.beginNewTransaction();
    edit::setSongKey (project, { 7, "minor" }, id);
    CHECK ((int) project.getState()[ids::songKey] == 7);
    CHECK (project.getState()[ids::scale].toString() == "minor");
    CHECK (songkey::notesOf (project, insert) == Key { 7, "minor" }.getNotes());
    undo.undo();
    CHECK (songkey::notesOf (project, insert) == Key { 2, "major" }.getNotes());
    CHECK (project.getState()[ids::scale].toString() != "minor");
    undo.redo();

    // Taking away a note, and giving one back.
    const auto before = songkey::notesOf (project, insert);
    REQUIRE (edit::toggleCorrectionNote (project, id, 7));
    CHECK (songkey::notesOf (project, insert) == (before ^ (1 << 7)));
    CHECK (mixer::getInsertParameter (insert, "scale") == (float) dsp::pitchcorrection::ownNotesChoice);
    CHECK (undo.getUndoDescription() == "Leave out a note");
    REQUIRE (edit::toggleCorrectionNote (project, id, 8));
    CHECK (undo.getUndoDescription() == "Allow a note");
    undo.undo();
    undo.undo();
    CHECK (songkey::notesOf (project, insert) == before);
    CHECK (mixer::getInsertParameter (insert, "scale") == 0.0f);

    // The song's key changing afterwards doesn't change notes set by hand. The last one stays.
    for (int note = 0; note < 12; ++note)
        if (((before >> note) & 1) != 0 && note != 2)
            CHECK (edit::toggleCorrectionNote (project, id, note));
    CHECK (songkey::notesOf (project, insert) == (1 << 2));
    CHECK_FALSE (edit::toggleCorrectionNote (project, id, 2));
    edit::setScale (project, 0, "major");
    CHECK (songkey::notesOf (project, insert) == (1 << 2));

    CHECK_FALSE (edit::toggleCorrectionNote (project, id, 12));
    CHECK_FALSE (edit::toggleCorrectionNote (project, edit::addInsert (project, track, "eq"), 0));
    CHECK_FALSE (edit::toggleCorrectionNote (project, "nothing", 0));
}

TEST_CASE ("Pitch correction goes first, its presets keep the key, and its notes can't be automated", "[key][pitch][mixer]")
{
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto eq = edit::addInsert (project, track, "eq");
    const auto pitch = edit::addInsert (project, track, "pitch");
    const auto reverb = edit::addInsert (project, track, "reverb");
    const auto second = edit::addInsert (project, track, "pitch");
    const auto order = [&]
    {
        juce::StringArray ids;
        for (const auto& i : mixer::insertsOf (project, track))
            ids.add (i[ids::id].toString());
        return ids;
    };
    CHECK (order() == juce::StringArray { pitch, second, eq, reverb });
    project.getUndoManager().undo();
    CHECK (order() == juce::StringArray { pitch, eq, reverb });

    // A new one is on its first preset, which stays shown whatever the key is.
    const auto insert = mixer::findInsert (project, pitch);
    CHECK (mixer::currentPresetIndex (insert) == 0);
    edit::setInsertParameter (project, pitch, "key", 5.0f);
    edit::setInsertParameter (project, pitch, "scale", 3.0f);
    edit::setInsertParameter (project, pitch, "tuning", -12.0f);
    CHECK (mixer::currentPresetIndex (insert) == 0);

    REQUIRE (edit::setInsertPreset (project, pitch, "Robotic (the auto-tune sound)"));
    CHECK (mixer::getInsertParameter (insert, "key") == 5.0f);
    CHECK (mixer::getInsertParameter (insert, "scale") == 3.0f);
    CHECK (mixer::getInsertParameter (insert, "tuning") == -12.0f);
    CHECK (dsp::findEffectType ("pitch")->presets[(size_t) mixer::currentPresetIndex (insert)].name == "Robotic (the auto-tune sound)");

    // A ready-made chain doesn't tune the voice twice.
    const auto* chain = dsp::findEffectChain ("Vocal: in tune, clear and up front");
    REQUIRE (chain != nullptr);
    CHECK (edit::addEffectChain (project, { track }, chain->name).size() == (int) chain->steps.size() - 1);
    CHECK (order()[0] == pitch);
    const auto other = edit::addTrack (project, TrackKind::audio).getId();
    edit::addInsert (project, other, "gate");
    CHECK (edit::addEffectChain (project, { other }, chain->name).size() == (int) chain->steps.size());
    CHECK (mixer::insertsOf (project, other)[0][ids::type].toString() == "pitch");
    CHECK (mixer::insertsOf (project, other)[1][ids::type].toString() == "gate");

    // ... and doesn't ask for room for what it leaves out.
    const auto nearlyFull = edit::addTrack (project, TrackKind::audio).getId();
    for (const auto* type : { "pitch", "gate", "filter", "chorus" })
        edit::addInsert (project, nearlyFull, type);
    CHECK (edit::hasRoomForChain (project, nearlyFull, *chain));
    CHECK (edit::addEffectChain (project, { nearlyFull }, chain->name).size() == 4);
    CHECK_FALSE (edit::hasRoomForChain (project, nearlyFull, *chain));
    CHECK (edit::addEffectChain (project, { nearlyFull }, chain->name).isEmpty());

    // Every setting can be automated, except the notes set by hand.
    const auto choices = automation::choicesFor (project, track);
    const auto has = [&] (const juce::String& setting)
    {
        return std::any_of (choices.begin(), choices.end(), [&] (const auto& c) { return c.target == automation::Target::effect (pitch, setting); });
    };
    CHECK (has ("key"));
    CHECK (has ("speed"));
    CHECK_FALSE (has ("notes"));
    CHECK (automation::rangeOf (project, track, automation::Target::effect (pitch, "key")).has_value());
    CHECK_FALSE (automation::rangeOf (project, track, automation::Target::effect (pitch, "notes")).has_value());
    CHECK (automation::targetOfProperty (project, insert, "scale").second.isValid());
    CHECK_FALSE (automation::targetOfProperty (project, insert, "notes").second.isValid());
}
