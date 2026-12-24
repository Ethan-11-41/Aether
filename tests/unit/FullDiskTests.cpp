// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// A full disk (see FullDisk.h): what's written is either whole, or Aether says so and leaves nothing
// broken behind. Recording onto a full disk is in RecordingEngineTests.

#include "FullDisk.h"

#if JUCE_LINUX

#include <random>

#include <catch2/catch_test_macros.hpp>

#include "engine/Exporter.h"
#include "io/AudioImport.h"
#include "io/Mp3Encoder.h"
#include "io/ProjectFiles.h"
#include "io/ProjectSession.h"
#include "model/ClipEdits.h"
#include "model/EditCommands.h"

using namespace aether;

namespace
{
    struct TempFolder
    {
        TempFolder()    { folder.createDirectory(); }
        ~TempFolder()   { folder.deleteRecursively(); }

        int countFiles() const   { return folder.findChildFiles (juce::File::findFiles, true).size(); }

        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("aether-disk-" + juce::Uuid().toString());
    };
}

TEST_CASE ("An export that doesn't fit on the disk says so, and leaves nothing behind", "[export][disk]")
{
    TempFolder temp;
    Mp3Encoder::setLibraryFile (juce::File (AETHER_TEST_MP3LAME));

    juce::AudioBuffer<float> audio (2, 100000);
    std::mt19937 random (1);
    std::uniform_real_distribution<float> noise (-0.5f, 0.5f);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < audio.getNumSamples(); ++i)
            audio.setSample (ch, i, noise (random));

    for (const auto format : { ExportFormat::wav, ExportFormat::flac, ExportFormat::mp3 })
    {
        ExportOptions options;
        options.format = format;
        options.bitDepth = 24;
        options.sampleRate = 48000.0;
        const auto file = temp.folder.getChildFile ("Song" + options.extension());
        INFO (file.getFileName());

        REQUIRE (writeAudioFile (audio, options, file).wasOk());
        const auto size = file.getSize();

        const auto writeWithRoomFor = [&] (juce::int64 bytes)
        {
            const FullDisk disk (bytes);
            return writeAudioFile (audio, options, file);
        };

        // Full halfway, and full just before the end (which JUCE's writers don't mention).
        for (const auto room : { size / 2, size - 1 })
        {
            INFO (room << " of " << size);
            CHECK (writeWithRoomFor (room).getErrorMessage().contains ("is the disk full"));
            CHECK (temp.countFiles() == 0);
        }

        CHECK (writeWithRoomFor (size).wasOk());
        CHECK (file.getSize() == size);
        file.deleteFile();
    }
}

TEST_CASE ("A reversed copy that doesn't fit on the disk isn't used", "[audio][import][disk]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    TempFolder temp;
    const ProjectLocation location (temp.folder.getChildFile ("Song.aether"));
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    // Any WAV will do for the recording: a sound effect is at hand.
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();
    const auto clipId = addSoundEffect (project, location, "riser-noise", 1, track, 0, 48000.0).clipId;
    REQUIRE (clipId.isNotEmpty());
    const auto file = clips::findClip (project, clipId).getFile();
    const auto original = resolveClipFile (location, file);

    // The copy is 32-bit float: 8 bytes for every 6 in the 24-bit stereo original.
    for (const auto room : { original.getSize() / 2, original.getSize() * 8 / 6 - 100 })
    {
        juce::StringArray problems;
        {
            const FullDisk disk (room);
            problems = reverseClips (project, location, formats, { clipId });
        }
        REQUIRE (problems.size() == 1);
        CHECK (problems[0].contains ("is the disk full"));
        CHECK (clips::findClip (project, clipId).getFile() == file);
        CHECK (temp.countFiles() == 1);
    }

    CHECK (reverseClips (project, location, formats, { clipId }).isEmpty());
    CHECK (clips::findClip (project, clipId).getFile() != file);
}

