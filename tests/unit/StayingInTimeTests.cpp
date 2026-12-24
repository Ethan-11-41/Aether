// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// Effects that listen ahead (pitch correction, the limiter) give their sound back a moment later.
// The engine makes up for it: whatever a track goes through, everything is heard at its own time,
// to the sample (docs/ARCHITECTURE.md, "Staying in time"). Most tests play the same song twice,
// with such effects and without, and compare the sound.

#include <algorithm>
#include <cmath>
#include <map>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "dsp/Dynamics.h"
#include "dsp/PitchCorrection.h"
#include "engine/AudioEngine.h"
#include "engine/Exporter.h"
#include "engine/Recorder.h"
#include "engine/SteadyDelay.h"
#include "engine/TimelineSync.h"
#include "io/AudioImport.h"
#include "model/Automation.h"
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
    constexpr int listening = 864;        // how far ahead pitch correction listens (18 ms)...
    constexpr int limiting = 72;          // ...and the limiter (1.5 ms)

    /** Noise: every moment sounds different, so being out by a single sample shows. */
    float noise (int seed, int i)
    {
        auto x = (std::uint32_t) (i + 1) * 2654435761u + (std::uint32_t) seed * 40503u;
        x ^= x >> 15; x *= 2246822519u; x ^= x >> 13; x *= 3266489917u; x ^= x >> 16;
        return ((float) (x >> 8) / 8388608.0f - 1.0f) * 0.05f;
    }

    std::shared_ptr<AudioData> makeAudio (int length, const std::function<float (int)>& sample)
    {
        auto data = std::make_shared<AudioData>();
        data->sampleRate = data->sourceRate = rate;
        data->samples.setSize (1, length);

        for (int i = 0; i < length; ++i)
            data->samples.setSample (0, i, sample (i));

        return data;
    }

    struct Song
    {
        /** A track with noise (or another sound) from the start, for 5 seconds. */
        juce::String addTrack (const juce::String& name, std::shared_ptr<AudioData> sound = nullptr)
        {
            const auto id = edit::addTrack (project, TrackKind::audio, -1, true, name).getId();
            const auto seed = ++sounds;
            files[name] = sound != nullptr ? sound : makeAudio (240000, [seed] (int i) { return noise (seed, i); });
            edit::addAudioClip (project, id, { name, name, rate, files[name]->samples.getNumSamples() }, 0);
            return id;
        }

        juce::String addBus (const juce::String& name)   { return edit::addTrack (project, TrackKind::bus, -1, true, name).getId(); }

        /** Pitch correction that doesn't change anything: it only listens ahead. */
        juce::String addListener (const juce::String& channel)
        {
            const auto id = edit::addInsert (project, channel, dsp::pitchcorrection::typeId);
            edit::setInsertParameter (project, id, "amount", 0.0f);
            return id;
        }

        juce::String addLimiter (const juce::String& channel)   { return edit::addInsert (project, channel, dsp::limiter::typeId); }

        std::unique_ptr<TimelineSnapshot> build (MixerResources* resources = nullptr) const
        {
            return buildTimelineSnapshot (project, rate, [this] (const juce::String& file)
            {
                const auto it = files.find (file);
                return it != files.end() ? it->second : nullptr;
            }, resources);
        }

        int lead() const   { return build()->longestLead; }

        Project project;
        std::map<juce::String, std::shared_ptr<AudioData>> files;
        int sounds = 0;
    };

    /** An engine playing a song. */
    struct Player
    {
        explicit Player (const Song& songToPlay, int blockSize = 256) : song (songToPlay), block (blockSize)
        {
            engine.prepare (rate, block);
            engine.setMetronomeLevelDb (-60.0f);
            update();
        }

        void update()
        {
            auto snapshot = song.build (&resources);
            if (adjust)
                adjust (*snapshot);
            engine.setTimeline (std::move (snapshot));
        }

        /** Plays on for so many samples, and returns the left side. */
        std::vector<float> render (int total, const std::function<float (int)>& microphone = {})
        {
            std::vector<float> out ((size_t) total), in ((size_t) block), l ((size_t) block), r ((size_t) block);

            for (int done = 0; done < total; done += block)
            {
                const auto n = std::min (block, total - done);
                for (int i = 0; i < n; ++i)
                    in[(size_t) i] = microphone ? microphone (heard + i) : 0.0f;

                const float* inputs[] = { in.data() };
                float* outputs[] = { l.data(), r.data() };
                engine.process (inputs, 1, outputs, 2, n);
                engine.collectGarbage();
                std::copy_n (l.begin(), n, out.begin() + done);
                heard += n;
            }

            return out;
        }

        const Song& song;
        std::function<void (TimelineSnapshot&)> adjust;
        int block, heard = 0;
        AudioEngine engine;
        MixerResources resources;
    };

    float loudest (const std::vector<float>& v, int from, int to)
    {
        auto m = 0.0f;
        for (int i = std::max (0, from); i < std::min (to, (int) v.size()); ++i)
            m = std::max (m, std::abs (v[(size_t) i]));
        return m;
    }

    /** The greatest difference between two sounds, one starting `later` samples later. */
    float difference (const std::vector<float>& later, int by, const std::vector<float>& sound, int from = 0)
    {
        auto m = 0.0f;
        for (int i = from; i < (int) sound.size() && i + by < (int) later.size(); ++i)
            m = std::max (m, std::abs (later[(size_t) (i + by)] - sound[(size_t) i]));
        return m;
    }

    /** A song that goes every way through the mixer, with effects that listen ahead all over it,
        or without them. */
    std::unique_ptr<Song> everyWay (bool withEffects)
    {
        auto song = std::make_unique<Song>();
        auto& project = song->project;
        const auto plain = song->addTrack ("plain"), voice = song->addTrack ("voice"), choir = song->addTrack ("choir"),
                   sending = song->addTrack ("sending"), early = song->addTrack ("early");
        const auto group = song->addBus ("group"), space = song->addBus ("space"), dry = song->addBus ("dry");
        juce::ignoreUnused (plain);

        edit::setOutput (project, { choir }, group);
        edit::setSendLevel (project, edit::addSend (project, sending, space), -3.0);
        edit::setSendLevel (project, edit::addSend (project, sending, dry), -6.0);
        const auto before = edit::addSend (project, early, group);
        edit::setSendPreFader (project, before, true);
        edit::setVolume (project, early, -9.0);
        edit::setPan (project, voice, 0.3);

        if (withEffects)
        {
            song->addListener (voice);
            song->addListener (choir);
            song->addListener (choir);
            song->addLimiter (group);
            song->addListener (space);
            song->addLimiter (mixer::masterId);
        }

        return song;
    }
}

