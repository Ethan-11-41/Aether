// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "StretchCache.h"

#include <algorithm>
#include <cmath>

#include "time/AudioOnsets.h"

namespace aether
{

namespace
{
    using dsp::timestretch::MapPoint;

    /** A short fingerprint (FNV-1a, 64 bits) of numbers. */
    struct Fingerprint
    {
        std::uint64_t value = 1469598103934665603ULL;

        void add (std::int64_t x)
        {
            for (int i = 0; i < 8; ++i)
            {
                value ^= (std::uint64_t) ((x >> (i * 8)) & 0xff);
                value *= 1099511628211ULL;
            }
        }

        void add (double x)   { add ((std::int64_t) std::llround (x * 1000.0)); }
    };

    /** The same recording, played in the same order (whatever the speed and pitch). */
    bool sameSource (const StretchJob& a, const StretchJob& b)
    {
        return a.audio != nullptr && b.audio != nullptr && a.file == b.file && a.audio->sampleRate == b.audio->sampleRate
               && a.audio->samples.getNumSamples() == b.audio->samples.getNumSamples() && a.loop == b.loop
               && (! a.loop || (a.offset == b.offset && a.contentLength == b.contentLength))
               && ! a.map.empty() && ! b.map.empty();
    }

    constexpr double sameSample = 1.5;   // source positions this close are the same moment
}

StretchJob StretchJob::make (const Clip& clip, const TempoMap& tempo, std::shared_ptr<const AudioData> audioToUse)
{
    StretchJob job;
    job.clipIds.add (clip.getId());
    job.file = clip.getFile();
    job.audio = std::move (audioToUse);

    const auto engineRate = job.audio != nullptr ? job.audio->sampleRate : clip.getSourceRate();
    const auto ratio = engineRate / clip.getSourceRate();

    job.loop = clip.isLooping();
    if (job.loop)
    {
        job.offset = (std::int64_t) std::llround ((double) clip.getOffset() * ratio);
        job.contentLength = std::max<std::int64_t> (1, (std::int64_t) std::llround ((double) clip.getContentLength() * ratio));
    }

    job.semitones = warp::transposeOf (clip);
    const auto first = (double) (job.loop ? clip.getPhase() : clip.getOffset()) * ratio;

    for (const auto& point : warp::timeMap (clip, tempo))
        job.map.push_back ({ point.seconds * engineRate, first + point.played * ratio });

    job.outputLength = job.map.empty() ? 0 : (std::int64_t) std::llround (job.map.back().output);
    job.updateKey();
    return job;
}

void StretchJob::updateKey()
{
    Fingerprint print;
    for (const auto x : { offset, contentLength, outputLength, (std::int64_t) loop })
        print.add (x);

    print.add (semitones);
    print.add (audio != nullptr ? audio->sampleRate : 0.0);

    for (const auto& p : map)
    {
        print.add (p.output);
        print.add (p.input);
    }

    key = file + "#" + juce::String::toHexString ((juce::int64) print.value);
}

bool StretchJob::continuesInto (const StretchJob& next, std::int64_t at) const
{
    if (! sameSource (*this, next) || std::abs (at - outputLength) > 1)
        return false;

    const auto apart = next.map.front().input - map.back().input;
    return std::abs (loop ? apart - (double) contentLength * std::round (apart / (double) contentLength) : apart) <= sameSample;
}

bool StretchJob::append (const StretchJob& next, std::int64_t at)
{
    if (semitones != next.semitones || ! continuesInto (next, at))
        return false;

    // (A loop's positions carry on counting where this job's stop.)
    const auto length = (double) contentLength;
    const auto shift = loop ? length * std::round ((map.back().input - next.map.front().input) / length) : 0.0;

    for (const auto& p : next.map)
    {
        const MapPoint point { p.output + (double) at, p.input + shift };
        if (point.output > map.back().output + 0.5 && point.input > map.back().input)
            map.push_back (point);
    }

    outputLength = at + next.outputLength;
    clipIds.addArray (next.clipIds);
    updateKey();
    return true;
}

std::optional<std::int64_t> StretchJob::find (const StretchJob& part) const
{
    if (! sameSource (*this, part) || semitones != part.semitones || part.outputLength > outputLength + 1)
        return std::nullopt;

    // A loop's part may be in any of its repeats.
    const auto length = (double) contentLength;
    auto shift = loop ? length * std::ceil ((map.front().input - part.map.front().input - sameSample) / length) : 0.0;

    for (int attempt = 0; attempt < (loop ? 100 : 1); ++attempt, shift += length)
    {
        const auto first = part.map.front().input + shift, last = part.map.back().input + shift;

        if (last > map.back().input + sameSample)
            return std::nullopt;
        if (first < map.front().input - sameSample)
            continue;

        const auto at = std::llround (dsp::timestretch::outputAt (map, first));
        if (at < 0 || at + part.outputLength > outputLength + 1)
            continue;

        // The same speeds all along: compared wherever either map bends.
        const auto end = (double) (at + part.outputLength);
        const auto here = [&] (const MapPoint& p) { return std::abs (dsp::timestretch::inputAt (map, p.output + (double) at) - (p.input + shift)) <= sameSample; };
        const auto there = [&] (const MapPoint& p)
        {
            return p.output <= (double) at || p.output >= end
                   || std::abs (dsp::timestretch::inputAt (part.map, p.output - (double) at) + shift - p.input) <= sameSample;
        };

        if (std::all_of (part.map.begin(), part.map.end(), here) && std::all_of (map.begin(), map.end(), there))
            return at;
    }

    return std::nullopt;
}

std::vector<double> StretchJob::findHits() const
{
    const auto& samples = audio->samples;
    const auto fileLength = (std::int64_t) samples.getNumSamples();

    // The part of the file that plays (with a little around it).
    const auto margin = (std::int64_t) (0.1 * audio->sampleRate);
    const auto first = std::clamp<std::int64_t> (loop ? offset : (std::int64_t) map.front().input - margin, 0, fileLength);
    const auto last = std::clamp<std::int64_t> (loop ? offset + contentLength : (std::int64_t) map.back().input + margin, first, fileLength);

    if (last - first < (std::int64_t) (0.05 * audio->sampleRate))
        return {};

    // (Not a copy: it only listens.)
    const juce::AudioBuffer<float> part (const_cast<float* const*> (samples.getArrayOfReadPointers()), samples.getNumChannels(),
                                         (int) first, (int) (last - first));
    const auto found = audioonsets::detect (part, audio->sampleRate);

    std::vector<double> hits;

    if (! loop)
    {
        for (const auto& hit : found)
            hits.push_back ((double) (first + hit.sample));
    }
    else
    {
        const auto length = (double) contentLength;
        for (auto repeat = std::floor (map.front().input / length); repeat * length < map.back().input; ++repeat)
            for (const auto& hit : found)
                hits.push_back (repeat * length + (double) hit.sample);
    }

    return hits;
}

std::shared_ptr<const AudioData> StretchJob::render (const std::function<bool()>& shouldStop) const
{
    if (audio == nullptr || audio->samples.getNumSamples() == 0 || outputLength <= 0 || map.empty())
        return {};

    // The recording, by source position (a loop repeats; before and after a clip that doesn't
    // loop is the rest of its file, so the stretcher hears what's around the clip's edges).
    const auto& samples = audio->samples;
    const auto fileLength = (std::int64_t) samples.getNumSamples();

    dsp::timestretch::Source source;
    source.numChannels = std::min (2, samples.getNumChannels());
    source.length = fileLength;
    source.read = [this, &samples, fileLength] (juce::int64 from, int count, juce::AudioBuffer<float>& out)
    {
        for (int c = 0; c < out.getNumChannels(); ++c)
        {
            auto* dest = out.getWritePointer (c);
            const auto* src = samples.getReadPointer (std::min (c, samples.getNumChannels() - 1));

            for (int i = 0; i < count; ++i)
            {
                const auto at = loop ? offset + ((from + i) % contentLength + contentLength) % contentLength : from + i;
                dest[i] = at >= 0 && at < fileLength ? src[at] : 0.0f;
            }
        }
    };

    dsp::timestretch::Options options;
    options.sampleRate = audio->sampleRate;
    options.semitones = semitones;
    options.shouldStop = shouldStop;

    // Hits keep their natural speed for a moment, so drums and plucked notes stay crisp.
    const auto shaped = dsp::timestretch::keepHits (map, findHits(), audio->sampleRate);
    auto stretched = dsp::timestretch::render (source, shaped, outputLength + tailLength (audio->sampleRate), options);

    if (stretched.getNumSamples() == 0)
        return {};

    auto result = std::make_shared<AudioData>();
    result->samples = std::move (stretched);
    result->sampleRate = audio->sampleRate;
    result->sourceRate = audio->sampleRate;
    return result;
}

//==============================================================================
StretchCache::StretchCache()
    : workers (juce::ThreadPoolOptions{}.withThreadName ("Aether stretching")
                                        .withNumberOfThreads (juce::jlimit (2, 4, juce::SystemStats::getNumCpus() / 2))
                                        .withDesiredThreadPriority (juce::Thread::Priority::low))
{
}

StretchCache::~StretchCache()
{
    {
        std::lock_guard<std::mutex> guard (lock);
        for (auto& [key, entry] : entries)
            entry.stop->store (true);
    }

    workers.removeAllJobs (true, 10000);
}

StretchedAudio StretchCache::get (const StretchJob& job)
{
    std::lock_guard<std::mutex> guard (lock);

    // These clips now wait for this job only: what no clip waits for any more isn't needed.
    for (auto& [key, entry] : entries)
    {
        if (key == job.key)
            continue;

        for (const auto& id : job.clipIds)
            entry.waiting.erase (id);

        if (! entry.ready && entry.waiting.empty())
            entry.stop->store (true);
    }

    auto existing = entries.find (job.key);

    if (existing == entries.end() || (! existing->second.ready && existing->second.stop->load()))
    {
        Entry entry;
        entry.job = std::make_shared<const StretchJob> (job);
        entry.order = ++counter;

        // Part of something made before (the clip was trimmed, split or moved): that part of it.
        for (const auto& [key, other] : entries)
        {
            if (! other.ready)
                continue;

            if (const auto at = other.job->find (job))
            {
                entry.audio = other.audio;
                entry.offset = other.offset + *at;
                entry.ready = true;
                break;
            }
        }

        if (! entry.ready)
            start (entry);

        existing = entries.insert_or_assign (job.key, std::move (entry)).first;
    }

    for (const auto& id : job.clipIds)
        existing->second.waiting.insert (id);

    StretchedAudio result;

    if (existing->second.ready)
    {
        result.audio = existing->second.audio;
        result.offset = existing->second.offset;
        return result;
    }

    // Meanwhile: the clips' most recent result.
    const Entry* latest = nullptr;
    for (const auto& [key, entry] : entries)
        if (entry.ready && (latest == nullptr || entry.order > latest->order)
            && std::any_of (job.clipIds.begin(), job.clipIds.end(), [&e = entry] (const auto& id) { return e.job->clipIds.contains (id); }))
            latest = &entry;

    if (latest != nullptr)
    {
        result.audio = latest->audio;
        result.offset = latest->offset;
        result.earlier = latest->job;
    }

    return result;
}

void StretchCache::start (Entry& entry)
{
    // (The cache waits for its workers when it goes, so they can use it.)
    workers.addJob ([this, job = entry.job, stop = entry.stop]
    {
        if (stop->load())
            return;

        auto audio = job->render ([stop] { return stop->load(); });

        {
            std::lock_guard<std::mutex> guard (lock);
            auto found = entries.find (job->key);

            if (found == entries.end() || found->second.stop != stop)
                return;

            if (audio == nullptr)
            {
                entries.erase (found);   // stopped (or nothing to do): asked again, it starts again
                return;
            }

            found->second.audio = std::move (audio);
            found->second.ready = true;
            ++made;
        }

        sendChangeMessage();
    });
}

bool StretchCache::isBusy() const
{
    std::lock_guard<std::mutex> guard (lock);
    return std::any_of (entries.begin(), entries.end(), [] (const auto& e) { return ! e.second.ready && ! e.second.stop->load(); });
}

bool StretchCache::isPreparing (const juce::String& clipId) const
{
    std::lock_guard<std::mutex> guard (lock);
    return std::any_of (entries.begin(), entries.end(), [&clipId] (const auto& e)
    {
        return ! e.second.ready && ! e.second.stop->load() && e.second.waiting.count (clipId) > 0;
    });
}

void StretchCache::keepOnly (const std::set<juce::String>& inUse)
{
    std::lock_guard<std::mutex> guard (lock);

    for (auto it = entries.begin(); it != entries.end();)
    {
        if (inUse.count (it->first) == 0)
        {
            it->second.stop->store (true);
            it = entries.erase (it);
        }
        else
        {
            ++it;
        }
    }
}

void StretchCache::clear()
{
    keepOnly ({});
}

void StretchCache::waitUntilIdle()
{
    while (workers.getNumJobs() > 0)
        juce::Thread::sleep (5);
}

int StretchCache::getNumEntries() const
{
    std::lock_guard<std::mutex> guard (lock);
    return (int) entries.size();
}

} // namespace aether
