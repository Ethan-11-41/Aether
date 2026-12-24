// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "Exporter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <random>
#include <set>

#include "AudioEngine.h"
#include "SamplerLibrary.h"
#include "TimelineSync.h"
#include "dsp/DrumKit.h"
#include "io/AudioImport.h"
#include "io/Mp3Encoder.h"
#include "io/OutputFile.h"
#include "model/Automation.h"
#include "model/ClipEdits.h"
#include "model/MidiClips.h"
#include "model/TimelineEdits.h"

namespace aether
{

juce::String ExportOptions::extension() const
{
    switch (format)
    {
        case ExportFormat::wav:  return ".wav";
        case ExportFormat::flac: return ".flac";
        case ExportFormat::mp3:  return ".mp3";
    }

    return ".wav";
}

ExportRange exportRange (const Project& project, bool loopRegionOnly)
{
    if (loopRegionOnly)
    {
        const auto loop = timeline::getLoop (project);
        return { loop.start, loop.end };
    }

    const auto tempo = timeline::buildTempoMap (project);
    ExportRange range;

    for (const auto& clip : clips::allClips (project))
        range.end = std::max (range.end, clip.getEnd (tempo));

    return range;
}

//==============================================================================
bool RenderCache::stretch (const std::vector<StretchJob>& jobs, const std::function<bool (float)>& progress)
{
    struct Work
    {
        const StretchJob* job;
        std::shared_ptr<const AudioData> result;
    };

    std::vector<Work> work;
    std::set<juce::String> wanted;
    std::int64_t total = 0;

    for (const auto& job : jobs)
        if (stretched.count (job.key) == 0 && wanted.insert (job.key).second)
        {
            work.push_back ({ &job, {} });
            total += job.outputLength;
        }

    if (work.empty())
        return true;

    // The longest first, so they don't end up waiting for one that started last.
    std::stable_sort (work.begin(), work.end(), [] (const Work& a, const Work& b) { return a.job->outputLength > b.job->outputLength; });

    std::atomic<bool> stop { false };
    std::atomic<int> left { (int) work.size() };
    std::atomic<std::int64_t> done { 0 };

    auto report = [this, reported = -1] (int now) mutable
    {
        if (now != reported && onStretching)
            onStretching (now);

        reported = now;
    };

    report ((int) work.size());

    // (Low priority: the app stays responsive, and can play meanwhile.)
    juce::ThreadPool workers (juce::ThreadPoolOptions{}.withThreadName ("Aether export stretching")
                                                       .withNumberOfThreads (juce::jlimit (1, 8, juce::SystemStats::getNumCpus()))
                                                       .withDesiredThreadPriority (juce::Thread::Priority::low));

    for (auto& w : work)
        workers.addJob ([&w, &stop, &left, &done]
        {
            if (! stop)
                w.result = w.job->render ([&stop] { return stop.load(); });

            done += w.job->outputLength;
            --left;
        });

    while (left > 0)
    {
        if (progress && ! progress ((float) ((double) done.load() / (double) std::max<std::int64_t> (1, total))))
        {
            stop = true;
            workers.removeAllJobs (true, -1);
            report (0);
            return false;
        }

        juce::Thread::sleep (20);
        report (left);
    }

    workers.removeAllJobs (false, -1);   // (they're done: only for the threads to let go of them)
    report (0);

    for (auto& w : work)
        stretched[w.job->key] = std::move (w.result);

    return true;
}

StretchedAudio RenderCache::find (const StretchJob& job) const
{
    const auto it = stretched.find (job.key);
    return it != stretched.end() ? StretchedAudio (it->second) : StretchedAudio();
}

//==============================================================================
juce::Result renderProject (const Project& project, const ProjectLocation& location, double sampleRate,
                            ExportRange range, bool includeTail, juce::AudioBuffer<float>& output,
                            const std::function<bool (float)>& progress, RenderCache* shared)
{
    if (range.end <= range.start)
        return juce::Result::fail ("There's nothing to export: the song has no clips (or the loop region is empty).");

    std::optional<RenderCache> own;
    auto& renderCache = shared != nullptr ? *shared : own.emplace (sampleRate);
    jassert (renderCache.files.getTargetSampleRate() == sampleRate);

    // Load every clip's audio at the export's sample rate.
    auto& cache = renderCache.files;

    for (const auto& clip : clips::allClips (project))
        if (! clip.isMidi())
            cache.getAudio (resolveClipFile (location, clip.getFile()));

    // ...the samplers' recordings...
    for (const auto& file : samplerlibrary::filesUsed (project, location.getFolder()))
        cache.getAudio (file);

    // ...and the drum pads' sounds that come from files.
    for (int t = 0; t < project.getNumTracks(); ++t)
    {
        const auto instrument = midi::instrumentOf (project, project.getTrack (t).getId());

        if (instrument[ids::type].toString() == dsp::drumkit::typeId)
            for (int pad = 0; pad < dsp::drums::numPads; ++pad)
                if (const auto sound = instrument[dsp::drumkit::soundProperty (pad)].toString();
                    sound.isNotEmpty() && ! dsp::drumkit::isBuiltIn (sound))
                    cache.getAudio (resolveClipFile (location, sound));
    }

    while (cache.isBusy())
    {
        if (progress && ! progress (0.0f))
            return juce::Result::fail ("Cancelled.");

        juce::Thread::sleep (5);
    }

    MixerResources resources;
    const auto build = [&] (const StretchResolver& stretcher)
    {
        return buildTimelineSnapshot (project, sampleRate, [&cache, &location] (const juce::String& file)
        {
            return cache.getAudio (resolveClipFile (location, file));
        }, &resources, {}, {}, location.getFolder(), stretcher);
    };

    // The clips that follow the tempo are stretched first, all together.
    std::vector<StretchJob> jobs;
    auto snapshot = build ([&jobs] (const StretchJob& job)
    {
        jobs.push_back (job);
        return StretchedAudio();
    });

    const auto tempo = snapshot->tempo;
    const auto startSample = (std::int64_t) std::llround (tempo.ticksToSeconds (range.start) * sampleRate);
    const auto endSample = (std::int64_t) std::llround (tempo.ticksToSeconds (range.end) * sampleRate);
    const auto length = (int) (endSample - startSample);
    auto stretchShare = 0.0f;   // of the progress

    if (! jobs.empty())
    {
        // About how long it takes next to the rendering (stretching a minute takes about as long
        // as playing two or three tracks of a minute).
        auto toStretch = 0.0;
        for (const auto& job : jobs)
            if (renderCache.find (job).audio == nullptr)
                toStretch += (double) job.outputLength / juce::jlimit (1, 8, juce::SystemStats::getNumCpus());

        const auto toPlay = 0.4 * (double) length * std::max (1, project.getNumTracks());
        stretchShare = (float) (toStretch / std::max (1.0, toStretch + toPlay));

        if (! renderCache.stretch (jobs, [&] (float done) { return ! progress || progress (stretchShare * done); }))
            return juce::Result::fail ("Cancelled.");

        snapshot = build ([&renderCache] (const StretchJob& job) { return renderCache.find (job); });
    }

    snapshot->loopEnabled = false;     // play straight through,
    snapshot->contentEnd = endSample;  // and nothing after it (not even in effects that listen ahead)
    const auto lead = snapshot->longestLead;

    // A private engine, playing the song from the start of the range.

    constexpr int blockSize = 512;
    AudioEngine engine;
    engine.prepare (sampleRate, blockSize);
    engine.setTimeline (std::move (snapshot));
    engine.locate (range.start);
    engine.play();

    output.setSize (2, length, false, true);
    output.clear();

    // With effects that listen ahead, the song starts a moment later: that's left out.
    for (int left = lead; left > 0; left -= blockSize)
    {
        std::array<float, blockSize> l {}, r {};
        float* outputs[] = { l.data(), r.data() };
        engine.process (nullptr, 0, outputs, 2, std::min (blockSize, left));
    }

    for (int done = 0; done < length; done += blockSize)
    {
        const auto n = std::min (blockSize, length - done);
        float* outputs[] = { output.getWritePointer (0, done), output.getWritePointer (1, done) };
        engine.process (nullptr, 0, outputs, 2, n);

        if ((done / blockSize) % 64 == 0)
        {
            engine.collectGarbage();

            if (progress && ! progress (stretchShare + (1.0f - stretchShare) * (float) done / (float) length))
                return juce::Result::fail ("Cancelled.");
        }
    }

    // The tail: what rings on after the end (reverb, echoes, released notes), until it's silent.
    if (includeTail)
    {
        engine.stop();

        const auto maxTail = (int) (sampleRate * 10.0);
        const auto quietNeeded = (int) (sampleRate * 0.5);
        juce::AudioBuffer<float> tail (2, maxTail);
        tail.clear();
        int tailLength = 0, quiet = 0, lastSound = 0;

        while (tailLength < maxTail && quiet < quietNeeded)
        {
            const auto n = std::min (blockSize, maxTail - tailLength);
            float* outputs[] = { tail.getWritePointer (0, tailLength), tail.getWritePointer (1, tailLength) };
            engine.process (nullptr, 0, outputs, 2, n);

            const auto peak = std::max (tail.getMagnitude (0, tailLength, n), tail.getMagnitude (1, tailLength, n));
            tailLength += n;

            if (peak > 1.0e-5f)   // -100 dB
            {
                quiet = 0;
                lastSound = tailLength;
            }
            else
            {
                quiet += n;
            }
        }

        if (lastSound > 0)
        {
            output.setSize (2, length + lastSound, true, true);

            for (int ch = 0; ch < 2; ++ch)
                output.copyFrom (ch, length, tail, ch, 0, lastSound);
        }
    }

    engine.collectGarbage();

    if (progress)
        progress (1.0f);

    return juce::Result::ok();
}

//==============================================================================
juce::Result writeAudioFile (const juce::AudioBuffer<float>& audio, const ExportOptions& options, const juce::File& file,
                             const std::function<bool (float)>& progress)
{
    file.getParentDirectory().createDirectory();
    constexpr int chunk = 8192;

    const auto carryOn = [&] (int done) { return ! progress || progress ((float) done / (float) std::max (1, audio.getNumSamples())); };

    if (options.format == ExportFormat::mp3)
    {
        Mp3Encoder encoder;

        if (auto result = encoder.open (file, options.sampleRate, 2, options.mp3Kbps); result.failed())
            return result;

        auto result = juce::Result::ok();

        for (int done = 0; done < audio.getNumSamples() && result.wasOk(); done += chunk)
        {
            const auto n = std::min (chunk, audio.getNumSamples() - done);
            result = carryOn (done) ? encoder.write (audio.getReadPointer (0, done), audio.getReadPointer (1, done), n)
                                    : juce::Result::fail ("Cancelled.");
        }

        if (const auto closed = encoder.close(); result.wasOk())
            result = closed;

        if (result.failed())
            file.deleteFile();   // half a song is no use

        return result;
    }

    // WAV and FLAC, through JUCE.
    std::unique_ptr<juce::AudioFormat> format;
    if (options.format == ExportFormat::flac)
        format = std::make_unique<juce::FlacAudioFormat>();
    else
        format = std::make_unique<juce::WavAudioFormat>();

    const auto floatingPoint = options.format == ExportFormat::wav && options.bitDepth == 32;
    auto writerOptions = juce::AudioFormatWriterOptions{}.withSampleRate (options.sampleRate)
                                                         .withNumChannels (2)
                                                         .withBitsPerSample (options.bitDepth);
    if (floatingPoint)
        writerOptions = writerOptions.withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

    file.deleteFile();
    OutputFile out (file);

    if (! out.isOpen())
        return juce::Result::fail ("Couldn't create " + file.getFullPathName() + ".");

    auto stream = out.createStream();
    auto writer = format->createWriterFor (stream, writerOptions);

    const auto giveUp = [&] (const juce::String& problem)
    {
        writer = nullptr;
        out.close();
        file.deleteFile();   // half a song is no use
        return juce::Result::fail (problem);
    };

    const auto diskFull = "Couldn't write " + file.getFullPathName() + " (is the disk full?).";

    if (writer == nullptr)
        return giveUp ("Couldn't write a " + juce::String (options.bitDepth) + "-bit "
                       + format->getFormatName() + " file at " + juce::String (options.sampleRate / 1000.0, 1) + " kHz.");

    // 16-bit files get a whisper of noise (TPDF dither), which hides the rounding that would
    // otherwise make quiet sounds grainy.
    const auto dither = options.bitDepth == 16;
    std::mt19937 random (12345);
    std::uniform_real_distribution<float> noise (-0.5f / 32768.0f, 0.5f / 32768.0f);
    juce::AudioBuffer<float> block (2, chunk);

    for (int done = 0; done < audio.getNumSamples(); done += chunk)
    {
        if (! carryOn (done))
            return giveUp ("Cancelled.");

        const auto n = std::min (chunk, audio.getNumSamples() - done);

        for (int ch = 0; ch < 2; ++ch)
        {
            block.copyFrom (ch, 0, audio, ch, done, n);

            if (dither)
            {
                auto* data = block.getWritePointer (ch);
                for (int i = 0; i < n; ++i)
                    data[i] += noise (random) + noise (random);
            }
        }

        if (! writer->writeFromAudioSampleBuffer (block, 0, n))
            return giveUp (diskFull);
    }

    writer = nullptr;   // finishes the file
    return out.close() ? juce::Result::ok() : giveUp (diskFull);
}

//==============================================================================
namespace
{
    /** True if a track is never heard: muted all along. (A muted track is silent everywhere, its
        sends included.) */
    bool isAlwaysMuted (const Project& project, const Track& track)
    {
        const auto mute = automation::Target::mute();

        if (! automation::isAutomated (project, track.getId(), mute))
            return track.isMuted();

        const auto points = automation::pointsOf (automation::findLane (project, track.getId(), mute));
        return std::all_of (points.begin(), points.end(), [] (const automation::Point& p) { return p.value >= 0.5f; });
    }

