// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// MIDI in the engine: notes from clips at exactly the right sample, playing live (with the
// sustain pedal), and no notes left hanging when playback stops or loops.

#include <cmath>
#include <map>

#include <catch2/catch_test_macros.hpp>

#include "devices/MidiKeyboards.h"
#include "dsp/FastMath.h"
#include "dsp/Instrument.h"
#include "engine/AudioEngine.h"
#include "engine/Recorder.h"
#include "engine/TimelineSync.h"
#include "model/ClipEdits.h"
#include "model/EditCommands.h"
#include "model/MidiClips.h"
#include "model/Mixer.h"
#include "model/Recording.h"
#include "model/TimelineEdits.h"

using namespace aether;

namespace
{
    constexpr double rate = 48000.0;
    constexpr Tick q = ticksPerQuarter;   // 24000 samples at 120 BPM

    struct Fixture
    {
        Fixture()
        {
            keys = edit::addTrack (project, TrackKind::midi, -1, true, "Keys").getId();

            // These tests were written for the starter synth's timings (it has no reverb tail);
            // the Synth has its own tests (SynthTests.cpp).
            edit::setInstrumentType (project, keys, "synth", "Electric piano");
            engine.prepare (rate, 256);
        }

        void update (const juce::String& focused = {})
        {
            engine.setTimeline (buildTimelineSnapshot (project, rate, {}, &resources, focused));
        }

        std::vector<float> render (int total)
        {
            std::vector<float> out;
            std::vector<float> l (256), r (256);

            for (int done = 0; done < total; done += 256)
            {
                std::fill (l.begin(), l.end(), 0.0f);
                float* outputs[] = { l.data(), r.data() };
                engine.process (nullptr, 0, outputs, 2, 256);
                engine.collectGarbage();
                out.insert (out.end(), l.begin(), l.end());
            }

            return out;
        }

        static float loudest (const std::vector<float>& v, size_t from, size_t to)
        {
            float m = 0.0f;
            for (auto i = from; i < std::min (to, v.size()); ++i)
                m = std::max (m, std::abs (v[i]));
            return m;
        }

        Project project;
        juce::String keys;
        AudioEngine engine;
        MixerResources resources;
    };
}

TEST_CASE ("Notes in a MIDI clip sound from exactly their sample", "[midi][engine]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    edit::addMidiClip (f.project, f.keys, "x", 0, 4 * q, { { 69, 100, q, q / 2 } });   // A4 on beat 2, an eighth note
    f.update();
    f.engine.play();

    const auto out = f.render (48000);
    CHECK (Fixture::loudest (out, 0, 24000) == 0.0f);          // silent until the note
    CHECK (Fixture::loudest (out, 24000, 24010) > 0.0f);       // sounding straight away
    CHECK (Fixture::loudest (out, 24000, 36000) > 0.01f);
    CHECK (Fixture::loudest (out, 44000, 48000) == 0.0f);      // over (an eighth = 12000 samples, then the release)
}

TEST_CASE ("Every preset makes a sound", "[midi][engine]")
{
    const auto* synth = dsp::findEffectType ("synth");
    REQUIRE (synth != nullptr);

    for (const auto& preset : synth->presets)
    {
        INFO (preset.name);
        Fixture f;
        edit::setInstrumentPreset (f.project, f.keys, preset.name);
        edit::addMidiClip (f.project, f.keys, "x", 0, 4 * q, { { 48, 100, 0, q }, { 72, 60, 0, q } });
        f.update();
        f.engine.play();
        const auto out = f.render (24000);
        CHECK (Fixture::loudest (out, 0, 24000) > 0.01f);
        CHECK (Fixture::loudest (out, 0, 24000) < 1.0f);   // and not too loud
        for (const auto v : out)
            REQUIRE (std::isfinite (v));
    }
}

TEST_CASE ("Playing live: the selected MIDI track plays, with the sustain pedal", "[midi][engine][live]")
{
    Fixture f;
    f.update();
    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    CHECK (Fixture::loudest (f.render (2048), 0, 2048) == 0.0f);   // not selected, armed or monitoring: silent

    f.update (f.keys);   // the track is selected
    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    CHECK (Fixture::loudest (f.render (4096), 0, 4096) > 0.01f);

    // With the pedal down, letting go of the key keeps it sounding...
    f.engine.sendLiveMidi (juce::MidiMessage::controllerEvent (1, 64, 127));
    f.engine.sendLiveMidi (juce::MidiMessage::noteOff (1, 60));
    auto out = f.render (24000);
    CHECK (Fixture::loudest (out, 20000, 24000) > 0.001f);

    // ...until the pedal comes up.
    f.engine.sendLiveMidi (juce::MidiMessage::controllerEvent (1, 64, 0));
    out = f.render (48000);
    CHECK (Fixture::loudest (out, 40000, 48000) == 0.0f);

    // Armed tracks play too, selected or not.
    edit::setArmed (f.project, { f.keys }, true);
    f.update();
    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 90));
    CHECK (Fixture::loudest (f.render (4096), 0, 4096) > 0.01f);
}

