// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "KeySearch.h"

#include <map>

#include "io/AudioImport.h"

namespace aether
{

juce::String KeySearch::Result::describe() const
{
    if (! found)
        return stillLoading ? "The recordings are still loading. Try again in a moment."
                            : "There's nothing to go by yet: no notes, and no recordings of a voice or instrument.";

    if (! found->sure)
        return "Probably " + found->key.getName() + ", but " + found->next.getName() + " fits nearly as well.";

    return "The song is in " + found->key.getName() + ": " + juce::String (juce::roundToInt (found->fit * 100.0)) + "% of what's "
         + (heardRecordings ? "heard" : "played") + " is in that key.";
}

KeySearch::KeySearch (AudioFileCache& cache)
    : audioFiles (cache),
      worker (juce::ThreadPoolOptions{}.withThreadName ("Aether key search")
                                       .withNumberOfThreads (1)
                                       .withDesiredThreadPriority (juce::Thread::Priority::low))
{
}

KeySearch::~KeySearch()
{
    stop();
    worker.removeAllJobs (true, 10000);
    cancelPendingUpdate();     // (it may just have finished)
}

void KeySearch::stop()
{
    if (search != nullptr)
        search->stopped = true;

    search = nullptr;
    whenDone = nullptr;
    cancelPendingUpdate();
}

void KeySearch::start (const Project& project, const ProjectLocation& location, std::function<void (const Result&)> done)
{
    stop();
    search = std::make_shared<Search>();
    whenDone = std::move (done);

    struct Listening
    {
        songkey::Part part;
        std::shared_ptr<const AudioData> audio;
    };

    const auto notes = songkey::notesIn (project);
    std::vector<Listening> listening;
    auto stillLoading = false;

    if (! songkey::isPlenty (notes))
        for (const auto& part : songkey::partsToHear (project))
        {
            const auto file = resolveClipFile (location, part.file);

            if (auto audio = audioFiles.getAudio (file))
                listening.push_back ({ part, std::move (audio) });
            else if (audioFiles.getState (file) != AudioFileCache::State::failed)
                stillLoading = true;     // (or loaded just now, between these two questions)
        }

    // (This waits for its worker when it goes, so the worker can use it.)
    worker.addJob ([this, current = search, notes, listening, stillLoading]
    {
        auto shouldStop = [&current] { return current->stopped.load(); };
        std::map<juce::String, dsp::notesheard::Heard> recordings;

        for (const auto& [part, audio] : listening)
        {
            const auto rate = audio->sampleRate;
            const auto heard = dsp::notesheard::listen (audio->samples, rate, juce::roundToInt (part.startSeconds * rate),
                                                        juce::roundToInt (part.seconds * rate), shouldStop);
            if (shouldStop())
                return;

            recordings[part.file].add (heard, part.semitones);
        }

        std::vector<songkey::Evidence> evidence { notes };
        for (const auto& [file, heard] : recordings)
            evidence.push_back (songkey::evidenceOf (heard));

        Result result;
        result.found = songkey::find (evidence);
        result.heardRecordings = ! recordings.empty();
        result.stillLoading = stillLoading;

        {
            std::lock_guard<std::mutex> guard (current->lock);
            current->result = result;
        }

        triggerAsyncUpdate();
    });
}

void KeySearch::handleAsyncUpdate()
{
    if (search == nullptr)
        return;

    std::optional<Result> result;

    {
        std::lock_guard<std::mutex> guard (search->lock);
        result = search->result;
    }

    if (! result)
        return;     // an earlier search's (stopped too late to notice)

    // (`done` may start another search, or close what this belongs to.)
    const auto done = std::move (whenDone);
    search = nullptr;
    whenDone = nullptr;

    if (done != nullptr)
        done (*result);
}

void KeySearch::waitUntilDone()
{
    while (worker.getNumJobs() > 0)
        juce::Thread::sleep (2);

    // (Not handleUpdateNowIfNeeded: without a running message loop, updates aren't kept.)
    cancelPendingUpdate();
    handleAsyncUpdate();
}

} // namespace aether
