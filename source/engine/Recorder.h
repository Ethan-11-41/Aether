// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include "AudioEngine.h"
#include "TimelineSync.h"
#include "io/OutputFile.h"
#include "model/Recording.h"

namespace aether
{

/** Records the armed tracks.

    - start(): makes one WAV file per armed audio track (24-bit, in the project's Audio folder),
      gives the engine a RecordingRing to fill, and starts the transport recording (after the
      count-in, if one is set). Armed MIDI tracks record what's played on MIDI keyboards.
    - While recording, a background thread moves the sound from the ring into the files, and
      updates each file's header every second, so a crash or power cut loses at most a second.
    - stop(): stops the transport. When the engine confirms the recording has ended, the last
      sound is written, the files are closed, and the clips are added (all tracks in one undo
      step), corrected for latency, with punch and loop takes applied (see model/Recording.h).
    - If the sound card stops (it was unplugged, say) or hangs, or the disk is full, the recording
      ends there, and is kept.

    Use from the UI thread. It checks on the engine 20 times a second (or when poll() is called).
*/
class Recorder final : private juce::Timer
{
public:
    /** `latencySamples` gives the round trip to correct recordings by (measured, if the user
        has measured it; otherwise what the driver reports). `numInputChannels` says how many
        inputs the sound card has (to warn about tracks set to an input that doesn't exist).
        `midiLatencySamples` is how late you hear what you play along to (the output latency),
        which recorded MIDI is corrected by. */
    Recorder (Project& project, AudioEngine& engine, TimelineSync& sync, std::function<ProjectLocation()> location,
              std::function<int()> latencySamples, std::function<int()> numInputChannels = {},
              std::function<int()> midiLatencySamples = {});
    ~Recorder() override;

    /** Starts recording. Returns a problem in plain words, or an empty string if it started. */
    juce::String start();

    /** Stops the transport, which ends the recording. */
    void stop();

    /** Stops and finishes the recording straight away, adding its clips to the project, before
        returning (used before closing the project, so a take isn't lost). Waits up to
        `timeoutMs` for the audio engine to confirm the stop; if it doesn't, the sound card hangs,
        and is restarted (see restartSoundCard). Returns false if that didn't help either, in which
        case the recorded files are still kept. */
    bool finishNow (int timeoutMs = 2000);

    /** True from start() until the clips have been added (or the recording was abandoned). */
    bool isActive() const noexcept   { return session != nullptr; }

    /** The tracks being recorded, and what's been recorded so far (for drawing it as it grows). */
    juce::StringArray getRecordingTracks() const;
    RecordingStatus getStatus() const   { return engine.getRecordingStatus(); }

    /** Called with the new clips' ids once a recording has been turned into clips. */
    std::function<void (const juce::StringArray& clipIds)> onFinished;

    /** Called when something went wrong (e.g. the disk couldn't keep up). */
    std::function<void (const juce::String& problem)> onProblem;

    /** Creates the file for a take. (The tests pretend that the disk is full.) */
    std::function<std::unique_ptr<OutputFile> (const juce::File&)> openFile;

    /** Called when a recording is over and punch in/out leaves nothing of it (nothing was played inside
        the loop region). Call the function it's given, once: true adds the whole recording after all,
        false deletes it. Without this hook the whole recording is added: a take is never thrown away
        without asking. */
    std::function<void (std::function<void (bool keepIt)>)> askToKeep;

    /** Stops the sound card and starts it again. For one that hangs: it never confirms that the
        recording has stopped, but closing it ends the recording with what it has. */
    std::function<void()> restartSoundCard;

    /** A sound card that hasn't confirmed a stop after this long hangs. (It usually takes a few
        milliseconds; the tests don't wait this long.) */
    int hangsAfterMs = 2000;

    /** The part of the song (in samples) that the running recording is for: from where it started, or
        with punch in/out or once it has gone round a loop, the loop region. Empty if nothing is being
        recorded. */
    juce::Range<std::int64_t> getRangeToKeep() const;

    /** Checks on the engine now (the timer does this regularly; the tests call it directly). */
    void poll();

    /** How much sound the ring can hold before the disk writer must catch up. */
    static constexpr double ringSeconds = 20.0;

private:
    struct TrackFile
    {
        juce::String trackId, name;
        juce::File file;
        std::unique_ptr<OutputFile> output;
        std::unique_ptr<juce::AudioFormatWriter> writer;   // writes to `output`
        std::vector<int> ringChannels;                     // which of the ring's channels go into this file
        std::int64_t written = 0;
        bool placed = false;                               // it has (or will have) a clip

        void close (bool deleteIt)
        {
            writer = nullptr;
            output = nullptr;

            if (deleteIt)
                file.deleteFile();
        }
    };

    struct Session;
    class Writer;

    void timerCallback() override   { poll(); }
    void finish (const RecordingStatus& status);
    std::vector<edit::RecordedTake> placeTakes (const RecordingStatus& status, bool punch);
    void abandon (bool deleteFiles);
    void reportProblem (const juce::String& problem);
    void endHangingSoundCard();

    Project& project;
    AudioEngine& engine;
    TimelineSync& sync;
    std::function<ProjectLocation()> location;
    std::function<int()> latencySamples, numInputChannels, midiLatencySamples;
    std::unique_ptr<Session> session;

    JUCE_DECLARE_WEAK_REFERENCEABLE (Recorder)
};

} // namespace aether
