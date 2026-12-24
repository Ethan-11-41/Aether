// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "Recorder.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

#include "io/AudioImport.h"
#include "model/TimelineEdits.h"

namespace aether
{

namespace
{
    /** For a take that didn't all fit on the disk: how much sound (in frames) its WAV file really
        holds, which its header is corrected to say. (It said so at its last update, up to a second
        before. Overwriting its two lengths needs no room.) */
    std::int64_t settleTake (const juce::File& file, std::int64_t written)
    {
        const auto chunk = [] (const char* name) { return (int) juce::ByteOrder::littleEndianInt (name); };
        const auto fileSize = file.getSize();
        std::int64_t dataStart = 0;
        int bytesPerFrame = 0;
        {
            juce::FileInputStream in (file);

            // A disk that was pulled out may come back: the take stays as it is.
            if (! in.openedOk())
                return written;

            if (in.readInt() == chunk ("RIFF"))
            {
                in.setPosition (12);

                for (int i = 0; i < 20 && dataStart == 0 && in.getPosition() + 8 <= fileSize; ++i)
                {
                    const auto type = in.readInt();
                    const auto size = (std::int64_t) (std::uint32_t) in.readInt();
                    const auto start = in.getPosition();

                    if (type == chunk ("fmt "))
                    {
                        in.setPosition (start + 12);
                        bytesPerFrame = in.readShort();
                    }
                    else if (type == chunk ("data"))
                    {
                        dataStart = start;
                    }

                    in.setPosition (start + size + (size & 1));
                }
            }
        }

        // Not even room for the header? (Files over 4 GB have another one, and stay as they are.)
        if (dataStart == 0 || bytesPerFrame <= 0)
            return fileSize < 1000 ? 0 : written;

        const auto frames = (fileSize - dataStart) / bytesPerFrame;
        juce::FileOutputStream out (file);
        out.setPosition (4);
        out.writeInt ((int) (dataStart - 8 + frames * bytesPerFrame));
        out.setPosition (dataStart - 4);
        out.writeInt ((int) (frames * bytesPerFrame));
        return frames;
    }
}

/** Moves recorded sound from the ring into the files, on its own thread. */
class Recorder::Writer final : public juce::Thread
{
public:
    Writer (RecordingRing& ringToDrain, std::vector<TrackFile>& filesToWrite)
        : juce::Thread ("Aether recorder"), ring (ringToDrain), files (filesToWrite),
          scratch ((int) ringToDrain.getChannels().size(), 8192)
    {
    }

    ~Writer() override   { stopThread (5000); }

    void run() override
    {
        auto lastFlush = juce::Time::getMillisecondCounter();

        while (! threadShouldExit())
        {
            drain();

            // Update the files' headers every second, so the sound so far is safe on disk.
            if (juce::Time::getMillisecondCounter() - lastFlush > 1000)
            {
                for (auto& f : files)
                    if (f.writer != nullptr)
                        f.writer->flush();

                lastFlush = juce::Time::getMillisecondCounter();
            }

            wait (20);
        }

        drain();   // whatever arrived since
    }

    /** Writes everything the ring holds. */
    void drain()
    {
        for (;;)
        {
            // If the ring overflowed (the disk was too slow), fill the gap with silence so the
            // rest of the recording stays in time.
            const auto dropped = ring.getDroppedFrames();
            if (dropped > droppedWritten)
            {
                scratch.clear();
                auto missing = dropped - droppedWritten;

                while (missing > 0)
                {
                    const auto n = (int) std::min<std::int64_t> (missing, scratch.getNumSamples());
                    write (n);
                    missing -= n;
                }

                droppedWritten = dropped;
            }

            const auto n = ring.pop (scratch, scratch.getNumSamples());

            if (n <= 0)
                return;

            write (n);
        }
    }

    std::int64_t getDroppedFrames() const noexcept   { return droppedWritten; }

    /** True once something couldn't be written (the disk is full, or its cable was pulled out). */
    bool hasFailed() const noexcept   { return failed.load (std::memory_order_relaxed); }

private:
    void write (int numFrames)
    {
        for (auto& f : files)
        {
            if (f.writer == nullptr)
                continue;

            const float* channels[2] = {};
            for (size_t c = 0; c < f.ringChannels.size() && c < 2; ++c)
                channels[c] = scratch.getReadPointer (f.ringChannels[c]);

            if (f.writer->writeFromFloatArrays (channels, (int) f.ringChannels.size(), numFrames))
                f.written += numFrames;
            else
                failed.store (true, std::memory_order_relaxed);
        }
    }

