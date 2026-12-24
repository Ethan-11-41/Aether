# aether_core: everything that is not user interface. It is a library so the automated tests
# can use it without opening a window.
add_library(aether_core STATIC
    devices/AudioDeviceService.cpp
    devices/AudioDeviceService.h
    devices/DriverErrors.cpp
    devices/DriverErrors.h
    devices/LatencyInfo.cpp
    devices/LatencyInfo.h
    devices/MidiKeyboards.cpp
    devices/MidiKeyboards.h
    dsp/DrumKit.cpp
    dsp/DrumKit.h
    dsp/Biquad.h
    dsp/BrokenSamples.h
    dsp/ColourEffects.cpp
    dsp/ColourEffects.h
    dsp/Dynamics.cpp
    dsp/Dynamics.h
    dsp/Eq.cpp
    dsp/Eq.h
    dsp/Presets.h
    dsp/SpaceEffects.h
    dsp/SoundEffects.cpp
    dsp/SoundEffects.h
    dsp/TimeStretch.cpp
    dsp/TimeStretch.h
    dsp/PitchCorrection.cpp
    dsp/PitchCorrection.h
    dsp/PitchDetect.cpp
    dsp/PitchDetect.h
    dsp/NotesHeard.cpp
    dsp/NotesHeard.h
    dsp/PitchTracker.cpp
    dsp/PitchTracker.h
    dsp/Sampler.cpp
    dsp/Sampler.h
    dsp/SampleMap.h
    dsp/DrumSounds.cpp
    dsp/DrumSounds.h
    dsp/Effect.h
    dsp/Effects.cpp
    dsp/FastMath.h
    dsp/Instrument.h
    dsp/StarterSynth.cpp
    dsp/Synth.cpp
    dsp/Synth.h
    dsp/SynthPresets.cpp
    dsp/EffectTypes.cpp
    dsp/EffectTypes.h
    engine/SamplerLibrary.cpp
    engine/SamplerLibrary.h
    engine/AutomationRecorder.cpp
    engine/AutomationRecorder.h
    engine/AudioEngine.cpp
    engine/AudioFileCache.cpp
    engine/AudioFileCache.h
    engine/DrumSoundCache.cpp
    engine/DrumSoundCache.h
    engine/AudioEngine.h
    engine/Exporter.cpp
    engine/Exporter.h
    engine/KeySearch.cpp
    engine/KeySearch.h
    engine/LatencyProbe.cpp
    engine/LatencyProbe.h
    engine/Metronome.cpp
    engine/Metronome.h
    engine/SteadyDelay.h
    engine/MixerResources.cpp
    engine/MixerResources.h
    engine/MixerRouting.cpp
    engine/MixerRouting.h
    engine/Recorder.cpp
    engine/Recorder.h
    engine/RecordingRing.cpp
    engine/RecordingRing.h
    engine/Resampler.cpp
    engine/Resampler.h
    engine/TestToneGenerator.cpp
    engine/TestToneGenerator.h
    engine/TimelineSnapshot.h
    engine/StretchCache.cpp
    engine/StretchCache.h
    engine/TimelineSync.cpp
    engine/TimelineSync.h
    engine/rt/RealtimeAnnotations.h
    engine/rt/SnapshotExchange.h
    engine/rt/SpscQueue.h
    io/AppFolders.h
    io/AppLog.cpp
    io/AppLog.h
    io/SamplerImport.cpp
    io/SamplerImport.h
    io/SampleMapping.cpp
    io/SampleMapping.h
    io/SfzReader.cpp
    io/SfzReader.h
    io/AudioImport.cpp
    io/AudioImport.h
    io/Autosaver.cpp
    io/Autosaver.h
    io/JsonValueTree.cpp
    io/FileTypes.cpp
    io/FileTypes.h
    io/MidiImport.cpp
    io/MidiImport.h
    io/Mp3Encoder.cpp
    io/Mp3Encoder.h
    io/OutputFile.cpp
    io/OutputFile.h
    io/JsonValueTree.h
    io/ProjectFiles.cpp
    io/ProjectFiles.h
    io/ProjectFormat.cpp
    io/ProjectFormat.h
    io/ProjectSession.cpp
    io/ProjectSession.h
    io/RecentProjects.cpp
    io/RecentProjects.h
    model/Clip.cpp
    model/Clip.h
    model/Automation.cpp
    model/Automation.h
    model/ClipEdits.cpp
    model/ClipEdits.h
    model/DrumPatterns.cpp
    model/DrumPatterns.h
    model/SamplerSounds.cpp
    model/SamplerSounds.h
    model/EditCommands.cpp
    model/EditCommands.h
    model/Ids.h
    model/MidiClips.cpp
    model/MidiClips.h
    model/MidiTiming.cpp
    model/MidiTiming.h
    model/NoteEdits.cpp
    model/NoteEdits.h
    model/Scales.h
    model/SongKey.cpp
    model/SongKey.h
    model/Mixer.cpp
    model/Mixer.h
    model/Project.cpp
    model/Project.h
    model/Recording.cpp
    model/Recording.h
    model/TimelineEdits.cpp
    model/TimelineEdits.h
    model/Warp.cpp
    model/Warp.h
    model/Track.cpp
    model/Track.h
    model/TrackColours.h
    time/Grid.cpp
    time/Grid.h
    time/AudioOnsets.cpp
    time/AudioOnsets.h
    time/TempoDetect.cpp
    time/TempoDetect.h
    time/TempoMap.cpp
    time/TempoMap.h)