//==============================================================================
TEST_CASE ("Whatever tracks go through, they are heard together to the sample", "[engine][ahead]")
{
    const auto with = everyWay (true), without = everyWay (false);
    CHECK (without->lead() == 0);
    CHECK (with->lead() == 2 * listening + 2 * limiting);
    const auto lead = with->lead();
    const auto block = GENERATE (64, 256, 500, 2000);
    CAPTURE (block);

    Player a (*with, block), b (*without, block);
    a.engine.play();
    b.engine.play();
    const auto late = a.render (30000), sound = b.render (28000);

    // The song starts a moment later (all of it), and then every track is at its place.
    CHECK (loudest (late, 0, lead) == 0.0f);
    CHECK (loudest (sound, 0, 10) > 0.0f);
    CHECK (difference (late, lead, sound) < 1.0e-6f);
}

TEST_CASE ("Switching off an effect that listens ahead doesn't move anything", "[engine][ahead]")
{
    Song song, without;
    const auto voice = song.addTrack ("voice");
    song.addTrack ("other");
    without.addTrack ("voice");
    without.addTrack ("other");
    const auto effect = song.addListener (voice);
    edit::setInsertBypassed (song.project, effect, true);
    CHECK (song.lead() == listening);

    Player a (song), b (without);
    a.engine.play();
    b.engine.play();
    auto late = a.render (6000);

    // On and off again while it's playing.
    edit::setInsertBypassed (song.project, effect, false);
    a.update();
    auto more = a.render (6016);
    late.insert (late.end(), more.begin(), more.end());
    edit::setInsertBypassed (song.project, effect, true);
    a.update();
    more = a.render (6016);
    late.insert (late.end(), more.begin(), more.end());

    CHECK (difference (late, listening, b.render (17000)) < 1.0e-6f);
}