    RecordingRing& ring;
    std::vector<TrackFile>& files;
    juce::AudioBuffer<float> scratch;
    std::int64_t droppedWritten = 0;
    std::atomic<bool> failed { false };
};

struct Recorder::Session
{
    std::shared_ptr<RecordingRing> ring;
    std::vector<TrackFile> files;
    std::unique_ptr<Writer> writer;
    recording::Facts facts;           // loop, punch and latency, as they were when recording began
    juce::StringArray midiTracks;     // armed MIDI tracks
    std::vector<RecordedMidiMessage> midi;   // everything played while recording
    int midiLatency = 0;
    double sampleRate = 48000.0;
    std::uint32_t completedAtStart = 0, interruptionsAtStart = 0;
    bool stopRequested = false;
    double stopRequestedAt = 0.0;     // (juce::Time::getMillisecondCounterHiRes)
    bool restartedSoundCard = false;
    bool closing = false;             // the song is being closed: nothing can be asked
    int quietPolls = 0;               // polls in a row where it looked as if recording never started
};

//==============================================================================
Recorder::Recorder (Project& projectToRecordInto, AudioEngine& engineToUse, TimelineSync& syncToUse,
                    std::function<ProjectLocation()> projectLocation, std::function<int()> latency,
                    std::function<int()> inputCount, std::function<int()> midiLatency)
    : project (projectToRecordInto), engine (engineToUse), sync (syncToUse), location (std::move (projectLocation)),
      latencySamples (std::move (latency)), numInputChannels (std::move (inputCount)), midiLatencySamples (std::move (midiLatency))
{
    openFile = [] (const juce::File& file) { return std::make_unique<OutputFile> (file); };
}

Recorder::~Recorder()
{
    stopTimer();

    if (session != nullptr)
    {
        // Closing while recording: keep the files (nothing recorded is ever thrown away), but
        // there's no project left to put the clips in.
        engine.stop();
        abandon (false);
    }
}

juce::StringArray Recorder::getRecordingTracks() const
{
    juce::StringArray ids;

    if (session != nullptr)
    {
        for (const auto& f : session->files)
            ids.add (f.trackId);

        ids.addArray (session->midiTracks);
    }

    return ids;
}

juce::String Recorder::start()
{
    if (session != nullptr)
        return "Already recording.";

    const auto armed = recording::armedTracks (project);
    const auto armedMidi = recording::armedMidiTracks (project);

    if (armed.isEmpty() && armedMidi.isEmpty())
        return "No track is ready to record. Click the R button on a track (record arm) first.";

    const auto rate = engine.getCurrentSampleRate();

    if (rate <= 0.0 || engine.hasDeviceStopped())
        return "There's no sound card running, so nothing can be recorded. Choose one in Settings > Audio settings.";

    const auto loop = timeline::getLoop (project);
    const auto punch = (bool) project.getState()[ids::punch];

    if (punch && loop.end > loop.start && engine.getTransportStatus().position >= loop.end)
        return "Punch in/out is on, so only what you play inside the loop region is recorded, and the playhead is already past it.\n\n"
               "To record here, turn Punch in/out off (its button is next to Loop, or press P).";

    const auto where = location();
    const auto folder = where.getAudioFolder();

    if (! where.isValid() || ! folder.createDirectory())
        return "Aether couldn't create the project's Audio folder (" + folder.getFullPathName() + ").";

    const auto inputs = numInputChannels ? numInputChannels() : 1024;
    auto newSession = std::make_unique<Session>();
    newSession->sampleRate = rate;

    // Which sound-card inputs to record, and which of them go into each track's file.
    std::set<int> wanted;
    juce::StringArray problems;

    if (! armed.isEmpty() && inputs <= 0)
        return "No microphone (or other input) is switched on, so there's nothing to record from. If yours was unplugged, "
               "plug it in again; otherwise choose one in Settings > Audio settings.";

    for (const auto& id : armed)
    {
        const auto track = project.findTrack (id);
        const auto first = track.getInputChannel();

        if (first < 0)
        {
            problems.add ("\"" + track.getName() + "\" has no input chosen.");
            continue;
        }

        if (first + (track.isInputStereo() ? 1 : 0) >= inputs)
        {
            problems.add ("\"" + track.getName() + "\" records from " + recording::describeInput (first, track.isInputStereo())
                          + ", but the sound card only has " + juce::String (inputs) + (inputs == 1 ? " input." : " inputs."));
            continue;
        }

        wanted.insert (first);
        if (track.isInputStereo())
            wanted.insert (first + 1);
    }

    if (! problems.isEmpty())
        return problems.joinIntoString ("\n") + "\nChoose an input by right-clicking the track.";

    const std::vector<int> channels (wanted.begin(), wanted.end());
    auto ringIndex = [&channels] (int deviceChannel)
    {
        return (int) (std::find (channels.begin(), channels.end(), deviceChannel) - channels.begin());
    };

    // One 24-bit WAV file per track, named after it: "Vocals 1.wav", "Vocals 2.wav"...
    juce::WavAudioFormat wav;

    for (const auto& id : armed)
    {
        const auto track = project.findTrack (id);
        TrackFile f;
        f.trackId = id;

        const auto base = juce::File::createLegalFileName (track.getName()).trim();
        for (int n = 1;; ++n)
        {
            f.name = (base.isNotEmpty() ? base : juce::String ("Recording")) + " " + juce::String (n);
            f.file = folder.getChildFile (f.name + ".wav");
            if (! f.file.exists())
                break;
        }

        f.ringChannels.push_back (ringIndex (track.getInputChannel()));
        if (track.isInputStereo())
            f.ringChannels.push_back (ringIndex (track.getInputChannel() + 1));

        f.output = openFile (f.file);

        if (f.output->isOpen())
        {
            auto stream = f.output->createStream();
            f.writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (rate)
                                                                                  .withNumChannels ((int) f.ringChannels.size())
                                                                                  .withBitsPerSample (24));
        }

        juce::String problem;

        if (f.writer == nullptr)
        {
            const auto why = f.output->whyNotOpen();
            problem = "Aether couldn't create the file " + f.file.getFullPathName() + (why.isNotEmpty() ? " (" + why + ")." : juce::String ("."));
        }

        newSession->files.push_back (std::move (f));

        if (problem.isNotEmpty())
        {
            for (auto& file : newSession->files)   // (nothing is in them yet)
                file.close (true);

            return problem;
        }
    }

