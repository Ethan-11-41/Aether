// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "AudioFileCache.h"
#include "StretchCache.h"
#include "io/ProjectFiles.h"
#include "model/Project.h"
#include "time/TempoMap.h"

namespace aether
{

enum class ExportFormat { wav, flac, mp3 };

/** What to export, and how. */
struct ExportOptions
{
    ExportFormat format = ExportFormat::wav;
    int bitDepth = 24;              // WAV: 16, 24 or 32 (floating point); FLAC: 16 or 24
    int mp3Kbps = 320;              // MP3: 128, 192, 256 or 320
    double sampleRate = 48000.0;

    bool mix = true;                // the whole song, as one file
    bool stems = false;             // one file per track (each as you'd hear it soloed)
    bool loopRegionOnly = false;    // otherwise: from the start to the end of the last clip
    bool includeTail = true;        // let reverbs, echoes and released notes ring out at the end
    bool normalize = false;         // the mix: loudest peak at -1 dB (stems are never normalized)

    juce::File folder;              // where the files go
    juce::String name;              // the mix's file name (without extension); stems add " - track name"

    juce::String extension() const;
};

/** The part of the song to export, in ticks. */
struct ExportRange
{
    Tick start = 0, end = 0;
};

/** The whole song (start to the end of the last clip), or the loop region. Empty (end == start)
    if there is nothing to export. */
ExportRange exportRange (const Project& project, bool loopRegionOnly);

/** What the renders of an export share (the mix and the stems), so that each audio file is read
    once and each clip that follows the tempo is stretched once. For one sample rate, and one
    render at a time. */
class RenderCache
{
public:
    explicit RenderCache (double sampleRate)   { files.setTargetSampleRate (sampleRate); }

    AudioFileCache files;

    /** Stretches what these jobs need and isn't here yet, on several cores. `progress` is called
        now and then with 0..1; if it returns false, this stops and returns false too. */
    bool stretch (const std::vector<StretchJob>& jobs, const std::function<bool (float)>& progress);

    /** A job's result (nothing if it hasn't been made). */
    StretchedAudio find (const StretchJob& job) const;

    /** Called with how many clips are still to be stretched, as that changes (0: all done). */
    std::function<void (int left)> onStretching;

    /** How many clips have been stretched (for the tests). */
    int getNumStretched() const noexcept   { return (int) stretched.size(); }

private:
    std::map<juce::String, std::shared_ptr<const AudioData>> stretched;   // by StretchJob::key
};

/** Renders a project offline, faster than real time, with its own private engine: exactly what
    you'd hear from `range.start` to `range.end` (plus the tail, if asked: up to 10 s, stopping
    once it's silent). Not on the UI thread (it waits for audio files to load, and for clips that
    follow the tempo to be stretched). `progress` is called with 0..1 and returns false to cancel.
    `shared` (for the same sample rate) keeps what the next render can use again. */
juce::Result renderProject (const Project& project, const ProjectLocation& location, double sampleRate,
                            ExportRange range, bool includeTail, juce::AudioBuffer<float>& output,
                            const std::function<bool (float)>& progress = {}, RenderCache* shared = nullptr);

/** Writes stereo audio in the chosen format (16-bit is dithered). `progress` is called with 0..1
    and returns false to cancel (the unfinished file is then deleted). */
juce::Result writeAudioFile (const juce::AudioBuffer<float>& audio, const ExportOptions& options, const juce::File& file,
                             const std::function<bool (float)>& progress = {});

/** An export: prepared on the UI thread (it copies the project), then run on a background thread. */
class ExportJob
{
public:
    /** Copies what's needed from the project (UI thread). */
    ExportJob (const Project& project, const ProjectLocation& location, const ExportOptions& options);

    /** Renders and writes every file (call on a background thread). */
    juce::Result run();

    void cancel() noexcept                     { cancelled = true; }
    float getProgress() const noexcept         { return progress.load(); }
    juce::String getCurrentStep() const;

    /** The files written (after run()). */
    const juce::Array<juce::File>& getFiles() const noexcept   { return files; }

    /** Notes for the person exporting, e.g. that the mix clipped. */
    const juce::StringArray& getWarnings() const noexcept      { return warnings; }

    /** The tracks that get a stem: audio and MIDI tracks with clips, not muted all along. */
    static juce::StringArray stemTracks (const Project& project);

    /** How many clips were stretched (for the tests: each once, whatever the number of stems). */
    int getNumStretched() const noexcept   { return numStretched.load(); }

private:
    struct Render
    {
        juce::String label;
        juce::ValueTree state;    // a private copy of the project, with what's heard in this render
        juce::File file;
    };

    ExportOptions options;
    ProjectLocation location;
    ExportRange range;
    std::vector<Render> renders;
    std::atomic<float> progress { 0.0f };
    std::atomic<bool> cancelled { false };
    std::atomic<int> currentRender { 0 }, stretchesLeft { 0 }, numStretched { 0 };
    juce::Array<juce::File> files;
    juce::StringArray warnings;
};

} // namespace aether