TEST_CASE ("What's held when another track is selected is still let go", "[midi][engine][live]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");   // sounds for as long as it's held
    const auto other = edit::addTrack (f.project, TrackKind::midi, -1, true, "Other").getId();
    edit::setInstrumentType (f.project, other, "synth", "Organ");
    edit::setVolume (f.project, other, mixer::silentDb);   // so anything heard is from "Keys"
    f.update (f.keys);

    auto send = [&f] (const juce::MidiMessage& m)   { f.engine.sendLiveMidi (m); };
    auto stillSounds = [&f] { return Fixture::loudest (f.render (24000), 19200, 24000) > 1.0e-4f; };
    const auto on = juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100);
    const auto off = juce::MidiMessage::noteOff (1, 60);
    const auto pedalDown = juce::MidiMessage::controllerEvent (1, 64, 127);
    const auto pedalUp = juce::MidiMessage::controllerEvent (1, 64, 0);

    // A key.
    send (on);
    CHECK (stillSounds());
    f.update (other);
    CHECK (stillSounds());   // it's still down
    send (off);
    CHECK_FALSE (stillSounds());

    // The pedal (its key is let go before, or after).
    f.update (f.keys);
    send (pedalDown);
    send (on);
    send (off);
    CHECK (stillSounds());
    f.update (other);
    CHECK (stillSounds());
    send (pedalUp);
    CHECK_FALSE (stillSounds());

    // From then on, the first track doesn't hear the keyboard...
    send (pedalDown);
    send (on);
    CHECK_FALSE (stillSounds());
    send (off);
    send (pedalUp);

    // ...and its pedal isn't stuck down.
    f.update (f.keys);
    send (on);
    CHECK (stillSounds());
    send (off);
    CHECK_FALSE (stillSounds());
}

TEST_CASE ("The pitch wheel goes back to the middle on the track it was bending", "[midi][engine][live]")
{
    // The same note, before and after bending while another track is selected.
    auto notes = [] (bool bend)
    {
        Fixture f;
        const auto other = edit::addTrack (f.project, TrackKind::midi, -1, true, "Other").getId();
        edit::setVolume (f.project, other, mixer::silentDb);
        f.update (f.keys);

        if (bend)
            f.engine.sendLiveMidi (juce::MidiMessage::pitchWheel (1, 16383));

        f.render (4800);
        f.update (other);

        if (bend)
        {
            f.engine.sendLiveMidi (juce::MidiMessage::pitchWheel (1, 12000));
            f.render (4800);
            f.engine.sendLiveMidi (juce::MidiMessage::pitchWheel (1, 8192));
            f.render (4800);
            f.engine.sendLiveMidi (juce::MidiMessage::pitchWheel (1, 0));   // from here on, only the other track bends
        }

        f.render (4800);
        f.engine.sendPreviewNote (f.keys, 60, 100, true);
        return f.render (24000);
    };

    auto crossings = [] (const std::vector<float>& v)
    {
        int n = 0;
        for (size_t i = 4801; i < v.size(); ++i)
            n += v[i - 1] <= 0.0f && v[i] > 0.0f ? 1 : 0;
        return n;
    };

    const auto plain = crossings (notes (false));
    REQUIRE (plain > 50);
    CHECK (std::abs (crossings (notes (true)) - plain) <= 1);
}

TEST_CASE ("All notes can be released, however they were started", "[midi][engine][live]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    f.update (f.keys);
    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    f.engine.sendLiveMidi (juce::MidiMessage::controllerEvent (1, 64, 127));
    f.engine.sendPreviewNote (f.keys, 67, 100, true);
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) > 0.01f);

    f.engine.releaseAllNotes();   // (Stop, pressed when already stopped)
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) < 1.0e-4f);

    // The next note plays as usual, and stops when it's let go.
    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 100));
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) > 0.01f);
    f.engine.sendLiveMidi (juce::MidiMessage::noteOff (1, 62));
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) < 1.0e-4f);
}