TEST_CASE ("Loops stay in time through effects that listen ahead", "[engine][ahead][loop]")
{
    const auto with = everyWay (true), without = everyWay (false);
    const auto block = GENERATE (128, 512, 777);
    // (The second loop is much shorter than what the effects listen ahead.)
    const auto [start, end] = GENERATE (std::pair<Tick, Tick> { q / 2, q + q / 7 }, std::pair<Tick, Tick> { q / 4, q / 4 + q / 100 });
    CAPTURE (block, start, end);

    for (auto* song : { with.get(), without.get() })
    {
        edit::setLoopRange (song->project, start, end);
        edit::setLoopEnabled (song->project, true);
    }

    Player a (*with, block), b (*without, block);
    a.engine.play();
    b.engine.play();
    CHECK (difference (a.render (100000), with->lead(), b.render (98000)) < 1.0e-6f);
}

TEST_CASE ("After a jump while playing, everything goes on together", "[engine][ahead]")
{
    const auto with = everyWay (true), without = everyWay (false);
    const auto lead = with->lead();
    Player a (*with), b (*without);
    a.engine.play();
    a.render (10000);
    a.engine.locate (3 * q);
    const auto late = a.render (12000);

    b.engine.locate (3 * q);
    b.engine.play();
    CHECK (difference (late, lead, b.render (10000)) < 1.0e-6f);

    // Stopped, and started again from there.
    a.engine.stop();
    a.render (5000);
    a.engine.locate (q);
    a.engine.play();
    b.engine.stop();
    b.render (5000);
    b.engine.locate (q);
    b.engine.play();
    CHECK (difference (a.render (12000), lead, b.render (10000)) < 1.0e-6f);
}

TEST_CASE ("The count-in is time enough for effects that listen ahead", "[engine][ahead][count-in]")
{
    const auto with = everyWay (true), without = everyWay (false);
    Player a (*with), b (*without);
    for (auto* player : { &a, &b })
    {
        player->engine.setCountInBars (1);
        player->engine.setMetronomeEnabled (true);
        player->engine.setMetronomeLevelDb (0.0f);
        player->engine.play();
    }

    // The clicks, and then the song: nothing is any later.
    const auto late = a.render (4 * 24000 + 30000), sound = b.render (4 * 24000 + 30000);
    CHECK (loudest (sound, 0, 100) > 0.1f);
    CHECK (loudest (sound, 4 * 24000 - 5000, 4 * 24000) == 0.0f);
    CHECK (difference (late, 0, sound) < 1.0e-6f);
}

TEST_CASE ("The playhead waits for what's heard", "[engine][ahead][transport]")
{
    Song song;
    song.addListener (song.addTrack ("voice"));
    Player player (song, 100);
    player.engine.play();

    player.render (800);
    CHECK (player.engine.getTransportStatus().playing);
    CHECK (player.engine.getTransportStatus().position == 0);

    player.render (200);
    const auto tempo = song.build()->tempo;
    CHECK (player.engine.getTransportStatus().position == tempo.secondsToTicks ((1000 - listening) / rate));

    // Stopping during the wait: it never starts to move.
    player.engine.stop();
    player.render (100);
    player.engine.locate (0);
    player.engine.play();
    player.render (500);
    player.engine.stop();
    CHECK (loudest (player.render (3000), 1000, 3000) == 0.0f);
    CHECK (player.engine.getTransportStatus().position == 0);
}

//==============================================================================
namespace
{
    /** Notes, some held across others, with a fade out, and the instrument's cutoff moving. */
    std::unique_ptr<Song> withNotes (bool withEffects)
    {
        auto song = std::make_unique<Song>();
        auto& project = song->project;
        const auto keys = edit::addTrack (project, TrackKind::midi, -1, true, "Keys").getId();
        edit::setInstrumentType (project, keys, "synth", "Organ");
        song->addTrack ("other");

        std::vector<NoteData> notes;
        for (int i = 0; i < 40; ++i)
            notes.push_back ({ 48 + (i * 7) % 24, 60 + i, i * q / 8, i % 5 == 0 ? q : q / 9 });

        const auto clip = edit::addMidiClip (project, keys, "x", 0, 5 * q, notes);
        clips::findClip (project, clip).getState().setProperty (ids::fadeOut, (juce::int64) q, nullptr);

        const auto lane = edit::showAutomationLane (project, keys, automation::Target::instrument ("cutoff"));
        if (lane.isNotEmpty())
        {
            edit::addAutomationPoint (project, lane, 0, 400.0f);
            edit::addAutomationPoint (project, lane, 4 * q, 8000.0f);
        }

        if (withEffects)
            song->addListener (keys);

        return song;
    }
}