    // What decides where the clips go: the loop, punch and latency, as they are now.
    const auto tempo = timeline::buildTempoMap (project);
    auto toSamples = [&tempo, rate] (Tick tick) { return (std::int64_t) std::llround (tempo.ticksToSeconds (tick) * rate); };
    newSession->facts.loopEnabled = loop.enabled;
    newSession->facts.loopStart = toSamples (loop.start);
    newSession->facts.loopEnd = toSamples (loop.end);
    newSession->facts.punch = punch;
    newSession->facts.latencySamples = latencySamples ? std::max (0, latencySamples()) : 0;
    newSession->midiTracks = armedMidi;
    newSession->midiLatency = midiLatencySamples ? std::max (0, midiLatencySamples()) : 0;

    // Anything left over from before belongs to no recording.
    for (RecordedMidiMessage leftover; engine.takeRecordedMidi (leftover);)
    {
    }

    newSession->ring = std::make_shared<RecordingRing> (channels, (int) std::lround (ringSeconds * rate));
    newSession->completedAtStart = engine.getRecordingStatus().completed;
    newSession->interruptionsAtStart = engine.getRecordingStatus().interruptions;
    newSession->writer = std::make_unique<Writer> (*newSession->ring, newSession->files);
    newSession->writer->startThread();

    session = std::move (newSession);
    sync.setRecordingRing (session->ring);   // the engine sees it from its next block...
    engine.record();                         // ...before it handles this
    startTimerHz (20);

    juce::Logger::writeToLog ("Recording started: " + juce::String ((int) session->files.size()) + " track(s), "
                              + juce::String (session->facts.latencySamples) + " samples latency correction");
    return {};
}

void Recorder::stop()
{
    if (session != nullptr && ! session->stopRequested)
    {
        session->stopRequested = true;
        session->stopRequestedAt = juce::Time::getMillisecondCounterHiRes();
    }

    engine.stop();
}

bool Recorder::finishNow (int timeoutMs)
{
    if (session == nullptr)
        return true;

    session->closing = true;
    stop();
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutMs;

    // The audio thread confirms the stop within a buffer or two (a few milliseconds).
    while (session != nullptr)
    {
        poll();

        if (session == nullptr || juce::Time::getMillisecondCounterHiRes() > deadline)
            break;

        juce::Thread::sleep (2);
    }

    if (session != nullptr)
        endHangingSoundCard();

    for (int i = 0; i < 2 && session != nullptr; ++i)   // (twice in case it hung during the count-in)
        poll();

    return session == nullptr;
}

void Recorder::endHangingSoundCard()
{
    if (! restartSoundCard || std::exchange (session->restartedSoundCard, true))
        return;

    juce::Logger::writeToLog ("The sound card doesn't respond: restarting it, to finish the recording");
    restartSoundCard();
}