TEST_CASE ("A keyboard's \"all notes off\" doesn't lift the pedal", "[midi][engine][live]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    f.update (f.keys);
    using Message = juce::MidiMessage;

    f.engine.sendLiveMidi (Message::noteOn (1, 60, (juce::uint8) 100));
    f.engine.sendLiveMidi (Message::controllerEvent (1, 64, 127));
    f.engine.sendLiveMidi (Message::allNotesOff (1));   // (some send it whenever the last key comes up)
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) > 0.01f);

    SECTION ("the pedal ends the note")
    {
        f.engine.sendLiveMidi (Message::controllerEvent (1, 64, 0));
    }
    SECTION ("the pedal ends the note, also when another track is played by then")
    {
        f.update();
        f.engine.sendLiveMidi (Message::controllerEvent (1, 64, 0));
    }
    SECTION ("a keyboard that's gone (unplugged, or turned off) holds nothing any more")
    {
        f.engine.releaseLiveNotes();
    }

    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) < 1.0e-4f);

    // The next note plays as usual, and stops when it's let go.
    f.update (f.keys);
    f.engine.sendLiveMidi (Message::noteOn (1, 62, (juce::uint8) 100));
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) > 0.01f);
    f.engine.sendLiveMidi (Message::noteOff (1, 62));
    CHECK (Fixture::loudest (f.render (24000), 19200, 24000) < 1.0e-4f);
}

TEST_CASE ("Stopping playback doesn't leave notes hanging", "[midi][engine]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    edit::addMidiClip (f.project, f.keys, "x", 0, 16 * q, { { 60, 100, 0, 16 * q } });   // four bars long
    f.update();
    f.engine.play();
    CHECK (Fixture::loudest (f.render (24000), 12000, 24000) > 0.01f);

    f.engine.stop();
    const auto out = f.render (24000);
    CHECK (Fixture::loudest (out, 12000, 24000) == 0.0f);
}

TEST_CASE ("Looping releases notes at the jump and plays them again", "[midi][engine][loop]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    edit::addMidiClip (f.project, f.keys, "x", 0, 8 * q, { { 60, 100, 0, q / 2 }, { 67, 100, q, 7 * q } });   // a long G
    edit::setLoopRange (f.project, 0, 2 * q);
    edit::setLoopEnabled (f.project, true);
    f.update();
    f.engine.play();

    // Three times round a two-beat loop: the C plays at the start of every pass, and the long G
    // is cut at each jump instead of piling up.
    const auto out = f.render (3 * 48000);
    for (int pass = 0; pass < 3; ++pass)
        CHECK (Fixture::loudest (out, (size_t) (pass * 48000), (size_t) (pass * 48000 + 1000)) > 0.01f);

    CHECK (Fixture::loudest (out, 0, out.size()) < 1.0f);   // the G doesn't pile up into a roar
}

TEST_CASE ("The synth steals the quietest voice when all sixteen are busy", "[midi][synth]")
{
    auto synth = dsp::createInstrument ("synth");
    synth->prepare (rate, 512);
    dsp::EffectParameterValues p {};
    const auto* type = dsp::findEffectType ("synth");
    for (size_t i = 0; i < type->parameters.size(); ++i)
        p[i] = type->presets[0].values[i];

    std::vector<dsp::NoteEvent> events;
    for (int n = 0; n < 20; ++n)
    {
        dsp::NoteEvent e;
        e.pitch = (std::uint8_t) (40 + n);
        e.offset = n;
        events.push_back (e);
    }

    std::vector<float> l (512), r (512);
    synth->process (l.data(), r.data(), 512, p, events.data(), (int) events.size());
    CHECK (synth->getNumSounding() == 16);

    dsp::NoteEvent off;
    off.type = dsp::NoteEvent::Type::allNotesOff;
    for (int i = 0; i < 200; ++i)
        synth->process (l.data(), r.data(), 512, p, i == 0 ? &off : nullptr, i == 0 ? 1 : 0);
    CHECK (synth->getNumSounding() == 0);
}

//==============================================================================
TEST_CASE ("Recorded MIDI lands where it was played, corrected for latency", "[midi][recording]")
{
    recording::Facts f;
    f.startSample = 48000;
    f.lengthInSamples = 48000;
    f.latencySamples = 100;

    const auto placed = recording::placeMidi (f, { { 60, 100, 1100, 2000 } }, rate);
    REQUIRE (placed.has_value());
    CHECK (placed->timelineStart == 48000);
    CHECK (placed->duration == 48000);
    REQUIRE (placed->notes.size() == 1);
    CHECK (placed->notes[0] == NoteData { 60, 100, 1000, 2000 });

    // Nothing played: no clip.
    CHECK_FALSE (recording::placeMidi (f, {}, rate).has_value());
}

