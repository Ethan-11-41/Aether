// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

#include <juce_events/juce_events.h>

#include "AudioFileCache.h"
#include "dsp/TimeStretch.h"
#include "model/Warp.h"

namespace aether
{

/** What a stretched clip needs: its audio (already at the engine's rate), when each part of it
    plays (the time map), and its pitch. Built from a clip by `make`.

    Clips that carry on where another stops (a recording cut in two) can be joined into one job
    with `append`: stretched together, the cut can't be heard. (Stretched apart, the sound waves
    either side of the cut wouldn't meet, which clicks.) */
struct StretchJob
{
    juce::StringArray clipIds;                     // the clips it's for
    juce::String key;                              // everything below, in short: equal keys, equal results
    juce::String file;
    std::shared_ptr<const AudioData> audio;
    bool loop = false;                             // a repeating part of the file:
    std::int64_t offset = 0, contentLength = 1;    // ...which part (engine samples)

    /** Output (engine samples from the job's start) -> source position: a sample of the file, or
        for loops samples into the repeating part, carrying on past its end as it repeats. */
    std::vector<dsp::timestretch::MapPoint> map;

    std::int64_t outputLength = 0;
    double semitones = 0.0;

    /** Results go on this much longer than the job (10 ms), for fading into what follows. */
    static int tailLength (double sampleRate) noexcept   { return (int) (sampleRate * 0.01); }

    /** The job for an audio clip at the song's tempo (engine rate = the audio's rate). */
    static StretchJob make (const Clip& clip, const TempoMap& tempo, std::shared_ptr<const AudioData> audio);

    /** True if `next`, starting `at` output samples after this job's start, carries on exactly
        where this one stops: the same recording, at the moment and in the place it stops. */
    bool continuesInto (const StretchJob& next, std::int64_t at) const;

    /** Joins a job that this one continues into (and has the same pitch). False if it doesn't. */
    bool append (const StretchJob& next, std::int64_t at);

    /** Where another job is within this one (in output samples), if all of it is: the same
        recording at the same speeds (to the sample). A clip that was trimmed, split or moved can
        then play a part of what was already made. */
    std::optional<std::int64_t> find (const StretchJob& part) const;

    /** Does it (on any thread but the audio thread). Null if stopped or there's nothing to do. */
    std::shared_ptr<const AudioData> render (const std::function<bool()>& shouldStop = {}) const;

private:
    void updateKey();
    std::vector<double> findHits() const;   // source positions where something starts
};

/** Stretched audio for a job. */
struct StretchedAudio
{
    StretchedAudio() = default;
    StretchedAudio (std::shared_ptr<const AudioData> made)  : audio (std::move (made)) {}

    std::shared_ptr<const AudioData> audio;    // null: nothing yet
    std::int64_t offset = 0;                   // where in it the job starts

    /** If it isn't what was asked for but an earlier result, to play while the right one is
        being made: the job it was made for (`offset` is then where that starts). */
    std::shared_ptr<const StretchJob> earlier;

    bool isExact() const noexcept   { return audio != nullptr && earlier == nullptr; }
};

/** Stretched audio for clips that need it (warp::needsStretching), made in the background.

    Asked for a job, it gives the result if it's ready, or the part of an earlier result that is
    the same (after trimming, splitting or moving a clip there's nothing to make). Otherwise it
    starts making it and gives the clips' previous result, if any (close enough while the new one
    is made: e.g. while a warp marker is dragged), or nothing (the clip then plays unstretched for
    a moment). When a result is ready, it sends a change message (so the engine gets it). What no
    clip is waiting for any more is stopped.

    UI thread only (the work happens on background threads).
*/
class StretchCache final : public juce::ChangeBroadcaster
{
public:
    StretchCache();
    ~StretchCache() override;

    StretchedAudio get (const StretchJob& job);

    /** True while anything is being made (e.g. to show "Stretching..."). */
    bool isBusy() const;

    /** True while the clip's latest job is being made. */
    bool isPreparing (const juce::String& clipId) const;

    /** Forgets every result whose key isn't in `inUse` (stopping what's being made for them). */
    void keepOnly (const std::set<juce::String>& inUse);

    void clear();

    /** Waits until nothing is being made (for tests). */
    void waitUntilIdle();

    int getNumEntries() const;

    /** How many jobs have been made since the start (for tests: what was reused wasn't made). */
    int getNumMade() const noexcept   { return made.load(); }

private:
    struct Entry
    {
        std::shared_ptr<const StretchJob> job;
        std::shared_ptr<const AudioData> audio;   // when ready
        std::int64_t offset = 0;                  // where in `audio` the job starts
        std::set<juce::String> waiting;           // clips whose latest job this is
        std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>> (false);
        bool ready = false;
        std::uint64_t order = 0;                  // when it was asked for first
    };

    void start (Entry& entry);

    mutable std::mutex lock;
    std::map<juce::String, Entry> entries;
    std::uint64_t counter = 0;
    std::atomic<int> made { 0 };
    juce::ThreadPool workers;
};

} // namespace aether