void Recorder::poll()
{
    if (session == nullptr)
        return;

    for (RecordedMidiMessage m; engine.takeRecordedMidi (m);)
        session->midi.push_back (m);

    const auto transport = engine.getTransportStatus();
    const auto status = engine.getRecordingStatus();

    if (status.completed != session->completedAtStart)
    {
        finish (status);
        return;
    }

    // Stopped before recording began (e.g. during the count-in): nothing to keep. Checked twice
    // in a row, to be sure the audio thread has caught up.
    const auto neverStarted = ! status.recording && ! transport.playing && ! transport.countingIn;
    const auto interrupted = status.interruptions != session->interruptionsAtStart;

    if (neverStarted && (session->stopRequested || interrupted))
    {
        if (++session->quietPolls >= 2)
        {
            abandon (true);

            if (interrupted)
                reportProblem ("The microphone or sound card stopped before the recording began (was it unplugged, or were "
                               "its settings changed?), so nothing was recorded.");
        }

        return;
    }

    // Playing, but the recording didn't start (very unlikely): say so rather than pretend.
    if (transport.playing && ! status.recording && ++session->quietPolls > 20)
    {
        engine.stop();
        abandon (true);
        reportProblem ("The recording didn't start. Please try again.");
        return;
    }

    if (status.recording)
        session->quietPolls = 0;

    // What can't be written is lost: stop now, rather than find out at the end of a long take.
    if (session->writer->hasFailed() && ! session->stopRequested)
        stop();

    if (session->stopRequested && juce::Time::getMillisecondCounterHiRes() - session->stopRequestedAt > hangsAfterMs)
        endHangingSoundCard();
}

void Recorder::finish (const RecordingStatus& status)
{
    stopTimer();
    const auto rate = session->sampleRate;
    const auto interrupted = status.interruptions != session->interruptionsAtStart;

    // Write the last of the sound and close the files.
    session->writer->stopThread (5000);
    const auto dropped = session->writer->getDroppedFrames();
    session->writer = nullptr;
    auto writeFailed = false;

    for (auto& f : session->files)
    {
        f.writer = nullptr;   // writes the final header

        if (! f.output->close())
        {
            writeFailed = true;
            f.written = settleTake (f.file, f.written);
        }
    }

    sync.setRecordingRing (nullptr);

    for (RecordedMidiMessage m; engine.takeRecordedMidi (m);)
        session->midi.push_back (m);

    const auto troubled = dropped > 0 || writeFailed || interrupted;
    auto takes = placeTakes (status, session->facts.punch);
    auto ask = false;

    // Nothing of it is inside the punch region: then it's all of it or nothing, but it isn't thrown
    // away without asking.
    if (takes.empty() && session->facts.punch)
    {
        takes = placeTakes (status, false);
        ask = ! takes.empty() && askToKeep != nullptr && ! troubled && ! session->closing;
    }

    juce::Array<juce::File> files;

    for (const auto& f : session->files)
    {
        if (f.placed)
            files.add (f.file);
        else
            f.file.deleteFile();   // too short to be anything (e.g. stopped straight away)
    }

    const auto noNotesCame = takes.empty() && session->files.empty() && ! session->closing
                          && status.frames > (std::int64_t) (3.0 * rate)
                          && std::none_of (session->midi.begin(), session->midi.end(),
                                           [] (const RecordedMidiMessage& m) { return juce::MidiMessage (m.data, m.size).isNoteOn(); });

    const auto audioFolder = location().getAudioFolder().getFullPathName();
    session = nullptr;
    const auto clipIds = ask ? juce::StringArray() : edit::addRecordings (project, takes);

    juce::Logger::writeToLog ("Recording finished: " + juce::String (status.frames) + " samples, "
                              + (ask ? juce::String ("all outside the punch region")
                                     : juce::String (clipIds.size()) + " clip(s)"));

    juce::StringArray problems;
    const juce::String kept (clipIds.isEmpty() ? "Nothing was recorded until then." : "What was recorded until then is kept.");

    if (dropped > 0)
        problems.add ("The computer couldn't save the recording fast enough, so about "
                      + juce::String (juce::roundToInt (1000.0 * (double) dropped / rate))
                      + " ms of it is silent. Closing other programs may help.");

    if (writeFailed)
        problems.add ("Aether couldn't write any more of the recording to " + audioFolder
                      + " (is the disk full, or was it unplugged?), so it ended there. " + kept);
    else if (interrupted)
        problems.add ("The microphone or sound card stopped (was it unplugged, or were its settings changed?), so the recording "
                      "ended there. " + kept);
    else if (noNotesCame)
        problems.add ("No notes came in, so there's nothing to keep. If you did play: is your keyboard switched on, and ticked "
                      "in Settings > Audio settings? (Its light there shows when notes arrive.) To play with the computer's "
                      "keys, click the on-screen keyboard first.");

    if (! problems.isEmpty())
        reportProblem (problems.joinIntoString ("\n\n"));

    if (onFinished)
        onFinished (clipIds);

    if (ask)
        askToKeep ([safeThis = juce::WeakReference<Recorder> (this), takes, files, answered = std::make_shared<bool> (false)] (bool keepIt)
        {
            if (std::exchange (*answered, true))
                return;

            if (! keepIt)
            {
                for (const auto& f : files)
                    f.deleteFile();
            }
            else if (safeThis != nullptr)
            {
                const auto ids = edit::addRecordings (safeThis->project, takes);

                if (safeThis->onFinished)
                    safeThis->onFinished (ids);
            }
        });
}