TEST_CASE ("A sound effect that doesn't fit on the disk isn't taken for the whole one later", "[soundfx][import][disk]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    TempFolder temp;
    const ProjectLocation location (temp.folder.getChildFile ("Song.aether"));
    Project project;
    const auto track = edit::addTrack (project, TrackKind::audio).getId();

    for (const auto room : { 300000, 576000 })   // of a little over 576,000 bytes: 2 seconds, 24 bits, stereo
    {
        juce::String problem;
        {
            const FullDisk disk (room);
            problem = addSoundEffect (project, location, "riser-noise", 1, track, 0, 48000.0).problem;
        }
        CHECK (problem.contains ("is the disk full"));
        CHECK (temp.countFiles() == 0);
    }

    const auto r = addSoundEffect (project, location, "riser-noise", 1, track, 0, 48000.0);
    CHECK (r.problem.isEmpty());
    CHECK (clips::findClip (project, r.clipId).getSourceLength() == 96000);
    CHECK (resolveClipFile (location, clips::findClip (project, r.clipId).getFile()).getSize() > 576000);
}

TEST_CASE ("Saving onto a full disk says so, and keeps the saved song and its backups", "[io][disk]")
{
    TempFolder temp;
    ProjectLocation location;
    REQUIRE (projectfiles::createProjectFolder (temp.folder, "Song", location).wasOk());

    Project project ("Song");
    for (int i = 0; i < 60; ++i)
        edit::addTrack (project, TrackKind::audio);

    REQUIRE (projectfiles::save (project, location).wasOk());
    REQUIRE (projectfiles::save (project, location).wasOk());   // (now there's a backup too)
    const auto saved = location.getMainFile().loadFileAsString();
    const auto files = temp.countFiles();
    REQUIRE (saved.length() > 10000);

    edit::addTrack (project, TrackKind::midi);
    auto result = juce::Result::ok();
    {
        const FullDisk disk (saved.length() - 100);
        result = projectfiles::save (project, location);
    }
    CHECK (result.getErrorMessage().contains ("is the disk full"));
    CHECK (location.getMainFile().loadFileAsString() == saved);
    CHECK (temp.countFiles() == files);

    for (const auto& backup : location.getBackupsFolder().findChildFiles (juce::File::findFiles, false))
        CHECK (projectfiles::load (backup).result.wasOk());

    REQUIRE (projectfiles::save (project, location).wasOk());
    CHECK (location.getMainFile().loadFileAsString() != saved);
}

TEST_CASE ("Saving a copy whose recordings don't all fit makes no copy, and stays in the song", "[io][session][disk]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    TempFolder temp;
    juce::PropertySet settings;
    RecentProjects recent (settings);
    ProjectSession session (settings, recent, 0);
    REQUIRE (session.createNew (temp.folder, "Song").wasOk());

    const auto recordings = session.getLocation().getAudioFolder();
    for (const auto* name : { "Vocals 1.wav", "Guitar 1.wav" })
        REQUIRE (recordings.getChildFile (name).replaceWithText (juce::String::repeatedString ("sound", 20000)));   // 100,000 bytes
    REQUIRE (recordings.getChildFile ("Sound effects").createDirectory());
    REQUIRE (recordings.getChildFile ("Sound effects/Riser.wav").replaceWithText (juce::String::repeatedString ("sound", 40000)));

    for (const auto room : { 50000, 99999, 199999 })
    {
        INFO (room);
        auto result = juce::Result::ok();
        {
            const FullDisk disk (room);
            result = session.saveAs (temp.folder, "Copy");
        }
        CHECK (result.getErrorMessage().contains ("is the disk full"));
        CHECK (result.getErrorMessage().contains (room < 100000 ? "1.wav" : "Riser.wav"));
        CHECK_FALSE (temp.folder.getChildFile ("Copy").exists());
        CHECK (session.getLocation().getName() == "Song");
        CHECK (session.getProject()->getName() == "Song");
    }

    REQUIRE (session.saveAs (temp.folder, "Copy").wasOk());
    CHECK (session.getProject()->getName() == "Copy");
    CHECK (session.getLocation().getAudioFolder().getChildFile ("Sound effects/Riser.wav").getSize() == 200000);
    CHECK (recordings.getChildFile ("Vocals 1.wav").getSize() == 100000);
}

#endif