TEST_CASE ("A note played a little ahead of the start of a recording is kept", "[midi][recording]")
{
    using Notes = std::vector<NoteData>;
    recording::Facts f;
    auto place = [&f] (const Notes& notes)
    {
        const auto placed = recording::placeMidi (f, notes, rate);
        return placed.has_value() ? placed->notes : Notes {};
    };

    // From the second second on; what you play along to is heard 10 ms (480 samples) late.
    f.startSample = 48000;
    f.lengthInSamples = 96000;
    f.latencySamples = 480;

    // 10 ms ahead of the click you hear, and 40 ms: at the start, ending where it was let go.
    CHECK (place ({ { 60, 100, 0, 24000 } }) == Notes { { 60, 100, 0, 23520 } });
    CHECK (place ({ { 60, 100, -1440, 24000 } }) == Notes { { 60, 100, 0, 22080 } });

    // A drum pad, already let go by the start: kept as it was.
    CHECK (place ({ { 38, 100, -960, 480 } }) == Notes { { 38, 100, 0, 480 } });

    // Notes from the count-in that are over by the start (or nearly) aren't part of the recording;
    // one that is held on sounds from its start.
    CHECK (place ({ { 60, 100, -24000, 23000 } }).empty());
    CHECK (place ({ { 60, 100, -24000, 28000 } }).empty());
    CHECK (place ({ { 60, 100, -24000, 72480 } }) == Notes { { 60, 100, 0, 48000 } });

    // Punched in: the same at the punch point.
    f = {};
    f.punch = true;
    f.loopStart = 48000;
    f.loopEnd = 96000;
    f.lengthInSamples = 144000;
    CHECK (place ({ { 60, 100, 47000, 12000 } }) == Notes { { 60, 100, 0, 11000 } });

    // In a loop, played just ahead of the next pass and held into it: at that pass's start (also
    // if only the delay correction takes it before the end). A short one stays where it was played.
    f = {};
    f.loopEnabled = true;
    f.loopEnd = 96000;
    f.lengthInSamples = 288000;
    f.latencySamples = 480;
    CHECK (place ({ { 60, 100, 95520, 24000 } }) == Notes { { 60, 100, 0, 23040 } });
    CHECK (place ({ { 60, 100, 96240, 24000 } }) == Notes { { 60, 100, 0, 23760 } });
    CHECK (place ({ { 60, 100, 96240, 200 } }) == Notes { { 60, 100, 95760, 200 } });

    // Recording started in the middle of the loop, with a key held since long before: from there on.
    f.startSample = 48000;
    f.latencySamples = 0;
    CHECK (place ({ { 60, 100, -480000, 504000 } }) == Notes { { 60, 100, 48000, 24000 } });
}

TEST_CASE ("MIDI played outside the punch region is kept, out of sight", "[midi][recording][punch]")
{
    recording::Facts f;
    f.punch = true;
    f.loopStart = 48000;   // a second long
    f.loopEnd = 96000;
    f.lengthInSamples = 144000;

    const std::vector<NoteData> before { { 60, 100, 1000, 12000 }, { 61, 100, 40000, 10000 } };
    const std::vector<NoteData> after { { 70, 100, 100000, 5000 } };

    auto all = before;
    all.push_back ({ 62, 100, 30000, 40000 });   // held from before the region until inside it
    all.push_back ({ 63, 100, 60000, 1000 });    // inside
    all.push_back ({ 64, 100, 90000, 20000 });   // held from inside it until after
    all.push_back (after[0]);

    const auto placed = recording::placeMidi (f, all, rate);
    REQUIRE (placed.has_value());
    CHECK (placed->timelineStart == 48000);
    CHECK (placed->duration == 48000);
    CHECK (placed->notes == std::vector<NoteData> { { 60, 100, -47000, 12000 },
                                                    { 62, 100, -18000, 18000 },   // up to the punch-in...
                                                    { 61, 100, -8000, 10000 },
                                                    { 62, 100, 0, 22000 },        // ...and from there on
                                                    { 63, 100, 12000, 1000 },
                                                    { 64, 100, 42000, 20000 },
                                                    { 70, 100, 52000, 5000 } });

    // Nothing inside the region: no clip there.
    CHECK_FALSE (recording::placeMidi (f, before, rate).has_value());
    CHECK_FALSE (recording::placeMidi (f, after, rate).has_value());
}

TEST_CASE ("Loop recording MIDI layers every pass into one clip", "[midi][recording][loop]")
{
    recording::Facts f;
    f.loopEnabled = true;
    f.loopStart = 24000;
    f.loopEnd = 48000;
    f.startSample = 0;
    f.lengthInSamples = 96000;

    // Played at the same point of the loop in two passes, and once near its start.
    const auto placed = recording::placeMidi (f, { { 60, 100, 30000, 1000 }, { 64, 100, 54000, 1000 }, { 67, 100, 74000, 30000 } }, rate);
    REQUIRE (placed.has_value());
    CHECK (placed->timelineStart == 24000);
    CHECK (placed->duration == 24000);
    REQUIRE (placed->notes.size() == 3);
    CHECK (placed->notes[0].start == 2000);
    CHECK (placed->notes[1].start == 6000);
    CHECK (placed->notes[2].start == 6000);
    CHECK (placed->notes[0].length == 22000);   // the long note stops at the loop end
}