TEST_CASE ("An instrument plays its notes, fades and automation in time through effects that listen ahead", "[engine][ahead][midi]")
{
    // (Blocks that fit into the time it listens ahead: automation goes in steps of a block.)
    const auto block = GENERATE (96, 288);
    const auto looping = GENERATE (false, true);
    CAPTURE (block, looping);

    const auto with = withNotes (true), without = withNotes (false);
    for (auto* song : { with.get(), without.get() })
    {
        edit::setLoopRange (song->project, q / 2, q + q / 3);
        edit::setLoopEnabled (song->project, looping);
    }

    Player a (*with, block), b (*without, block);
    a.engine.play();
    b.engine.play();
    const auto late = a.render (130000), sound = b.render (129000);
    CHECK (loudest (sound, 0, 24000) > 0.05f);
    CHECK (difference (late, listening, sound) < 1.0e-5f);

    // Stopped: nothing is left hanging.
    a.engine.stop();
    CHECK (loudest (a.render (60000), 50000, 60000) == 0.0f);
}

TEST_CASE ("Automation moves with the sound it belongs to, before and after effects that listen ahead", "[engine][ahead][automation]")
{
    const auto make = [] (bool withEffects)
    {
        auto song = std::make_unique<Song>();
        auto& project = song->project;
        const auto voice = song->addTrack ("voice"), other = song->addTrack ("other");
        const auto bus = song->addBus ("bus");
        const auto send = edit::addSend (project, voice, bus);

        const auto before = edit::addInsert (project, voice, "eq");
        if (withEffects)
            song->addListener (voice);
        const auto after = edit::addInsert (project, voice, "eq");
        if (withEffects)
            song->addListener (bus);

        using automation::Target;
        const auto points = [&project] (const juce::String& track, const Target& target, std::vector<std::pair<Tick, float>> list)
        {
            const auto lane = edit::showAutomationLane (project, track, target);
            REQUIRE (lane.isNotEmpty());
            for (const auto& [tick, value] : list)
                edit::addAutomationPoint (project, lane, tick, value);
        };

        const juce::String gain ("band2Gain");
        points (voice, Target::volume(), { { 0, -20.0f }, { q, 0.0f }, { 2 * q, -12.0f } });
        points (voice, Target::mute(), { { 0, 0.0f }, { q + q / 3, 1.0f }, { q + q / 2, 0.0f } });
        points (voice, Target::send (send), { { q / 2, -30.0f }, { 2 * q, 0.0f } });
        points (voice, Target::effect (before, gain), { { 0, -10.0f }, { 2 * q, 10.0f } });
        points (voice, Target::effect (after, gain), { { 0, 10.0f }, { q, -10.0f } });
        points (voice, Target::effectOn (after), { { 0, 1.0f }, { q / 2, 0.0f }, { q, 1.0f } });
        points (other, Target::pan(), { { 0, -1.0f }, { 2 * q, 1.0f } });
        return song;
    };

    const auto block = GENERATE (96, 432);
    CAPTURE (block);
    const auto with = make (true), without = make (false);
    CHECK (with->lead() == 2 * listening);

    Player a (*with, block), b (*without, block);
    a.engine.play();
    b.engine.play();
    CHECK (difference (a.render (60000), 2 * listening, b.render (58000)) < 1.0e-5f);
}

