// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>

#include <juce_events/juce_events.h>

#include "AudioFileCache.h"
#include "io/ProjectFiles.h"
#include "model/SongKey.h"

namespace aether
{

/** Finds the song's key (Milestone 18, see model/SongKey.h). From its MIDI notes if there are
    plenty; otherwise it listens to its recordings as well, in the background (a second or two).

    UI thread only (the listening happens on a background thread). */
class KeySearch final : private juce::AsyncUpdater
{
public:
    explicit KeySearch (AudioFileCache& audioFiles);
    ~KeySearch() override;

    struct Result
    {
        std::optional<songkey::Found> found;      // nothing: there's nothing to go by
        bool heardRecordings = false;             // not only from MIDI notes
        bool stillLoading = false;                // recordings that weren't loaded yet were left out

        /** What was found, in a sentence: "The song is in C minor: 97% of what's played is in that key." */
        juce::String describe() const;
    };

    /** Starts looking, instead of an earlier search. `done` is called with the result (on the UI
        thread, never before this returns). */
    void start (const Project& project, const ProjectLocation& location, std::function<void (const Result&)> done);

    /** Stops looking: `done` won't be called. */
    void stop();

    bool isBusy() const noexcept   { return whenDone != nullptr; }

    /** Waits for the result, and gives it to `done` (for tests). */
    void waitUntilDone();

private:
    struct Search
    {
        std::atomic<bool> stopped { false };
        std::mutex lock;
        std::optional<Result> result;
    };

    void handleAsyncUpdate() override;

    AudioFileCache& audioFiles;
    std::shared_ptr<Search> search;
    std::function<void (const Result&)> whenDone;
    juce::ThreadPool worker;
};

} // namespace aether