TEST_CASE ("Recording MIDI from a keyboard makes a MIDI clip", "[midi][recording]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;   // the audio file cache needs JUCE's message thread
    Fixture f;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("aether-midi-rec-" + juce::Uuid().toString());
    folder.createDirectory();
    const ProjectLocation location (folder.getChildFile ("Song.aether"));

    AudioFileCache cache;
    TimelineSync sync (f.project, f.engine, cache, [location] { return location; });
    Recorder recorder (f.project, f.engine, sync, [location] { return location; }, [] { return 0; }, [] { return 0; }, [] { return 0; });
    edit::setArmed (f.project, { f.keys }, true);

    juce::StringArray clipIds;
    recorder.onFinished = [&] (const juce::StringArray& ids) { clipIds = ids; };
    REQUIRE (recorder.start().isEmpty());

    std::vector<float> l (256), r (256);
    float* outputs[] = { l.data(), r.data() };

    for (int block = 0; block < 200; ++block)
    {
        // The keyboard: a note from block 75 (0.4 s) to block 150 (0.8 s).
        if (block == 75)  f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 62, (juce::uint8) 80));
        if (block == 150) f.engine.sendLiveMidi (juce::MidiMessage::noteOff (1, 62));

        f.engine.process (nullptr, 0, outputs, 2, 256);
        f.engine.collectGarbage();

        if (block % 20 == 0)
            recorder.poll();
    }

    recorder.stop();
    f.engine.process (nullptr, 0, outputs, 2, 256);
    recorder.poll();

    REQUIRE (clipIds.size() == 1);
    const auto clip = clips::findClip (f.project, clipIds[0]);
    REQUIRE (clip.isMidi());
    CHECK (clip.getStart() == 0);
    const auto notes = midi::audibleNotes (clip);
    REQUIRE (notes.size() == 1);
    CHECK (notes[0] == NoteData { 62, 80, 4 * q / 5, 4 * q / 5 });   // 0.4 s = 0.8 beats at 120 BPM, for 0.8 beats

    // No audio files for a MIDI recording.
    CHECK (folder.getChildFile ("Audio").findChildFiles (juce::File::findFiles, false).isEmpty());
    folder.deleteRecursively();
}