    /** A private copy of the project for one render, with only what's heard in it: without muted
        tracks, without recordings that don't play in the range, and for a stem without any
        track but its own (the buses stay). */
    juce::ValueTree copyForRender (const Project& project, ExportRange range, const juce::String& stemOf = {})
    {
        auto copy = project.getState().createCopy();
        auto tracks = copy.getChildWithName (ids::Tracks);
        const auto tempo = timeline::buildTempoMap (project);
        const auto from = tempo.secondsToTicks (std::max (0.0, tempo.ticksToSeconds (range.start) - 1.0));
        const auto to = tempo.secondsToTicks (tempo.ticksToSeconds (range.end) + 1.0);

        for (int i = tracks.getNumChildren(); --i >= 0;)
        {
            auto state = tracks.getChild (i);
            const auto track = project.findTrack (state[ids::id].toString());

            if (! track.isValid() || track.isBus())
                continue;

            // (A soloed track stays even if it's muted: the solo silences the others.)
            if (stemOf.isNotEmpty() ? track.getId() != stemOf : isAlwaysMuted (project, track) && ! track.isSoloed())
            {
                tracks.removeChild (i, nullptr);
                continue;
            }

            for (const auto& clip : clips::clipsOnTrack (state))
                if (! clip.isMidi() && (clip.getEnd (tempo) < from || clip.getStart() > to))
                    clip.getState().getParent().removeChild (clip.getState(), nullptr);
        }

        if (stemOf.isNotEmpty())
            for (auto track : tracks)
                track.setProperty (ids::solo, track[ids::id].toString() == stemOf, nullptr);

        return copy;
    }
}

juce::StringArray ExportJob::stemTracks (const Project& project)
{
    juce::StringArray ids;

    for (int i = 0; i < project.getNumTracks(); ++i)
    {
        const auto track = project.getTrack (i);

        if (! track.isBus() && ! isAlwaysMuted (project, track) && ! clips::clipsOnTrack (track.getState()).isEmpty())
            ids.add (track.getId());
    }

    return ids;
}

ExportJob::ExportJob (const Project& project, const ProjectLocation& projectLocation, const ExportOptions& exportOptions)
    : options (exportOptions), location (projectLocation), range (exportRange (project, exportOptions.loopRegionOnly))
{
    if (options.name.trim().isEmpty())
        options.name = project.getName();

    std::set<juce::String> planned;
    auto plan = [this, &planned] (const juce::File& folder, const juce::String& baseName)
    {
        auto name = juce::File::createLegalFileName (baseName).trim();
        auto file = folder.getChildFile (name + options.extension());

        for (int n = 2; file.exists() || planned.count (file.getFullPathName()) > 0; ++n)
            file = folder.getChildFile (name + " (" + juce::String (n) + ")" + options.extension());

        planned.insert (file.getFullPathName());
        return file;
    };

    // The mix: the project as you hear it now (mutes and solos included).
    if (options.mix)
        renders.push_back ({ "Mix", copyForRender (project, range), plan (options.folder, options.name) });

    // Stems: each track on its own (soloed), through its buses, effects and the master.
    if (options.stems)
    {
        const auto stemFolder = options.folder.getChildFile (juce::File::createLegalFileName (options.name + " stems"));

        for (const auto& id : stemTracks (project))
        {
            const auto name = project.findTrack (id).getName();
            renders.push_back ({ "Stem: " + name, copyForRender (project, range, id), plan (stemFolder, options.name + " - " + name) });
        }
    }
}

juce::String ExportJob::getCurrentStep() const
{
    const auto index = currentRender.load();

    if (! juce::isPositiveAndBelow (index, (int) renders.size()))
        return {};

    const auto stretching = stretchesLeft.load();
    return renders[(size_t) index].label + " (" + juce::String (index + 1) + " of " + juce::String ((int) renders.size()) + ")"
           + (stretching > 0 ? ", stretching clips (" + juce::String (stretching) + " to go)" : juce::String());
}

juce::Result ExportJob::run()
{
    if (renders.empty())
        return juce::Result::fail ("Nothing to export: tick the mix or stems (stems need tracks with clips that aren't muted).");

    if (range.end <= range.start)
        return juce::Result::fail ("There's nothing to export: the song has no clips (or the loop region is empty).");

    if (! options.folder.createDirectory())
        return juce::Result::fail ("Couldn't create the folder " + options.folder.getFullPathName() + ".");

    const auto count = (float) renders.size();
    RenderCache shared (options.sampleRate);
    shared.onStretching = [this] (int left) { stretchesLeft = left; };

    for (size_t i = 0; i < renders.size(); ++i)
    {
        currentRender = (int) i;
        auto project = Project::fromState (renders[i].state);
        juce::AudioBuffer<float> audio;

        const auto result = renderProject (*project, location, options.sampleRate, range, options.includeTail, audio,
                                           [this, i, count] (float done)
        {
            progress = ((float) i + done * 0.9f) / count;
            return ! cancelled.load();
        }, &shared);
        numStretched = shared.getNumStretched();

        if (result.failed())
            return result;

        const auto peak = std::max (audio.getMagnitude (0, 0, audio.getNumSamples()), audio.getMagnitude (1, 0, audio.getNumSamples()));
        const auto isMix = renders[i].label == "Mix";

        if (isMix && options.normalize && peak > 0.0f)
        {
            audio.applyGain (juce::Decibels::decibelsToGain (-1.0f) / peak);
        }
        else if (peak > 1.0f && ! (options.format == ExportFormat::wav && options.bitDepth == 32))
        {
            const auto overBy = juce::Decibels::gainToDecibels (peak);
            warnings.add (renders[i].label + " goes " + juce::String (overBy, 1) + " dB over the top, so it's clipped "
                          "(distorted) in the file. Turn the master fader down by at least that much"
                          + juce::String (isMix ? ", or tick Normalize." : "."));
        }

        const auto written = writeAudioFile (audio, options, renders[i].file, [this, i, count] (float done)
        {
            progress = ((float) i + 0.9f + done * 0.1f) / count;
            return ! cancelled.load();
        });

        if (written.failed())
            return written;

        files.add (renders[i].file);
        progress = (float) (i + 1) / count;
    }

    return juce::Result::ok();
}

} // namespace aether