std::vector<edit::RecordedTake> Recorder::placeTakes (const RecordingStatus& status, bool punch)
{
    const auto where = location();
    const auto rate = session->sampleRate;
    std::vector<edit::RecordedTake> takes;

    auto facts = session->facts;
    facts.startSample = status.startSample;
    facts.punch = punch;

    for (auto& f : session->files)
    {
        facts.lengthInSamples = f.written;
        const auto placement = recording::place (facts, rate);
        f.placed = placement.has_value();

        if (f.placed)
            takes.push_back ({ f.trackId,
                               { relativePathInProject (where, f.file), f.name, rate, f.written },
                               *placement });
    }

    if (session->midiTracks.isEmpty())
        return takes;

    // MIDI: the notes played, placed on every armed MIDI track.
    midi::NoteCollector collector;
    for (const auto& m : session->midi)
        collector.add (m.index, juce::MidiMessage (m.data, m.size));

    facts.lengthInSamples = status.frames;
    facts.latencySamples = session->midiLatency;

    if (const auto placed = recording::placeMidi (facts, collector.finish (status.frames), rate))
    {
        // Samples to ticks, through the tempo map. The notes count from the clip's start, or from the
        // first one if that comes earlier (before the punch-in).
        const auto tempo = timeline::buildTempoMap (project);
        auto toTick = [&tempo, rate] (std::int64_t sample) { return tempo.secondsToTicks ((double) sample / rate); };
        const auto clipStart = toTick (placed->timelineStart);
        const auto origin = toTick (placed->timelineStart + std::min<Tick> (0, placed->notes.front().start));

        edit::RecordedTake take;
        take.isMidi = true;
        take.midiStart = clipStart;
        take.midiLength = toTick (placed->timelineStart + placed->duration) - clipStart;
        take.midiContentStart = clipStart - origin;

        for (const auto& n : placed->notes)
        {
            const auto from = placed->timelineStart + n.start;
            take.notes.push_back ({ n.pitch, n.velocity, toTick (from) - origin,
                                    std::max<Tick> (1, toTick (from + n.length) - toTick (from)) });
        }

        for (const auto& trackId : session->midiTracks)
        {
            take.trackId = trackId;
            takes.push_back (take);
        }
    }

    return takes;
}

juce::Range<std::int64_t> Recorder::getRangeToKeep() const
{
    const auto status = engine.getRecordingStatus();

    if (session == nullptr || ! status.recording)
        return {};

    const auto& f = session->facts;
    const auto hasRegion = f.loopEnd > f.loopStart;

    if (hasRegion && f.loopEnabled && status.startSample < f.loopEnd && status.frames > f.loopEnd - status.startSample)
        return { f.loopStart, f.loopEnd };   // it has gone round

    if (! hasRegion || ! f.punch)
        return { status.startSample, std::numeric_limits<std::int64_t>::max() };

    const auto from = std::max (status.startSample, f.loopStart);
    return { from, std::max (from, f.loopEnd) };
}

void Recorder::abandon (bool deleteFiles)
{
    stopTimer();

    if (session == nullptr)
        return;

    session->writer = nullptr;   // stops the thread (after writing what's there)

    for (auto& f : session->files)
        f.close (deleteFiles);

    session = nullptr;
    sync.setRecordingRing (nullptr);
}

void Recorder::reportProblem (const juce::String& problem)
{
    juce::Logger::writeToLog ("Recording problem: " + problem);

    if (onProblem)
        onProblem (problem);
}

} // namespace aether