TEST_CASE ("What's held when a recording starts is recorded from its start", "[midi][recording]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;   // the audio file cache needs JUCE's message thread
    Fixture f;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("aether-midi-early-" + juce::Uuid().toString());
    folder.createDirectory();
    const ProjectLocation location (folder.getChildFile ("Song.aether"));

    AudioFileCache cache;
    TimelineSync sync (f.project, f.engine, cache, [location] { return location; });
    Recorder recorder (f.project, f.engine, sync, [location] { return location; }, [] { return 0; }, [] { return 0; }, [] { return 0; });
    edit::setArmed (f.project, { f.keys }, true);
    sync.flush();

    juce::StringArray clipIds;
    recorder.onFinished = [&] (const juce::StringArray& ids) { clipIds = ids; };

    std::vector<float> l (256), r (256);
    float* outputs[] = { l.data(), r.data() };
    using Message = juce::MidiMessage;

    // Plays blocks of 256 samples, with each message at the start of its block.
    auto play = [&] (int blocks, const std::multimap<int, Message>& messages)
    {
        for (int block = 0; block < blocks; ++block)
        {
            const auto [from, to] = messages.equal_range (block);
            for (auto m = from; m != to; ++m)
                f.engine.sendLiveMidi (m->second);

            f.engine.process (nullptr, 0, outputs, 2, 256);
            f.engine.collectGarbage();
            recorder.poll();
        }
    };

    auto finish = [&]
    {
        recorder.stop();
        play (1, {});
        REQUIRE (clipIds.size() == 1);
        return clips::findClip (f.project, clipIds[0]);
    };

    // With a bar of count-in (375 blocks at 120 BPM): the pedal goes down during it, and a chord
    // is played 53 ms before beat one. A note tried out earlier isn't part of the recording.
    f.engine.setCountInBars (1);
    REQUIRE (recorder.start().isEmpty());
    play (600, { { 100, Message::noteOn (1, 72, (juce::uint8) 90) },
                 { 110, Message::noteOff (1, 72) },
                 { 300, Message::controllerEvent (1, 64, 127) },
                 { 365, Message::noteOn (1, 60, (juce::uint8) 100) },
                 { 365, Message::noteOn (1, 64, (juce::uint8) 80) },
                 { 400, Message::noteOff (1, 60) },
                 { 400, Message::noteOff (1, 64) },
                 { 450, Message::controllerEvent (1, 64, 0) } });   // 0.4 s into the recording: 0.8 beats
    auto clip = finish();
    CHECK (clip.getStart() == 0);
    CHECK (midi::audibleNotes (clip) == std::vector<NoteData> { { 60, 100, 0, 4 * q / 5 }, { 64, 80, 0, 4 * q / 5 } });

    // A drum pad hit (and let go) just before beat one, and the pedal only after it: a short note.
    f.engine.locate (0);
    REQUIRE (recorder.start().isEmpty());
    play (600, { { 360, Message::noteOn (1, 38, (juce::uint8) 110) },
                 { 362, Message::noteOff (1, 38) },
                 { 370, Message::controllerEvent (1, 64, 127) },
                 { 500, Message::controllerEvent (1, 64, 0) } });
    clip = finish();
    REQUIRE (midi::audibleNotes (clip).size() == 1);
    CHECK (midi::audibleNotes (clip)[0].start == 0);
    CHECK (std::abs (midi::audibleNotes (clip)[0].length - 512 * q / 24000) <= 1);

    // Starting to record while the song plays, with a chord already held.
    f.engine.setCountInBars (0);
    f.engine.locate (0);
    f.engine.play();
    play (100, { { 0, Message::noteOn (1, 67, (juce::uint8) 70) } });
    REQUIRE (recorder.start().isEmpty());
    play (100, { { 75, Message::noteOff (1, 67) } });
    clip = finish();
    const auto notes = midi::audibleNotes (clip);
    REQUIRE (notes.size() == 1);
    CHECK (notes[0].pitch == 67);
    CHECK (notes[0].start == 0);
    CHECK (notes[0].length == 4 * q / 5);

    folder.deleteRecursively();
}

TEST_CASE ("What was silenced or unplugged doesn't come back in the next recording", "[midi][recording]")
{
    using Message = juce::MidiMessage;

    auto recordAWhile = [] (Fixture& f, midi::NoteCollector& collector)
    {
        auto timeline = buildTimelineSnapshot (f.project, rate, {}, &f.resources, f.keys);
        timeline->recordRing = std::make_shared<RecordingRing> (std::vector<int> {}, 1024);
        f.engine.setTimeline (std::move (timeline));
        f.engine.record();
        f.render (256 * 100);

        for (RecordedMidiMessage m; f.engine.takeRecordedMidi (m);)
            collector.add (m.index, Message (m.data, m.size));
    };

    auto hold = [] (Fixture& f)
    {
        f.engine.sendLiveMidi (Message::noteOn (1, 60, (juce::uint8) 100));
        f.engine.sendLiveMidi (Message::controllerEvent (1, 64, 127));
        f.render (48128);
    };

    midi::NoteCollector collector;
    Fixture f;
    f.update (f.keys);
    hold (f);

    SECTION ("held on: recorded")
    {
        recordAWhile (f, collector);
        CHECK (collector.finish (25600).size() == 1);
    }
    SECTION ("ended by Stop")
    {
        f.engine.releaseAllNotes();
        recordAWhile (f, collector);
        CHECK (collector.finish (25600).empty());
    }
    SECTION ("the keyboard was unplugged")
    {
        f.engine.releaseLiveNotes();
        f.render (256);
        recordAWhile (f, collector);
        CHECK (collector.finish (25600).empty());
    }
    SECTION ("the keyboard is unplugged while recording: its notes end there")
    {
        recordAWhile (f, collector);
        f.engine.releaseLiveNotes();
        f.render (256);
        f.engine.sendLiveMidi (Message::noteOn (1, 64, (juce::uint8) 80));
        f.render (2560);
        f.engine.sendLiveMidi (Message::noteOff (1, 64));
        f.render (2560);

        for (RecordedMidiMessage m; f.engine.takeRecordedMidi (m);)
            collector.add (m.index, Message (m.data, m.size));

        const auto notes = collector.finish (48000);
        REQUIRE (notes.size() == 2);
        CHECK (notes[0] == NoteData { 60, 100, -48128, 48128 + 25600 });
        CHECK (notes[1] == NoteData { 64, 80, 25856, 2560 });   // the pedal isn't down any more
    }
}