//==============================================================================
TEST_CASE ("Singing along lands where it was heard, whatever the song goes through", "[engine][ahead][recording]")
{
    // The "singer" gives back what comes out of the speakers, one block later.
    constexpr int block = 256;
    const auto folder = juce::File::createTempFile ("aether-ahead");
    folder.createDirectory();
    const ProjectLocation location (folder.getChildFile ("Song.aether"));

    // Something to sing along with, going through an effect that listens ahead.
    juce::AudioBuffer<float> sound (1, 96000);
    for (int i = 0; i < sound.getNumSamples(); ++i)
        sound.setSample (0, i, noise (5, i));
    ExportOptions options;
    options.sampleRate = rate;
    options.format = ExportFormat::wav;
    options.bitDepth = 24;
    juce::AudioBuffer<float> stereo (2, sound.getNumSamples());
    stereo.copyFrom (0, 0, sound, 0, 0, sound.getNumSamples());
    stereo.copyFrom (1, 0, sound, 0, 0, sound.getNumSamples());
    REQUIRE (writeAudioFile (stereo, options, folder.getChildFile ("backing.wav")).wasOk());

    Song song;
    auto& project = song.project;
    const auto backing = edit::addTrack (project, TrackKind::audio, -1, true, "Backing").getId();
    edit::addAudioClip (project, backing, { "backing.wav", "backing", rate, 96000 }, 0);
    song.addListener (backing);
    const auto vocals = edit::addTrack (project, TrackKind::audio, -1, true, "Vocals").getId();
    edit::setArmed (project, { vocals }, true);

    AudioEngine engine;
    AudioFileCache cache;
    engine.prepare (rate, block);
    const auto bars = GENERATE (0, 1);   // of count-in
    CAPTURE (bars);
    engine.setCountInBars (bars);
    engine.setMetronomeLevelDb (-60.0f);

    {
        TimelineSync sync (project, engine, cache, [&location] { return location; });
        while (cache.isBusy())
            juce::Thread::sleep (2);
        sync.update();

        Recorder recorder (project, engine, sync, [&location] { return location; }, [] { return block; }, [] { return 1; });
        REQUIRE (recorder.start() == juce::String());
        sync.flush();

        std::vector<float> l (block), r (block), mic (block);
        const auto run = [&] (int samples)
        {
            for (int done = 0; done < samples; done += block)
            {
                const float* inputs[] = { mic.data() };
                float* outputs[] = { l.data(), r.data() };
                engine.process (inputs, 1, outputs, 2, block);
                engine.collectGarbage();
                std::copy (l.begin(), l.end(), mic.begin());
            }
        };

        run (bars * 4 * 24000 + 48000);
        recorder.stop();
        run (block);
        for (int i = 0; i < 3 && recorder.isActive(); ++i)
            recorder.poll();
    }

    const auto recorded = clips::clipsOnTrack (project.findTrack (vocals).getState());
    REQUIRE (recorded.size() == 1);
    CHECK (recorded[0].getStart() == 0);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (location.getFolder().getChildFile (recorded[0].getFile())));
    REQUIRE (reader != nullptr);
    juce::AudioBuffer<float> take (1, 40000);
    reader->read (&take, 0, take.getNumSamples(), recorded[0].getOffset(), true, false);

    auto worst = 0.0f;
    for (int i = 0; i < take.getNumSamples(); ++i)
        worst = std::max (worst, std::abs (take.getSample (0, i) - sound.getSample (0, i)));
    CHECK (worst < 1.0e-5f);

    folder.deleteRecursively();
}

TEST_CASE ("A microphone is only delayed by the effects it goes through itself", "[engine][ahead][monitoring]")
{
    Song song;
    const auto dry = edit::addTrack (song.project, TrackKind::audio, -1, true, "Dry").getId();
    edit::setMonitoring (song.project, { dry }, true);
    const auto voice = song.addTrack ("voice", makeAudio (10, [] (int) { return 0.0f; }));
    song.addListener (voice);

    const auto sung = [] (int i) { return noise (9, i); };
    std::vector<float> expected;
    for (int i = 0; i < 5000; ++i)
        expected.push_back (sung (i));

    CHECK (difference (Player (song).render (5000, sung), 0, expected) == 0.0f);

    song.addListener (dry);
    CHECK (difference (Player (song).render (6000, sung), listening, expected) == 0.0f);
}