target_include_directories(aether_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(aether_core
    PUBLIC  aether_juce
    PRIVATE aether_warnings)
target_compile_definitions(aether_core PUBLIC AETHER_VERSION_STRING="${PROJECT_VERSION}")

# Time-stretching (Signalsmith Stretch) and the FFT it comes with (Signalsmith Linear; see
# CREDITS.md): only these files use them. They do a lot of number-crunching, so they are optimised
# even in Debug builds (GCC/Clang; Windows builds are Release anyway), and the libraries'
# warnings are not Aether's.
target_include_directories(aether_core SYSTEM PRIVATE
    "${signalsmith_stretch_SOURCE_DIR}/include"
    "${signalsmith_linear_SOURCE_DIR}/include")
set_source_files_properties(dsp/TimeStretch.cpp time/AudioOnsets.cpp PROPERTIES COMPILE_OPTIONS
    "$<$<CXX_COMPILER_ID:GNU,Clang>:-O2>;$<$<CXX_COMPILER_ID:MSVC>:/bigobj>")
# The pitch correction's listening is number-crunching of the same kind (Aether's own code).
set_source_files_properties(dsp/PitchCorrection.cpp dsp/PitchTracker.cpp PROPERTIES COMPILE_OPTIONS
    "$<$<CXX_COMPILER_ID:GNU,Clang>:-O2>")
set_source_files_properties(dsp/NotesHeard.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang>:-O2>;$<$<CXX_COMPILER_ID:MSVC>:/bigobj>")

# The interface font, Inter (SIL Open Font Licence 1.1; see CREDITS.md), built into the program
# so Aether looks the same on every PC.
juce_add_binary_data(aether_fonts
    HEADER_NAME AetherFonts.h
    NAMESPACE   AetherFonts
    SOURCES     "${PROJECT_SOURCE_DIR}/resources/fonts/Inter-Regular.ttf"
                "${PROJECT_SOURCE_DIR}/resources/fonts/Inter-SemiBold.ttf")

# The logo mark (for the start screen).
juce_add_binary_data(aether_images
    HEADER_NAME AetherImages.h
    NAMESPACE   AetherImages
    SOURCES     "${PROJECT_SOURCE_DIR}/resources/icon/aether-mark-white.svg")

# aether_ui: reusable interface pieces (track list, meters, look and feel). Also a library, so
# the tests can drive them without opening a window.
add_library(aether_ui STATIC
    ui/AetherLookAndFeel.cpp
    ui/AetherLookAndFeel.h
    ui/AutomationFollow.cpp
    ui/AutomationFollow.h
    ui/AutomationLanes.cpp
    ui/AutomationLanes.h
    ui/DelayedTooltipWindow.h
    ui/DeviceSettingsPanel.cpp
    ui/DeviceSettingsPanel.h
    ui/DrumEditor.cpp
    ui/DrumEditor.h
    ui/SamplerEditor.cpp
    ui/SamplerEditor.h
    ui/EffectEditor.cpp
    ui/EffectEditor.h
    ui/EffectPictures.cpp
    ui/EffectPictures.h
    ui/PitchPicture.cpp
    ui/PitchPicture.h
    ui/EffectView.cpp
    ui/EffectView.h
    ui/IconButton.cpp
    ui/KeyboardPanel.cpp
    ui/KeyboardPanel.h
    ui/IconButton.h
    ui/LatencyPanel.cpp
    ui/LatencyPanel.h
    ui/LevelMeter.cpp
    ui/LevelMeter.h
    ui/MixerComponent.cpp
    ui/MixerComponent.h
    ui/MixerControls.cpp
    ui/MixerControls.h
    ui/MessageBanner.cpp
    ui/MessageBanner.h
    ui/NumberDragField.cpp
    ui/NumberDragField.h
    ui/PianoRoll.cpp
    ui/PianoRoll.h
    ui/SafeMenu.h
    ui/ShortcutList.cpp
    ui/ShortcutList.h
    ui/SynthEditor.cpp
    ui/SynthEditor.h
    ui/Theme.h
    ui/QuantizePanel.cpp
    ui/QuantizePanel.h
    ui/TimelineComponent.cpp
    ui/TimelineComponent.h
    ui/TimelineView.h
    ui/TimingPanel.cpp
    ui/TimingPanel.h
    ui/TrackListComponent.cpp
    ui/TrackRows.cpp
    ui/TrackRows.h
    ui/TrackListComponent.h
    ui/TransportBar.cpp
    ui/TransportBar.h)

target_link_libraries(aether_ui
    PUBLIC  aether_core
    PRIVATE aether_fonts aether_warnings)

# The Aether application itself.
if(AETHER_BUILD_APP)
    juce_add_gui_app(AetherApp
        PRODUCT_NAME                  "Aether"
        VERSION                       "${PROJECT_VERSION}"
        COMPANY_NAME                  "Aether Project"
        COMPANY_WEBSITE               "https://github.com/Ethan-11-41/aether"
        BUNDLE_ID                     "io.github.ethan-11-41.aether"
        ICON_BIG                      "${PROJECT_SOURCE_DIR}/resources/icon/aether-icon-1024.png"
        ICON_SMALL                    "${PROJECT_SOURCE_DIR}/resources/icon/aether-icon-32.png"   # a simpler drawing for 16-32 px
        MICROPHONE_PERMISSION_ENABLED TRUE
        NEEDS_WEB_BROWSER             FALSE
        NEEDS_CURL                    FALSE)

    target_sources(AetherApp PRIVATE
        app/AppCommands.h
        app/AppContext.h
        app/AppSettings.h
        app/AudioSettingsComponent.cpp
        app/AudioSettingsComponent.h
        app/CrashReporter.cpp
        app/ExportDialog.cpp
        app/ExportDialog.h
        app/CrashReporter.h
        app/Main.cpp
        app/MainWindow.cpp
        app/MainWindow.h
        app/ProjectView.cpp
        app/ProjectView.h
        app/StartScreen.cpp
        app/StartScreen.h
        ui/Theme.h)

    target_link_libraries(AetherApp PRIVATE aether_ui aether_images aether_warnings
                                            $<$<PLATFORM_ID:Windows>:Dbghelp>)   # crash reports

    # "cmake --install <build> --component Aether" copies the finished program into a staging
    # folder, which the installer script (installer/aether.iss) packages into Setup.exe.
    # The "Aether" component keeps out the developer files JUCE installs (headers, build tools).
    # The MP3 encoder goes next to the program, so running it straight from the build works too.
    add_dependencies(AetherApp mp3lame)
    add_custom_command(TARGET AetherApp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:mp3lame>" "$<TARGET_FILE_DIR:AetherApp>")

    install(TARGETS AetherApp RUNTIME DESTINATION . COMPONENT Aether
                              BUNDLE  DESTINATION . COMPONENT Aether)
    install(FILES "${PROJECT_SOURCE_DIR}/LICENSE"    DESTINATION . RENAME LICENSE.txt COMPONENT Aether)
    install(FILES "${PROJECT_SOURCE_DIR}/CREDITS.md" DESTINATION . RENAME CREDITS.txt COMPONENT Aether)
    install(FILES "${PROJECT_SOURCE_DIR}/resources/fonts/Inter-LICENSE.txt" DESTINATION licenses COMPONENT Aether)
    install(FILES "${signalsmith_stretch_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses RENAME Signalsmith-Stretch-LICENSE.txt COMPONENT Aether)
    install(FILES "${signalsmith_linear_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses RENAME Signalsmith-Linear-LICENSE.txt COMPONENT Aether)
    install(FILES "${juce_SOURCE_DIR}/JUCE.spdx.json" DESTINATION licenses COMPONENT Aether)   # the code bundled inside JUCE
endif()