TEST_CASE ("The keyboard touch setting changes keyboard notes as heard and as recorded", "[midi][recording][keyboard]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;   // the audio file cache needs JUCE's message thread
    Fixture f;
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("aether-midi-touch-" + juce::Uuid().toString());
    folder.createDirectory();
    const ProjectLocation location (folder.getChildFile ("Song.aether"));

    AudioFileCache cache;
    TimelineSync sync (f.project, f.engine, cache, [location] { return location; });
    Recorder recorder (f.project, f.engine, sync, [location] { return location; }, [] { return 0; }, [] { return 0; }, [] { return 0; });
    edit::setArmed (f.project, { f.keys }, true);

    juce::StringArray clipIds;
    recorder.onFinished = [&] (const juce::StringArray& ids) { clipIds = ids; };
    REQUIRE (recorder.start().isEmpty());

    f.engine.setKeyboardTouch ((int) midikeyboards::Touch::light);
    std::vector<float> l (256), r (256);
    float* outputs[] = { l.data(), r.data() };

    for (int block = 0; block < 200; ++block)
    {
        // A MIDI keyboard plays softly (velocity 50); the on-screen keyboard plays 50 too.
        if (block == 40)  f.engine.handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOn (1, 62, (juce::uint8) 50));
        if (block == 80)  f.engine.handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOff (1, 62));
        if (block == 120) f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 50));
        if (block == 160) f.engine.sendLiveMidi (juce::MidiMessage::noteOff (1, 64));

        f.engine.process (nullptr, 0, outputs, 2, 256);
        f.engine.collectGarbage();

        if (block % 20 == 0)
            recorder.poll();
    }

    recorder.stop();
    f.engine.process (nullptr, 0, outputs, 2, 256);
    recorder.poll();

    REQUIRE (clipIds.size() == 1);
    const auto notes = midi::audibleNotes (clips::findClip (f.project, clipIds[0]));
    REQUIRE (notes.size() == 2);

    // The keyboard's soft note came out (and was recorded) louder; the on-screen keyboard's as played.
    CHECK (notes[0].pitch == 62);
    CHECK (notes[0].velocity == midikeyboards::applyTouch (50, midikeyboards::Touch::light));
    CHECK (notes[0].velocity > 50);
    CHECK (notes[1].pitch == 64);
    CHECK (notes[1].velocity == 50);

    folder.deleteRecursively();
}

TEST_CASE ("The synth's fast sine matches std::sin", "[dsp][synth]")
{
    double worst = 0.0;

    for (double x = -3.0; x <= 3.0; x += 0.000123)
        worst = std::max (worst, std::abs (dsp::sin2pi (x) - std::sin (x * juce::MathConstants<double>::twoPi)));

    CHECK (worst < 1.0e-7);
    CHECK (dsp::sin2pi (0.0) == 0.0);
    CHECK (std::abs (dsp::sin2pi (0.25) - 1.0) < 1.0e-7);
    CHECK (std::abs (dsp::sin2pi (-0.25) + 1.0) < 1.0e-7);
}

TEST_CASE ("A previewed note plays only on its own track, and isn't recorded", "[midi][engine][preview]")
{
    Fixture f;
    const auto other = edit::addTrack (f.project, TrackKind::midi, -1, true, "Other").getId();
    edit::setInstrumentType (f.project, other, "synth", "Electric piano");
    edit::setArmed (f.project, { other }, true);   // armed: would pick up live notes
    edit::setVolume (f.project, other, mixer::silentDb);   // so anything heard is from "Keys"
    f.update (other);

    f.engine.sendPreviewNote (f.keys, 60, 100, true);
    const auto playing = f.render (4800);
    CHECK (Fixture::loudest (playing, 0, 4800) > 0.01f);

    f.engine.sendPreviewNote (f.keys, 60, 100, false);
    const auto released = f.render (48000);
    CHECK (Fixture::loudest (released, 40000, 48000) < 1.0e-4f);   // the note was let go

    // On a track with no such id, nothing happens; and nothing is left for MIDI recording.
    f.engine.sendPreviewNote ("no such track", 60, 100, true);
    CHECK (Fixture::loudest (f.render (4800), 0, 4800) < 1.0e-4f);

    RecordedMidiMessage recorded;
    CHECK_FALSE (f.engine.takeRecordedMidi (recorded));
}