//==============================================================================
TEST_CASE ("An export has everything in its place, and nothing else", "[engine][ahead][export]")
{
    const ProjectLocation location (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Nowhere.aether"));

    // Notes only (no files needed): a drum-like synth on two tracks, one with the effects.
    const auto make = [] (bool withEffects)
    {
        auto song = std::make_unique<Song>();
        auto& project = song->project;

        for (const auto* name : { "a", "b" })
        {
            const auto keys = edit::addTrack (project, TrackKind::midi, -1, true, name).getId();
            edit::setInstrumentType (project, keys, "synth", "Organ");
            std::vector<NoteData> notes;
            for (int i = 0; i < 24; ++i)
                notes.push_back ({ 50 + (i * 5) % 19 + (*name == 'a' ? 12 : 0), 90, i * q / 4, i % 6 == 0 ? 2 * q : q / 5 });
            edit::addMidiClip (project, keys, "x", 0, 6 * q, notes);

            if (withEffects && *name == 'a')
                song->addListener (keys);
        }

        if (withEffects)
            song->addLimiter (mixer::masterId);

        return song;
    };

    const auto with = make (true), without = make (false);
    const auto range = GENERATE (ExportRange { 0, 6 * q }, ExportRange { q, 3 * q + q / 3 });
    const auto tail = GENERATE (false, true);
    CAPTURE (range.start, range.end, tail);

    juce::AudioBuffer<float> a, b;
    REQUIRE (renderProject (with->project, location, rate, range, tail, a).wasOk());
    REQUIRE (renderProject (without->project, location, rate, range, tail, b).wasOk());

    CHECK (std::abs (a.getNumSamples() - b.getNumSamples()) <= 1024);   // (the tail's length goes in steps)
    CHECK (b.getMagnitude (0, b.getNumSamples()) > 0.05f);

    auto worst = 0.0f;
    for (int i = 0; i < std::min (a.getNumSamples(), b.getNumSamples()); ++i)
        worst = std::max (worst, std::abs (a.getSample (0, i) - b.getSample (0, i)));
    CHECK (worst < 1.0e-5f);
}

//==============================================================================
namespace
{
    /** An instrument that only writes down what it's told, and when. */
    struct Notebook final : dsp::Instrument
    {
        struct Entry { int time; bool isNote; int pitch; };

        Notebook()   { entries.reserve (10000); }   // (it's used on the audio thread)
        void prepare (double, int) override {}
        int getNumSounding() const noexcept override   { return 0; }

        void process (float*, float*, int numSamples, const dsp::EffectParameterValues&, const dsp::NoteEvent* events,
                      int numEvents, const dsp::InstrumentSounds*) noexcept override
        {
            for (int i = 0; i < numEvents; ++i)
                entries.push_back ({ clock + events[i].offset, events[i].type == dsp::NoteEvent::Type::noteOn, events[i].pitch });

            clock += numSamples;
        }

        std::vector<Entry> entries;
        int clock = 0;
    };
}

TEST_CASE ("Adding and removing an effect that listens ahead while it plays loses no notes, and plays none twice", "[engine][ahead][midi]")
{
    const auto looping = GENERATE (false, true);
    CAPTURE (looping);
    Song song;
    const auto keys = edit::addTrack (song.project, TrackKind::midi, -1, true, "Keys").getId();
    const auto tempo = song.build()->tempo;
    const auto tickAt = [&tempo] (int sample) { return tempo.secondsToTicks (sample / rate); };
    constexpr int apart = 600, numNotes = 400;

    std::vector<NoteData> notes;
    for (int i = 0; i < numNotes; ++i)
        notes.push_back ({ i % 128, 100, tickAt (i * apart), tickAt (300) });
    edit::addMidiClip (song.project, keys, "x", 0, tickAt (numNotes * apart), notes);

    // (The jumps come at all sorts of moments between the changes.)
    constexpr int loopStart = 12000, loopEnd = 31300;
    edit::setLoopRange (song.project, tickAt (loopStart), tickAt (loopEnd));
    edit::setLoopEnabled (song.project, looping);

    const auto notebook = std::make_shared<Notebook>();
    std::vector<int> leads;   // for each chunk
    Player player (song, 128);
    player.adjust = [&notebook] (TimelineSnapshot& snapshot) { snapshot.tracks[0].instrument = notebook; };
    player.update();
    player.engine.play();
    juce::StringArray effects;

    while (notebook->clock < 200000)
    {
        const auto chunks = 13 + (int) leads.size() % 17;
        player.render (128 * chunks);
        leads.insert (leads.end(), (size_t) chunks, song.lead());

        // Up to two of them, one after the other.
        if (effects.size() < 2 && leads.size() % 3 != 0)
            effects.add (song.addListener (keys));
        else if (! effects.isEmpty())
        {
            edit::removeInsert (song.project, effects[0]);
            effects.remove (0);
        }

        player.update();
    }

    // What it should have been told: every note on the way, once, and to stop at each jump.
    std::vector<Notebook::Entry> expected;
    for (int time = 0, position = 0; time < 210000; ++time)
    {
        if (looping && position == loopEnd)
        {
            position = loopStart;
            expected.push_back ({ time, false, 60 });
        }

        if (position % apart == 0)
            expected.push_back ({ time, true, (position / apart) % 128 });

        ++position;
    }

    const auto& told = notebook->entries;
    REQUIRE (told.size() > 300);
    REQUIRE (told.size() < expected.size());
    int exact = 0;

    for (size_t i = 0; i < told.size(); ++i)
    {
        CAPTURE (i, told[i].time, expected[i].time);
        REQUIRE (told[i].isNote == expected[i].isNote);
        REQUIRE (told[i].pitch == expected[i].pitch);

        // Heard at its time, except just after an effect was added (then a moment late).
        const auto heard = told[i].time + leads[(size_t) (told[i].time / 128)];
        const auto late = heard - expected[i].time;
        REQUIRE (late >= -1);
        REQUIRE (late <= 2 * listening);
        exact += std::abs (late) <= 1;   // (ticks and samples round differently)
    }

    CHECK (exact > (int) told.size() * 8 / 10);
}

TEST_CASE ("Adding and removing an effect that listens ahead while it plays doesn't click", "[engine][ahead]")
{
    // A steady tone goes at most 0.013 from one sample to the next.
    constexpr auto pi = 3.14159265358979;
    Song song;
    const auto tone = song.addTrack ("tone", makeAudio (240000, [] (int i) { return 0.4f * (float) std::sin (2.0 * pi * 250.0 * i / rate); }));
    Player player (song, 128);
    player.engine.play();
    auto last = 0.0f, step = 0.0f;
    juce::String effect;

    for (int change = 0; change < 20; ++change)
    {
        for (const auto v : player.render (128 * (40 + change % 5)))
        {
            step = std::max (step, std::abs (v - last));
            last = v;
        }

        if (effect.isEmpty())
            effect = song.addListener (tone);
        else if (edit::removeInsert (song.project, effect))
            effect = {};

        player.update();
    }

    CHECK (step < 0.03f);
}

//==============================================================================
TEST_CASE ("A steady delay is exact, and changes without a click", "[engine][ahead]")
{
    SteadyDelay delay (1000, rate, false);
    std::vector<float> out;

    const auto run = [&] (int from, int to, int samples)
    {
        for (int i = from; i < to; i += 100)
        {
            std::array<float, 100> l {}, r {};
            for (int k = 0; k < 100; ++k)
            {
                l[(size_t) k] = std::sin (0.01f * (float) (i + k));
                r[(size_t) k] = -l[(size_t) k];
            }
            delay.process (l.data(), r.data(), 100, samples);
            for (int k = 0; k < 100; ++k)
                CHECK (r[(size_t) k] == -l[(size_t) k]);
            out.insert (out.end(), l.begin(), l.end());
        }
    };

    run (0, 3000, 700);
    CHECK (loudest (out, 0, 701) == 0.0f);
    for (int i = 700; i < 3000; ++i)
        REQUIRE (out[(size_t) i] == std::sin (0.01f * (float) (i - 700)));

    run (3000, 5000, 100);
    for (int i = 3500; i < 5000; ++i)
        REQUIRE (out[(size_t) i] == std::sin (0.01f * (float) (i - 100)));
    for (int i = 1; i < 5000; ++i)
        REQUIRE (std::abs (out[(size_t) i] - out[(size_t) i - 1]) < 0.02f);
}