TEST_CASE ("MIDI clip fades are in musical time and stay inside the clip", "[midi][fades]")
{
    Project project;
    const auto track = edit::addTrack (project, TrackKind::midi).getId();
    const auto clipId = edit::addMidiClip (project, track, "Pad", 0, 8 * q, { { 60, 100, 0, 8 * q } });

    REQUIRE (edit::setClipFades (project, clipId, 2 * q, 3 * q));
    auto clip = clips::findClip (project, clipId);
    CHECK (clip.getFadeIn() == 2 * q);
    CHECK (clip.getFadeOut() == 3 * q);
    CHECK (clip.getFadeSpan() == 8 * q);

    // Never more than the clip.
    edit::setClipFades (project, clipId, 20 * q, 20 * q);
    clip = clips::findClip (project, clipId);
    CHECK (clip.getFadeIn() + clip.getFadeOut() <= 8 * q);
    edit::setClipFades (project, clipId, 2 * q, 3 * q);

    // Split: the fade-in stays on the left part, the fade-out on the right.
    const auto rightId = edit::splitClip (project, clipId, 4 * q);
    REQUIRE (rightId.isNotEmpty());
    CHECK (clips::findClip (project, clipId).getFadeIn() == 2 * q);
    CHECK (clips::findClip (project, clipId).getFadeOut() == 0);
    CHECK (clips::findClip (project, rightId).getFadeIn() == 0);
    CHECK (clips::findClip (project, rightId).getFadeOut() == 3 * q);

    // Trimmed shorter than its fade, the fade shrinks with it.
    edit::trimClipEnd (project, rightId, 4 * q + q);
    CHECK (clips::findClip (project, rightId).getFadeOut() <= q);

    // A clip without fades doesn't get fade settings by being trimmed.
    const auto plain = edit::addMidiClip (project, track, "Plain", 16 * q, 4 * q, {});
    edit::trimClipEnd (project, plain, 18 * q);
    CHECK_FALSE (clips::findClip (project, plain).getState().hasProperty (ids::fadeIn));
}

TEST_CASE ("A MIDI clip fades its instrument in and out, and its tails stay faded", "[midi][fades][engine]")
{
    const auto levels = [] (Fixture& f, int seconds)
    {
        // The loudest moment of each tenth of a second.
        const auto out = f.render (48000 * seconds);
        std::vector<float> each;
        for (size_t from = 0; from + 4800 <= out.size(); from += 4800)
            each.push_back (Fixture::loudest (out, from, from + 4800));
        return each;
    };

    // An organ chord held for two bars (4 seconds at 120 BPM), fading in over the first beat
    // (half a second) and out over the second bar (2 to 4 seconds).
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    const auto clipId = edit::addMidiClip (f.project, f.keys, "Chord", 0, 8 * q, { { 60, 100, 0, 8 * q }, { 64, 100, 0, 8 * q } });
    REQUIRE (edit::setClipFades (f.project, clipId, q, 4 * q));
    f.update();
    f.engine.play();
    const auto faded = levels (f, 6);

    // The same without fades, to compare.
    Fixture g;
    edit::setInstrumentPreset (g.project, g.keys, "Organ");
    edit::addMidiClip (g.project, g.keys, "Chord", 0, 8 * q, { { 60, 100, 0, 8 * q }, { 64, 100, 0, 8 * q } });
    g.update();
    g.engine.play();
    const auto plain = levels (g, 6);

    // Fading in over the first half second: quieter at first, then as loud.
    CHECK (faded[0] < 0.5f * plain[0]);
    CHECK (faded[2] > faded[0]);
    CHECK (std::abs (faded[10] - plain[10]) < 0.05f * plain[10]);

    // Fading out from 2 to 4 seconds: falling, and nothing left at the end.
    CHECK (std::abs (faded[19] - plain[19]) < 0.05f * plain[19]);
    CHECK (faded[25] < plain[25]);
    CHECK (faded[33] < faded[25]);
    CHECK (faded[39] < 0.05f * plain[39]);

    // After the clip (4 seconds on), the release that the plain one still has is silent.
    CHECK (plain[40] > 0.0f);
    CHECK (faded[40] < 1.0e-3f);
    CHECK (faded[45] < 1.0e-4f);
}

TEST_CASE ("Playing live after a faded-out clip is heard", "[midi][fades][engine][live]")
{
    Fixture f;
    edit::setInstrumentPreset (f.project, f.keys, "Organ");
    const auto clipId = edit::addMidiClip (f.project, f.keys, "Chord", 0, 4 * q, { { 60, 100, 0, 4 * q } });
    edit::setClipFades (f.project, clipId, 0, 2 * q);
    f.update (f.keys);   // the selected track plays what's played live
    f.engine.play();
    f.render (96000 + 4800);   // past the clip's end (2 seconds): in the silence after its fade-out

    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100));
    const auto out = f.render (9600);
    CHECK (Fixture::loudest (out, 2400, 9600) > 0.01f);

    // And when stopped, fades don't apply at all.
    f.engine.stop();
    f.render (48000);
    f.engine.sendLiveMidi (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100));
    CHECK (Fixture::loudest (f.render (9600), 2400, 9600) > 0.01f);
}
