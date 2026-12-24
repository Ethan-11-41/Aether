// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "ProjectView.h"

#include "model/Warp.h"
#include "time/AudioOnsets.h"

#include "AppCommands.h"

#include <limits>
#include <map>
#include <utility>

#include "io/AudioImport.h"
#include "model/Automation.h"
#include "model/MidiClips.h"
#include "model/MidiTiming.h"
#include "model/NoteEdits.h"
#include "model/Mixer.h"
#include "dsp/DrumKit.h"
#include "dsp/Sampler.h"
#include "io/SamplerImport.h"
#include "engine/SamplerLibrary.h"
#include "io/FileTypes.h"
#include "io/MidiImport.h"
#include "model/DrumPatterns.h"
#include "model/TimelineEdits.h"
#include "ui/AutomationFollow.h"
#include "ui/DelayedTooltipWindow.h"
#include "ui/QuantizePanel.h"

namespace aether
{

namespace
{
    constexpr int toolbarHeight = 54;
    constexpr int trackColumnWidth = 300;
}

ProjectView::ProjectView (AppContext& context, Project& projectToShow)
    : ctx (context),
      project (projectToShow),
      timelineSync (projectToShow, context.engine, context.audioFiles, [&session = context.session] { return session.getLocation(); }),
      automationRecorder (projectToShow, [&engine = context.engine] { return engine.getTransportStatus().playing; },
                          [&engine = context.engine] { return engine.getTransportStatus().position; }),
      transportBar (context.theme, projectToShow, context.engine, context.commands, context.settings.get()),
      trackList (context.theme, projectToShow)
{
    // Toolbar buttons trigger the same commands as the menus, so they share shortcuts,
    // tooltips (which show the shortcut) and enabled/disabled state.
    struct ButtonSetup { juce::TextButton& button; juce::CommandID command; const char* text; };

    for (auto& b : { ButtonSetup { undoButton,     commands::undo,          "Undo" },
                     ButtonSetup { redoButton,     commands::redo,          "Redo" },
                     ButtonSetup { addAudioButton, commands::addAudioTrack, "+ Audio" },
                     ButtonSetup { addMidiButton,  commands::addMidiTrack,  "+ MIDI" },
                     ButtonSetup { addDrumsButton, commands::addDrumTrack,  "+ Drums" },
                     ButtonSetup { addBusButton,   commands::addBus,        "+ Bus" },
                     ButtonSetup { mixerButton,    commands::toggleMixer,   "Mixer" } })
    {
        b.button.setCommandToTrigger (&ctx.commands, b.command, true);
        b.button.setButtonText (b.text);
        b.button.setWantsKeyboardFocus (false);   // keep the arrow keys working in the track list
        addAndMakeVisible (b.button);
    }

    // "+ MIDI" offers the Synth, drums, and the recorded instruments.
    addMidiButton.setCommandToTrigger (nullptr, 0, false);
    addMidiButton.setTooltip ("Add a MIDI track: the Synth (Ctrl+Shift+T), drums, or a recorded instrument (piano, strings, "
                              "woodwinds, brass, mallets...).");
    addMidiButton.onClick = [this] { showAddMidiMenu(); };

    addAndMakeVisible (transportBar);

    trackViewport.setViewedComponent (&trackList, false);
    trackViewport.setScrollBarsShown (true, false);
    addAndMakeVisible (trackViewport);

    timeline = std::make_unique<ui::TimelineComponent> (ctx.theme, project, ctx.engine, ctx.audioFiles,
                                                        [&session = ctx.session] { return session.getLocation(); },
                                                        trackViewport, trackList);
    addAndMakeVisible (*timeline);

    timeline->onImportFiles = [this] (const juce::Array<juce::File>& files, const juce::String& trackId, Tick position)
    {
        importFiles (files, trackId, position);
    };
    timeline->onImportRequested = [this] (const juce::String& trackId, Tick position) { chooseFilesToImport (trackId, position); };
    timeline->onClipSelectionChanged = [this] { ctx.commands.commandStatusChanged(); };
    timeline->onEditNotes = [this] (const juce::String& clipId) { editNotes (clipId); };
    timeline->onOpenPianoRoll = [this] (const juce::String& clipId) { showPianoRoll (clipId); };
    timeline->onFixTiming = [this] (const juce::StringArray& clipIds) { showTimingWindow (clipIds); };

    // The hits in recordings (for timing and quantize), found once per file.
    audioHits = [this, found = std::make_shared<std::map<juce::String, std::vector<audioonsets::Hit>>>()] (const Clip& clip)
    {
        const auto file = resolveClipFile (ctx.session.getLocation(), clip.getFile());

        if (const auto it = found->find (file.getFullPathName()); it != found->end())
            return it->second;

        const auto audio = ctx.audioFiles.getAudio (file);

        if (audio == nullptr)
            return std::vector<audioonsets::Hit>();   // still loading

        // Found at the engine's rate; counted in the file's own samples.
        auto hits = audioonsets::detect (audio->samples, audio->sampleRate);
        const auto ratio = clip.getSourceRate() / audio->sampleRate;
        for (auto& h : hits)
            h.sample = (juce::int64) std::llround ((double) h.sample * ratio);

        found->emplace (file.getFullPathName(), hits);
        return hits;
    };
    timeline->findHits = audioHits;
    timeline->isStretching = [this] (const juce::String& clipId) { return timelineSync.getStretchCache().isPreparing (clipId); };
    timeline->onQuantize = [this] (const juce::StringArray& clipIds)
    {
        showQuantizePanel (clipIds, juce::Rectangle<int> (1, 1) + juce::Desktop::getMousePosition());
    };
    trackList.onFixTiming = timeline->onFixTiming;
    trackList.onQuantize = timeline->onQuantize;

    // The snap grid, remembered between sessions.
    for (size_t i = 0; i < allGridSizes.size(); ++i)
        gridBox.addItem (juce::String ("Snap: ") + gridSizeName (allGridSizes[i]), (int) i + 1);

    gridBox.setTooltip ("What clips, the loop and the playhead snap to when you drag them. "
                        "Press G to switch snapping off and on. Hold Alt while dragging for exact positions.");
    gridBox.setWantsKeyboardFocus (false);
    gridBox.onChange = [this]
    {
        const auto index = gridBox.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (index, (int) allGridSizes.size()))
            timeline->setGrid (allGridSizes[(size_t) index]);
    };
    timeline->onGridChanged = [this]
    {
        const auto grid = timeline->getGrid();
        for (size_t i = 0; i < allGridSizes.size(); ++i)
            if (allGridSizes[i] == grid)
                gridBox.setSelectedId ((int) i + 1, juce::dontSendNotification);
        ctx.settings.get().setValue (gridKey, gridSizeId (grid));
        ctx.commands.commandStatusChanged();
    };
    timeline->setGrid (gridSizeFromId (ctx.settings.get().getValue (gridKey, "beat").toRawUTF8()));
    timeline->onGridChanged();
    addAndMakeVisible (gridBox);

    trackViewport.onScroll = [this] { timeline->tracksScrolled(); };

    // Recording. Recordings are corrected by the measured latency (or the driver's figure).
    recorder = std::make_unique<Recorder> (project, ctx.engine, timelineSync,
                                           [&session = ctx.session] { return session.getLocation(); },
                                           [&devices = ctx.devices] { return devices.getLatencyInfo().recordingCorrectionSamples(); },
                                           [&devices = ctx.devices] { return devices.getNumInputChannels(); },
                                           [&devices = ctx.devices]
                                           {
                                               // MIDI is late only by what you hear: the output side of the round trip.
                                               const auto info = devices.getLatencyInfo();
                                               return info.measuredRoundTripSamples >= 0
                                                          ? std::max (0, info.measuredRoundTripSamples - info.inputLatencySamples)
                                                          : info.outputLatencySamples;
                                           });
    recorder->onFinished = [this] (const juce::StringArray& clipIds)
    {
        // Recorded with the metronome: in the song's bars, so it follows the tempo if that
        // changes later (part of the same undo step as the recording).
        if (recordingWithMetronome)
            edit::setFollowTempo (project, clipIds, true, false);

        if (! clipIds.isEmpty())
            timeline->selectClips (clipIds);

        ctx.commands.commandStatusChanged();
        offerTimingAfterRecording (clipIds);
    };
    recorder->onProblem = [this] (const juce::String& problem) { showProblem ("Recording", problem); };
    recorder->askToKeep = [this] (std::function<void (bool)> answer)
    {
        keepAnswer = std::move (answer);
        keepBox = juce::AlertWindow::showScopedAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::QuestionIcon)
                .withTitle ("Keep this recording?")
                .withMessage ("Punch in/out is on, so only what you play inside the loop region is recorded, and there's nothing "
                              "of this recording in there.\n\nDo you want to keep all of it anyway, where you played it? (To record "
                              "everywhere again, turn Punch in/out off: its button is next to Loop, or press P.)")
                .withButton ("Keep it", 0)   // (Escape, too)
                .withButton ("Delete it", 1)
                .withAssociatedComponent (this),
            [this] (int result)
            {
                if (auto answered = std::exchange (keepAnswer, nullptr))
                    answered (result != 1);
            });
    };
    recorder->restartSoundCard = [&devices = ctx.devices] { devices.restartDevice(); };

    timeline->liveRecording = [this]
    {
        ui::TimelineComponent::LiveRecording live;
        const auto range = recorder->getRangeToKeep();
        const auto rate = ctx.engine.getCurrentSampleRate();

        if (! range.isEmpty() && rate > 0.0)
        {
            const auto tempo = timeline::buildTempoMap (project);
            live.trackIds = recorder->getRecordingTracks();
            live.start = tempo.secondsToTicks ((double) range.getStart() / rate);

            if (range.getEnd() < std::numeric_limits<std::int64_t>::max())
                live.end = tempo.secondsToTicks ((double) range.getEnd() / rate);
        }

        return live;
    };

    trackList.inputChannelCount = [&devices = ctx.devices] { return devices.getNumInputChannels(); };

    trackList.onOpenInstrument = [this] (const juce::String& trackId)
    {
        if (drumpattern::isDrumTrack (project, trackId))
            showDrumKit (trackId);
        else if (midi::instrumentOf (project, trackId)[ids::type].toString() == dsp::sampler::typeId)
            showSampler (trackId);
        else
            showSynth (trackId);
    };

    // Audio or MIDI files dropped on a track header go onto that track, at the playhead.
    trackList.canImport = [this] (const juce::File& file) { return filetypes::isImportable (file, ctx.audioFiles.getWildcard()); };
    trackList.onImportFiles = [this] (const juce::Array<juce::File>& files, const juce::String& trackId)
    {
        importFiles (files, trackId, ctx.engine.getTransportStatus().position);
    };

    // Automation: controls show automated values where the playhead is; while Write automation
    // is on, a control held with the mouse keeps writing its value.
    ui::automationfollow::setPlayhead ([&engine = ctx.engine] { return engine.getTransportStatus().position; });
    automationRecorder.controlHeld = [] { return juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown(); };

    // The mixer, below the timeline.
    mixer = std::make_unique<ui::MixerComponent> (ctx.theme, project, trackList);
    mixer->onMinimumHeightChanged = [this] { resized(); };   // more effects on a channel: taller strips
    mixer->onOpenEffect = [this] (const juce::String& insertId) { showEffect (insertId); };
    addChildComponent (*mixer);
    divider.theme = &ctx.theme;
    divider.onDragStart = [this] { heightAtDragStart = mixerHeight; };
    divider.onDrag = [this] (int distance)
    {
        const auto minimum = mixer->getMinimumHeight();
        mixerHeight = juce::jlimit (minimum, std::max (minimum, getHeight() - 300), heightAtDragStart + distance);
        ctx.settings.get().setValue (mixerHeightKey, mixerHeight);
        resized();
    };
    addChildComponent (divider);
    mixerHeight = ctx.settings.get().getIntValue (mixerHeightKey, 340);
    setMixerVisible (ctx.settings.get().getBoolValue (mixerVisibleKey, false));

    // The on-screen keyboard, at the very bottom.
    keyboard = std::make_unique<ui::KeyboardPanel> (ctx.theme, [&engine = ctx.engine] (const juce::MidiMessage& m) { engine.sendLiveMidi (m); });
    addChildComponent (*keyboard);
    setKeyboardVisible (ctx.settings.get().getBoolValue (keyboardVisibleKey, false));

    midiLight.theme = &ctx.theme;
    addAndMakeVisible (midiLight);

    trackList.onSelectionChanged = [this]
    {
        ctx.commands.commandStatusChanged();
        timeline->tracksScrolled();   // repaint the lanes: the selected ones are highlighted
        mixer->selectionChanged();
        timelineSync.setFocusedTrack (trackList.getSelectedTrackId());   // a MIDI keyboard plays the selected track

        // On a drum track, the computer keys play the pads (C2 upwards: A is the kick, S the snare,
        // T Y U the hi-hats); the octave you had comes back on other tracks.
        const auto drums = drumpattern::isDrumTrack (project, trackList.getSelectedTrackId());

        if (drums && octaveBeforeDrums < 0)
        {
            octaveBeforeDrums = keyboard->getOctave();
            keyboard->setOctave (2);
        }
        else if (! drums && octaveBeforeDrums >= 0)
        {
            keyboard->setOctave (octaveBeforeDrums);
            octaveBeforeDrums = -1;
        }
    };
    timelineSync.setFocusedTrack (trackList.getSelectedTrackId());

    startTimerHz (30);   // the level meters
}

void ProjectView::setKeyboardVisible (bool shouldBeVisible)
{
    keyboardVisible = shouldBeVisible;
    keyboard->setVisible (keyboardVisible);
    ctx.settings.get().setValue (keyboardVisibleKey, keyboardVisible);
    resized();
    ctx.commands.commandStatusChanged();
}

void ProjectView::finishRecording()
{
    recorder->finishNow();

    // Still being asked whether to keep the last one? There's no time for that now: it's kept.
    if (auto answered = std::exchange (keepAnswer, nullptr))
    {
        keepBox.close();
        answered (true);
    }
}

void ProjectView::toggleRecording()
{
    if (recorder->isActive())
    {
        recorder->stop();
        return;
    }

    recordingWithMetronome = ctx.engine.isMetronomeEnabled();
    const auto problem = recorder->start();

    if (problem.isNotEmpty())
        showProblem ("Can't record yet", problem);
}

void ProjectView::showProblem (const juce::String& title, const juce::String& message)
{
    messageBox = juce::AlertWindow::showScopedAsync (juce::MessageBoxOptions()
                                                         .withIconType (juce::MessageBoxIconType::InfoIcon)
                                                         .withTitle (title)
                                                         .withMessage (message)
                                                         .withButton ("OK", 0)
                                                         .withAssociatedComponent (this),
                                                     nullptr);
}

void ProjectView::findSongKey()
{
    keySearch.start (project, ctx.session.getLocation(), [this] (const KeySearch::Result& result)
    {
        if (! result.found)
        {
            showProblem ("No key found", result.describe());
            return;
        }

        edit::setSongKey (project, result.found->key);

        if (! result.found->sure)
            showProblem ("Not quite sure", result.describe() + "\n\nIt's set to " + result.found->key.getName()
                                               + " now. If notes that sound right are shaded in the piano roll, choose "
                                               + result.found->next.getName() + " instead.");
    });
}

void ProjectView::setMixerVisible (bool shouldBeVisible)
{
    mixerVisible = shouldBeVisible;
    mixer->setVisible (mixerVisible);
    divider.setVisible (mixerVisible);
    mixerButton.setToggleState (mixerVisible, juce::dontSendNotification);
    ctx.settings.get().setValue (mixerVisibleKey, mixerVisible);
    resized();
    ctx.commands.commandStatusChanged();
}

void ProjectView::startPatternPlay()
{
    if (drumEditor == nullptr)
        return;

    const auto range = drumEditor->getPatternRange();
    if (range.isEmpty())
        return;

    const auto status = ctx.engine.getTransportStatus();

    if (! patternPlaying)
    {
        // Afterwards, the playhead goes back to where it was.
        positionBeforePattern = status.position;

        if (status.playing)
            ctx.engine.stop();
    }

    const PartLoop loop { drumEditor->getTrackId(), range.getStart(), range.getEnd(), ! drumEditor->playsWithSong() };
    const auto changed = ! (timelineSync.getPartLoop() == loop);
    timelineSync.setPartLoop (loop);

    if (! patternPlaying || changed)
    {
        // From the start of the pattern (or, if only "With song" changed, carrying on).
        if (! patternPlaying || status.position < range.getStart() || status.position >= range.getEnd())
            ctx.engine.locate (range.getStart());

        ctx.engine.play();
    }

    if (! patternPlaying)
    {
        patternPlaying = true;
        patternSeenPlaying = false;
        patternStartTime = juce::Time::getMillisecondCounterHiRes();
    }

    drumEditor->setPatternPlaying (true);
}

void ProjectView::stopPatternPlay()
{
    if (! patternPlaying)
        return;

    patternPlaying = false;
    ctx.engine.stop();
    timelineSync.setPartLoop ({});
    ctx.engine.locate (positionBeforePattern);

    if (drumEditor != nullptr)
        drumEditor->setPatternPlaying (false);
}

void ProjectView::followPatternPlay()
{
    if (! patternPlaying)
        return;

    // Stopped from elsewhere (Space in the main window, the transport's Stop): back to normal.
    const auto status = ctx.engine.getTransportStatus();
    const auto running = status.playing || status.countingIn;
    patternSeenPlaying = patternSeenPlaying || running;

    if (drumEditor == nullptr
        || (! running && (patternSeenPlaying || juce::Time::getMillisecondCounterHiRes() - patternStartTime > 1500.0)))
    {
        stopPatternPlay();
        return;
    }

    // The pattern changed length, or another one is shown: follow it.
    const auto range = drumEditor->getPatternRange();

    if (range.isEmpty())
        stopPatternPlay();
    else
        timelineSync.setPartLoop ({ drumEditor->getTrackId(), range.getStart(), range.getEnd(), ! drumEditor->playsWithSong() });
}

void ProjectView::timerCallback()
{
    followPatternPlay();
    automationRecorder.update (juce::Time::getMillisecondCounterHiRes() / 1000.0);
    followAutomation();

    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto elapsed = lastMeterTime > 0.0 ? (float) ((now - lastMeterTime) / 1000.0) : 0.0f;
    lastMeterTime = now;

    // Each channel's peak is taken once per frame and shared by the track headers and the mixer.
    std::map<juce::String, std::pair<float, float>> peaks;
    auto peaksOf = [this, &peaks] (const juce::String& channelId)
    {
        auto it = peaks.find (channelId);
        if (it == peaks.end())
            it = peaks.emplace (channelId, timelineSync.takeChannelPeaks (channelId)).first;
        return it->second;
    };

    trackList.updateMeters (peaksOf, elapsed);

    // The MIDI light: on for a moment after each message.
    if (const auto activity = ctx.engine.getMidiActivity(); activity != lastMidiActivity)
    {
        lastMidiActivity = activity;
        midiLitUntil = now + 150.0;
    }

    if (const auto lit = now < midiLitUntil; lit != midiLight.lit)
    {
        midiLight.lit = lit;
        midiLight.repaint();
    }

    // Clips being stretched say so (until they're ready).
    if (const auto stretching = timelineSync.getStretchCache().isBusy(); stretching != wasStretching)
    {
        wasStretching = stretching;
        timeline->repaint();
    }

    if (++tooltipRefresh % 60 == 0)
    {
        const auto inputs = ctx.devices.getEnabledMidiInputNames();
        midiLight.setTooltip (inputs.isEmpty() ? "No MIDI keyboard found. Connect one (e.g. by USB), or use the on-screen keyboard (View menu)."
                                               : "MIDI keyboards: " + inputs.joinIntoString (", ") + ". This lights up when they send notes.");
    }

    if (mixerVisible)
        mixer->updateMeters (peaksOf, elapsed);
}

void ProjectView::followAutomation()
{
    // Automated controls show the lane's value: redraw them as the playhead moves (only when
    // something is automated).
    const auto position = ctx.engine.getTransportStatus().position;

    if (position == lastAutomationTick)
        return;

    lastAutomationTick = position;
    bool any = false;

    for (int t = 0; t < project.getNumTracks() && ! any; ++t)
        for (const auto& lane : automation::lanesOf (project, project.getTrack (t).getId()))
            any = any || lane.getChildWithName (ids::AutomationPoint).isValid();

    if (! any)
        return;

    trackList.repaint();

    if (mixerVisible)
        mixer->repaint();

    for (auto& w : effectWindows)
        if (w.view != nullptr)
            w.view->repaint();

    for (juce::Component* editor : { (juce::Component*) synthEditor, (juce::Component*) samplerEditor, (juce::Component*) drumEditor })
        if (editor != nullptr)
            editor->repaint();
}

void ProjectView::importFiles (const juce::Array<juce::File>& allFiles, const juce::String& trackId, Tick position)
{
    // MIDI files become MIDI tracks; everything else is imported as audio.
    juce::Array<juce::File> files;
    juce::StringArray midiClips, midiProblems;

    for (const auto& file : allFiles)
    {
        if (! isMidiFile (file))
        {
            files.add (file);
            continue;
        }

        const auto index = project.indexOfTrack (trackList.getSelectedTrackId());
        const auto midiResult = importMidiFile (project, file, position, index >= 0 ? index + 1 : -1, trackId);
        midiClips.addArray (midiResult.clipIds);

        if (midiResult.problem.isNotEmpty())
            midiProblems.add (midiResult.problem);
        else if (! midiResult.trackIds.isEmpty())
            trackList.selectTrack (midiResult.trackIds[0]);

        // The project already had music in it, so its tempo wasn't changed: ask.
        const auto map = timeline::buildTempoMap (project);
        const auto current = map.tempoAt (position);

        if (midiResult.problem.isEmpty() && ! midiResult.tempoTaken && midiResult.fileTempo > 0.0
            && std::abs (midiResult.fileTempo - current) > 0.05)
        {
            const auto fileTempo = midiResult.fileTempo;
            const auto point = map.tempoPointIndexAt (position);
            juce::Component::SafePointer<ProjectView> safeThis (this);

            messageBox = juce::AlertWindow::showScopedAsync (
                juce::MessageBoxOptions()
                    .withIconType (juce::MessageBoxIconType::QuestionIcon)
                    .withTitle ("Use the MIDI file's tempo?")
                    .withMessage (file.getFileName() + " was written at " + juce::String (fileTempo, 1) + " BPM; this song is at "
                                  + juce::String (current, 1) + " BPM.\n\nThe notes keep their place in the bars either way: "
                                  "the tempo only changes how fast everything plays (recordings that follow the song's "
                                  "tempo are stretched to match, the others play at their own speed).")
                    .withButton ("Use " + juce::String (fileTempo, 1) + " BPM", 1)
                    .withButton ("Keep " + juce::String (current, 1) + " BPM", 0)
                    .withAssociatedComponent (this),
                [safeThis, fileTempo, point] (int result)
                {
                    if (safeThis != nullptr && result == 1)
                        edit::setTempo (safeThis->project, point, fileTempo);
                });
        }
    }

    if (! midiClips.isEmpty())
        timeline->selectClips (midiClips);

    if (! midiProblems.isEmpty())
        showProblem ("MIDI file not imported", midiProblems.joinIntoString ("\n"));

    if (files.isEmpty())
        return;

    const auto result = importAudioFiles (project, ctx.session.getLocation(), ctx.audioFiles.getFormats(), files, trackId, position);

    if (! result.clipIds.isEmpty())
    {
        timeline->selectClips (result.clipIds);
        trackList.selectTrack (result.trackIds[0]);
    }

    if (! result.problems.isEmpty())
    {
        juce::Logger::writeToLog ("Import problems: " + result.problems.joinIntoString ("; "));
        messageBox = juce::AlertWindow::showScopedAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle (result.clipIds.isEmpty() ? "Nothing was imported" : "Some files weren't imported")
                .withMessage (result.problems.joinIntoString ("\n")
                              + "\n\nAether can import WAV, AIFF, FLAC, MP3 and Ogg Vorbis files.")
                .withButton ("OK", 0)
                .withAssociatedComponent (this),
            nullptr);
    }
}

void ProjectView::chooseFilesToImport (const juce::String& trackId, Tick position)
{
    fileChooser = std::make_unique<juce::FileChooser> ("Import audio or MIDI files",
                                                       juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                       ctx.audioFiles.getWildcard() + ";*.mid;*.midi");
    juce::Component::SafePointer<ProjectView> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectMultipleItems,
                              [safeThis, trackId, position] (const juce::FileChooser& chooser)
    {
        if (safeThis != nullptr && ! chooser.getResults().isEmpty())
            safeThis->importFiles (chooser.getResults(), trackId, position);
    });
}

namespace
{
    /** The piano roll's (and the Synth's) window: it doesn't block the main window, and Aether's
        shortcuts (Space, Ctrl+Z...) work in it too. */
    class PianoRollWindow final : public juce::DocumentWindow
    {
    public:
        PianoRollWindow (juce::Colour background, std::function<void()> whenClosed)
            : juce::DocumentWindow ("Piano roll", background, juce::DocumentWindow::allButtons),
              onClosed (std::move (whenClosed))
        {
        }

        void closeButtonPressed() override   { onClosed(); }

    private:
        std::function<void()> onClosed;
        ui::DelayedTooltipWindow tooltips { this };
    };
}

void ProjectView::showSynth (const juce::String& trackId)
{
    if (synthWindow == nullptr)
    {
        juce::Component::SafePointer<ProjectView> safeThis (this);
        auto window = std::make_unique<PianoRollWindow> (ctx.theme.background, [safeThis]
        {
            juce::MessageManager::callAsync ([safeThis]
            {
                if (safeThis != nullptr)
                {
                    safeThis->synthEditor = nullptr;
                    safeThis->synthWindow = nullptr;
                }
            });
        });

        auto editor = std::make_unique<ui::SynthEditor> (ctx.theme, project, trackId);
        synthEditor = editor.get();
        synthEditor->playNote = [safeThis] (int pitch, int velocity, bool on)
        {
            if (safeThis != nullptr && safeThis->synthEditor != nullptr)
                safeThis->ctx.engine.sendPreviewNote (safeThis->synthEditor->getTrackId(), pitch, velocity, on);
        };
        synthEditor->onTitleChanged = [safeThis]
        {
            if (safeThis != nullptr && safeThis->synthWindow != nullptr && safeThis->synthEditor != nullptr)
                safeThis->synthWindow->setName (safeThis->synthEditor->getTitle());
        };

        window->setUsingNativeTitleBar (true);
        window->setResizable (true, false);
        window->setResizeLimits (760, 520, 4000, 3000);
        window->setContentOwned (editor.release(), true);
        window->addKeyListener (ctx.commands.getKeyMappings());
        window->centreAroundComponent (this, window->getWidth(), window->getHeight());
        window->setVisible (true);
        synthWindow = std::move (window);
    }

    synthEditor->setTrack (trackId);
    synthWindow->setName (synthEditor->getTitle());

    // Playing the keyboard plays this track, so you hear the changes.
    trackList.focusTrack (trackId);
    synthWindow->toFront (true);
    synthEditor->focusKeyboard();
}

void ProjectView::showPianoRoll (const juce::String& clipId)
{
    if (pianoRollWindow == nullptr)
    {
        juce::Component::SafePointer<ProjectView> safeThis (this);
        auto window = std::make_unique<PianoRollWindow> (ctx.theme.background, [safeThis]
        {
            // Closed a moment later, not from inside the window's own callback.
            juce::MessageManager::callAsync ([safeThis]
            {
                if (safeThis != nullptr)
                {
                    safeThis->pianoRoll = nullptr;
                    safeThis->pianoRollWindow = nullptr;
                }
            });
        });

        auto roll = std::make_unique<ui::PianoRoll> (ctx.theme, project, ctx.engine);
        pianoRoll = roll.get();
        pianoRoll->onClipChanged = [safeThis]
        {
            if (safeThis == nullptr || safeThis->pianoRoll == nullptr || safeThis->pianoRollWindow == nullptr)
                return;

            const auto clip = clips::findClip (safeThis->project, safeThis->pianoRoll->getClipId());
            safeThis->pianoRollWindow->setName (clip.isValid() ? "Piano roll - " + clip.getName() : juce::String ("Piano roll"));
        };
        pianoRoll->onFindKey = [safeThis]
        {
            if (safeThis != nullptr)
                safeThis->findSongKey();
        };

        window->setUsingNativeTitleBar (true);
        window->setResizable (true, false);
        window->setResizeLimits (720, 420, 8000, 6000);
        window->setContentOwned (roll.release(), true);
        window->addKeyListener (ctx.commands.getKeyMappings());
        window->centreAroundComponent (this, window->getWidth(), window->getHeight());
        window->setVisible (true);
        pianoRollWindow = std::move (window);
    }

    pianoRoll->setClip (clipId);

    // The keyboard and the on-screen keyboard play the same instrument as the notes being edited.
    if (const auto clip = clips::findClip (project, clipId); clip.isValid())
        trackList.focusTrack (clip.getTrackState()[ids::id].toString());

    pianoRollWindow->toFront (true);
    pianoRoll->grabKeyboardFocus();
}

void ProjectView::showTimingWindow (const juce::StringArray& clipIds)
{
    const auto usable = miditiming::usableClips (project, clipIds);

    if (usable.isEmpty())
    {
        showProblem ("Fix timing", "Choose a MIDI clip or a recording you played (right-click it), or select some. Repeating "
                                   "patterns (like drum patterns) and looping clips are already in time.");
        return;
    }

    // One timing window at a time: a new choice of clips replaces the old one.
    timingPanel = nullptr;
    timingWindow = nullptr;

    juce::Component::SafePointer<ProjectView> safeThis (this);
    const auto close = [safeThis]
    {
        // Closed a moment later, not from inside the window's own callback.
        juce::MessageManager::callAsync ([safeThis]
        {
            if (safeThis != nullptr)
            {
                safeThis->timingPanel = nullptr;
                safeThis->timingWindow = nullptr;
            }
        });
    };

    auto window = std::make_unique<PianoRollWindow> (ctx.theme.background, close);
    auto panel = std::make_unique<ui::TimingPanel> (ctx.theme, project, usable, ctx.settings.get().getBoolValue (offerTimingKey, false),
                                                    audioHits);
    timingPanel = panel.get();
    timingPanel->onClose = close;
    timingPanel->onOfferChanged = [safeThis] (bool offer)
    {
        if (safeThis != nullptr)
            safeThis->ctx.settings.get().setValue (offerTimingKey, offer);
    };

    window->setName ("Fix timing");
    window->setUsingNativeTitleBar (true);
    window->setResizable (true, false);
    window->setResizeLimits (760, 680, 4000, 1200);
    window->setContentOwned (panel.release(), true);
    window->addKeyListener (ctx.commands.getKeyMappings());
    window->centreAroundComponent (this, window->getWidth(), window->getHeight());
    window->setVisible (true);
    timingWindow = std::move (window);
    timingWindow->toFront (true);
}

void ProjectView::offerTimingAfterRecording (const juce::StringArray& clipIds)
{
    // Only when asked for (in the timing window), for MIDI played without the metronome.
    if (recordingWithMetronome || ! ctx.settings.get().getBoolValue (offerTimingKey, false))
        return;

    juce::StringArray played;
    for (const auto& id : miditiming::usableClips (project, clipIds))
        if (midi::audibleNotes (clips::findClip (project, id)).size() >= 8)
            played.add (id);

    if (! played.isEmpty())
        showTimingWindow (played);
}

void ProjectView::showQuantizePanel (const juce::StringArray& clipIds, juce::Rectangle<int> screenArea)
{
    juce::StringArray midiClips, recordings;
    for (const auto& id : clipIds)
        if (const auto clip = clips::findClip (project, id); clip.isValid())
            (clip.isMidi() ? midiClips : recordings).add (id);

    if (midiClips.isEmpty() && recordings.isEmpty())
    {
        showProblem ("Quantize", "Select one or more clips (or a track) first.");
        return;
    }

    if (screenArea.isEmpty())
        screenArea = juce::Rectangle<int> (timeline->getScreenX() + timeline->getWidth() / 2, timeline->getScreenY() + 40, 1, 1);

    const auto count = midiClips.size() + recordings.size();
    const auto what = count == 1 ? "\"" + clips::findClip (project, midiClips.isEmpty() ? recordings[0] : midiClips[0]).getName() + "\""
                                 : juce::String (count) + " clips";
    juce::Component::SafePointer<ProjectView> safeThis (this);

    auto panel = std::make_unique<ui::QuantizePanel> (
        ctx.theme, ui::QuantizeSettings::fromString (ctx.settings.get().getValue (quantizeKey)), what,
        [safeThis, midiClips, recordings] (const ui::QuantizeSettings& settings)
        {
            if (safeThis == nullptr)
                return;

            safeThis->ctx.settings.get().setValue (quantizeKey, settings.toString());

            const auto notes = ! midiClips.isEmpty()
                               && edit::quantizeClips (safeThis->project, midiClips, settings.grid, settings.strength, settings.swing, settings.ends);

            // Recordings: their hits, through warp markers (one undo step with the notes).
            if (! recordings.isEmpty())
                edit::quantizeAudioClips (safeThis->project, recordings, safeThis->audioHits, settings.grid, settings.strength,
                                          settings.swing, ! notes);
        });

    juce::CallOutBox::launchAsynchronously (std::move (panel), screenArea, nullptr);
}

juce::StringArray ProjectView::clipsToTime() const
{
    juce::StringArray result;

    for (const auto& id : timeline->getSelectedClips())
        if (const auto clip = clips::findClip (project, id); clip.isValid())
            result.add (id);

    if (! result.isEmpty())
        return result;

    for (const auto& trackId : trackList.getSelectedTrackIds())
        for (const auto& clip : clips::clipsOnTrack (project.findTrack (trackId).getState()))
            result.add (clip.getId());

    return result;
}

void ProjectView::showSampler (const juce::String& trackId)
{
    if (samplerWindow == nullptr)
    {
        juce::Component::SafePointer<ProjectView> safeThis (this);
        auto window = std::make_unique<PianoRollWindow> (ctx.theme.background, [safeThis]
        {
            juce::MessageManager::callAsync ([safeThis]
            {
                if (safeThis != nullptr)
                {
                    safeThis->samplerEditor = nullptr;
                    safeThis->samplerWindow = nullptr;
                }
            });
        });

        auto editor = std::make_unique<ui::SamplerEditor> (ctx.theme, project, trackId);
        samplerEditor = editor.get();
        samplerEditor->playNote = [safeThis] (int pitch, int velocity, bool on)
        {
            if (safeThis != nullptr && safeThis->samplerEditor != nullptr)
                safeThis->ctx.engine.sendPreviewNote (safeThis->samplerEditor->getTrackId(), pitch, velocity, on);
        };
        samplerEditor->onTitleChanged = [safeThis]
        {
            if (safeThis != nullptr && safeThis->samplerWindow != nullptr && safeThis->samplerEditor != nullptr)
                safeThis->samplerWindow->setName (safeThis->samplerEditor->getTitle());
        };
        samplerEditor->projectFolder = [safeThis]
        {
            return safeThis != nullptr ? safeThis->ctx.session.getLocation().getFolder() : juce::File();
        };
        samplerEditor->loadingProgress = [safeThis]
        {
            if (safeThis == nullptr || safeThis->samplerEditor == nullptr)
                return std::pair<int, int> { 0, 0 };

            return samplerlibrary::loadingProgress (safeThis->project, safeThis->samplerEditor->getTrackId(),
                                                    safeThis->ctx.session.getLocation().getFolder(), safeThis->ctx.audioFiles);
        };
        samplerEditor->onImportFiles = [safeThis] (const juce::Array<juce::File>& files)
        {
            if (safeThis != nullptr && safeThis->samplerEditor != nullptr)
                safeThis->importSamplerFiles (safeThis->samplerEditor->getTrackId(), files);
        };
        samplerEditor->onChooseFiles = [safeThis]
        {
            if (safeThis != nullptr && safeThis->samplerEditor != nullptr)
                safeThis->chooseSamplerFiles (safeThis->samplerEditor->getTrackId());
        };

        window->setUsingNativeTitleBar (true);
        window->setResizable (true, false);
        window->setResizeLimits (960, 520, 4000, 3000);
        window->setContentOwned (editor.release(), true);
        window->addKeyListener (ctx.commands.getKeyMappings());
        window->centreAroundComponent (this, window->getWidth(), window->getHeight());
        window->setVisible (true);
        samplerWindow = std::move (window);
    }

    samplerEditor->setTrack (trackId);
    samplerWindow->setName (samplerEditor->getTitle());
    trackList.focusTrack (trackId);
    samplerWindow->toFront (true);
    samplerEditor->focusKeyboard();
}

void ProjectView::showEffect (const juce::String& insertId)
{
    if (! aether::mixer::findInsert (project, insertId).isValid())
        return;

    if (auto* view = findEffectView (insertId))
    {
        view->getTopLevelComponent()->toFront (true);
        return;
    }

    juce::Component::SafePointer<ProjectView> safeThis (this);
    auto window = std::make_unique<PianoRollWindow> (ctx.theme.background, [safeThis, insertId]
    {
        juce::MessageManager::callAsync ([safeThis, insertId]
        {
            if (safeThis != nullptr)
                safeThis->closeEffectWindow (insertId);
        });
    });

    auto view = std::make_unique<ui::EffectView> (ctx.theme, project, insertId);
    auto* raw = view.get();
    raw->meter = [safeThis, insertId] { return safeThis != nullptr ? safeThis->timelineSync.effectMeter (insertId) : 0.0f; };
    raw->pitchMoments = [safeThis, insertId] (std::int64_t position, std::vector<dsp::PitchMoment>& moments)
    {
        return safeThis != nullptr ? safeThis->timelineSync.pitchMoments (insertId, position, moments) : position;
    };
    raw->findKey = [safeThis, insertId] (std::function<void (const KeySearch::Result&)> done)
    {
        if (safeThis == nullptr)
            return;

        // Each window looks for itself, so one never takes the answer from another.
        for (auto& w : safeThis->effectWindows)
            if (w.view != nullptr && w.view->getInsertId() == insertId)
            {
                if (w.keySearch == nullptr)
                    w.keySearch = std::make_unique<KeySearch> (safeThis->ctx.audioFiles);

                w.keySearch->start (safeThis->project, safeThis->ctx.session.getLocation(), std::move (done));
            }
    };
    raw->onTitleChanged = [safeThis, insertId]
    {
        if (safeThis != nullptr)
            if (auto* v = safeThis->findEffectView (insertId))
                if (auto* w = v->findParentComponentOfClass<juce::DocumentWindow>())
                    w->setName (v->getTitle());
    };
    raw->onEffectRemoved = [safeThis, insertId]
    {
        juce::MessageManager::callAsync ([safeThis, insertId]
        {
            if (safeThis != nullptr)
                safeThis->closeEffectWindow (insertId);
        });
    };

    window->setName (raw->getTitle());
    window->setUsingNativeTitleBar (true);
    window->setResizable (true, false);
    window->setResizeLimits (640, 460, 4000, 3000);
    window->setContentOwned (view.release(), true);
    window->addKeyListener (ctx.commands.getKeyMappings());

    // Each new one a little lower and to the right of the last, so they don't hide each other.
    const auto offset = 28 * (int) (effectWindows.size() % 6);
    window->centreAroundComponent (this, window->getWidth(), window->getHeight());
    window->setTopLeftPosition (window->getPosition().translated (offset, offset));
    window->setVisible (true);
    window->toFront (true);
    effectWindows.push_back ({ std::move (window), raw, nullptr });
}

ui::EffectView* ProjectView::findEffectView (const juce::String& insertId) const
{
    for (const auto& w : effectWindows)
        if (w.view != nullptr && w.view->getInsertId() == insertId)
            return w.view;

    return nullptr;
}

void ProjectView::closeEffectWindow (const juce::String& insertId)
{
    effectWindows.erase (std::remove_if (effectWindows.begin(), effectWindows.end(),
                                         [&] (const EffectWindow& w) { return w.view == nullptr || w.view->getInsertId() == insertId; }),
                         effectWindows.end());
}

void ProjectView::importSamplerFiles (const juce::String& trackId, const juce::Array<juce::File>& files)
{
    const auto location = ctx.session.getLocation();
    const auto result = importSamplerSound (location, ctx.audioFiles.getFormats(), files);

    if (result.problem.isNotEmpty())
    {
        showProblem ("Sound not used", result.problem);
        return;
    }

    // No track yet ("+ MIDI" > Your own sound): a new one.
    if (trackId.isEmpty() || ! project.findTrack (trackId).isValid())
    {
        addSamplerTrack (result.sound, result.name, result.rootKey);
        return;
    }

    edit::setSamplerSound (project, trackId, result.sound, result.name, result.rootKey,
                           samplerlibrary::suggestedSettings (result.sound, location.getFolder()));
}

void ProjectView::chooseSamplerFiles (const juce::String& trackId)
{
    fileChooser = std::make_unique<juce::FileChooser> ("Choose your sound: one recording, several (named by their notes), a folder, or an SFZ instrument",
                                                       juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                       ctx.audioFiles.getWildcard() + ";*.sfz");
    juce::Component::SafePointer<ProjectView> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectDirectories | juce::FileBrowserComponent::canSelectMultipleItems,
                              [safeThis, trackId] (const juce::FileChooser& chooser)
    {
        if (safeThis != nullptr && ! chooser.getResults().isEmpty())
            safeThis->importSamplerFiles (trackId, chooser.getResults());
    });
}

void ProjectView::addSamplerTrack (const samplersound::Reference& sound, const juce::String& name, int rootKey, bool slide)
{
    const auto index = project.indexOfTrack (trackList.getSelectedTrackId());
    auto settings = samplerlibrary::suggestedSettings (sound, ctx.session.getLocation().getFolder());
    if (slide)
        settings["voiceMode"] = (float) dsp::sampler::slide;
    const auto track = edit::addSamplerTrack (project, sound, name, rootKey, settings, index >= 0 ? index + 1 : -1);

    trackList.selectTrack (track.getId());
    showSampler (track.getId());
}

void ProjectView::showAddMidiMenu()
{
    juce::PopupMenu menu;
    juce::Component::SafePointer<ProjectView> safeThis (this);

    menu.addCommandItem (&ctx.commands, commands::addMidiTrack, "Synth (electronic sounds)");
    menu.addCommandItem (&ctx.commands, commands::addDrumTrack, "Drums");
    menu.addSectionHeader ("Recorded instruments");

    const auto entries = samplerlibrary::list();
    juce::StringArray categories;
    for (const auto& e : entries)
        categories.addIfNotAlreadyThere (e.category);

    for (const auto& category : categories)
    {
        juce::PopupMenu sub;
        for (const auto& e : entries)
            if (e.category == category)
                sub.addItem (e.name, [safeThis, e] { if (safeThis) safeThis->addSamplerTrack (e.reference, e.name, -1); });
        menu.addSubMenu (category, sub);
    }

    if (entries.empty())
        menu.addItem ("(not installed: reinstall Aether to get them)", false, false, nullptr);

    menu.addSeparator();
    menu.addItem ("Your own sound (audio files or an SFZ)...", [safeThis] { if (safeThis) safeThis->chooseSamplerFiles ({}); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addMidiButton));
}

void ProjectView::movePadToOwnTrack (int pad)
{
    // The pad's sound in a sampler, at its own pitch on its own key, sliding between notes.
    const auto drumTrack = drumEditor->getTrackId();
    const auto reference = midi::instrumentOf (project, drumTrack)[dsp::drumkit::soundProperty (pad)].toString();
    const auto name = dsp::drumkit::describeSound (reference);
    samplersound::Reference sound;
    int key = -1;

    if (dsp::drumkit::isBuiltIn (reference))
    {
        sound = samplersound::drum (dsp::drumkit::builtInId (reference));
        key = findDrumRootKey (sound.path);
    }
    else if (reference.isNotEmpty())
    {
        sound = samplersound::recording (reference);
        key = findRootKey (ctx.audioFiles.getFormats(), ctx.session.getLocation().getFolder().getChildFile (reference));
    }
    else
    {
        return;
    }

    key = key >= 0 ? key : 36;
    auto settings = samplerlibrary::suggestedSettings (sound, ctx.session.getLocation().getFolder());
    settings["voiceMode"] = (float) dsp::sampler::slide;

    const auto drumClip = drumEditor->getClipId();
    const auto moved = edit::movePadToOwnTrack (project, drumTrack, pad, sound, name, key, settings, drumClip);

    if (! moved.track.isValid())
        return;

    trackList.selectTrack (moved.track.getId());

    // Straight to its notes, in the piano roll, around its own key.
    const auto it = moved.clipFor.find (drumClip);
    const auto clipId = it != moved.clipFor.end() ? it->second : (moved.clipFor.empty() ? juce::String() : moved.clipFor.begin()->second);

    if (clipId.isEmpty())
    {
        showSampler (moved.track.getId());
        return;
    }

    showPianoRoll (clipId);
    if (pianoRoll != nullptr)
        pianoRoll->scrollToPitch (key + 6);
}

void ProjectView::editNotes (const juce::String& clipId)
{
    if (drumpattern::isDrumClip (project, clips::findClip (project, clipId)))
        showDrumEditor (clipId);
    else
        showPianoRoll (clipId);
}

void ProjectView::openDrumWindow()
{
    if (drumWindow != nullptr)
        return;

    juce::Component::SafePointer<ProjectView> safeThis (this);
    auto window = std::make_unique<PianoRollWindow> (ctx.theme.background, [safeThis]
    {
        juce::MessageManager::callAsync ([safeThis]
        {
            if (safeThis != nullptr)
            {
                safeThis->stopPatternPlay();
                safeThis->drumEditor = nullptr;
                safeThis->drumWindow = nullptr;
            }
        });
    });

    auto editor = std::make_unique<ui::DrumEditor> (ctx.theme, project, ctx.engine);
    drumEditor = editor.get();
    drumEditor->onPlayPattern = [safeThis] (bool play)
    {
        if (safeThis == nullptr)
            return;

        if (play)
            safeThis->startPatternPlay();
        else
            safeThis->stopPatternPlay();
    };
    drumEditor->onTitleChanged = [safeThis]
    {
        if (safeThis != nullptr && safeThis->drumWindow != nullptr && safeThis->drumEditor != nullptr)
            safeThis->drumWindow->setName (safeThis->drumEditor->getTitle());
    };
    drumEditor->onOpenPianoRoll = [safeThis] (const juce::String& clipId)
    {
        if (safeThis != nullptr)
            safeThis->showPianoRoll (clipId);
    };
    drumEditor->onImportSound = [safeThis] (int pad, const juce::File& file)
    {
        if (safeThis == nullptr || safeThis->drumEditor == nullptr)
            return;

        const auto problem = importPadSound (safeThis->project, safeThis->ctx.session.getLocation(), safeThis->ctx.audioFiles.getFormats(),
                                             file, safeThis->drumEditor->getTrackId(), pad);
        if (problem.isNotEmpty())
            safeThis->showProblem ("Sound not used", problem);
        else
            safeThis->drumEditor->hearPad (pad);
    };
    drumEditor->onPlayPadAsNotes = [safeThis] (int pad)
    {
        if (safeThis != nullptr && safeThis->drumEditor != nullptr)
            safeThis->movePadToOwnTrack (pad);
    };
    drumEditor->onChooseSoundFile = [safeThis] (int pad)
    {
        if (safeThis != nullptr)
            safeThis->chooseDrumSoundFile (pad);
    };

    window->setUsingNativeTitleBar (true);
    window->setResizable (true, false);
    window->setResizeLimits (900, 560, 6000, 3000);
    window->setContentOwned (editor.release(), true);
    window->addKeyListener (ctx.commands.getKeyMappings());
    window->centreAroundComponent (this, window->getWidth(), window->getHeight());
    window->setVisible (true);
    drumWindow = std::move (window);
}

void ProjectView::chooseDrumSoundFile (int pad)
{
    fileChooser = std::make_unique<juce::FileChooser> ("Choose a sound for pad " + juce::String (pad + 1),
                                                       juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                       ctx.audioFiles.getWildcard());
    juce::Component::SafePointer<ProjectView> safeThis (this);

    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safeThis, pad] (const juce::FileChooser& chooser)
    {
        if (safeThis != nullptr && safeThis->drumEditor != nullptr && chooser.getResult() != juce::File())
            safeThis->drumEditor->onImportSound (pad, chooser.getResult());
    });
}

void ProjectView::showDrumEditor (const juce::String& clipId)
{
    openDrumWindow();
    drumEditor->setClip (clipId);
    drumWindow->setName (drumEditor->getTitle());

    if (const auto clip = clips::findClip (project, clipId); clip.isValid())
        trackList.focusTrack (clip.getTrackState()[ids::id].toString());

    drumWindow->toFront (true);
    drumEditor->grabKeyboardFocus();
}

void ProjectView::showDrumKit (const juce::String& trackId)
{
    openDrumWindow();
    drumEditor->setTrack (trackId);
    drumWindow->setName (drumEditor->getTitle());
    trackList.focusTrack (trackId);
    drumWindow->toFront (true);
    drumEditor->grabKeyboardFocus();
}

ProjectView::~ProjectView()
{
    stopTimer();
    stopPatternPlay();
    ui::automationfollow::setPlayhead (nullptr);
    effectWindows.clear();
    samplerEditor = nullptr;
    samplerWindow = nullptr;
    drumEditor = nullptr;
    drumWindow = nullptr;
    pianoRoll = nullptr;
    pianoRollWindow = nullptr;
    synthEditor = nullptr;
    synthWindow = nullptr;
    recorder = nullptr;   // a recording still running is stopped (its files are kept)
    timeline->liveRecording = nullptr;
    trackList.onSelectionChanged = nullptr;
    trackViewport.onScroll = nullptr;

    // Free the decoded audio of this project. (Anything the audio thread is still playing stays
    // alive until the engine has finished with it.)
    ctx.audioFiles.clear();
}

void ProjectView::paint (juce::Graphics& g)
{
    const auto& theme = ctx.theme;
    g.fillAll (theme.background);

    g.setColour (theme.panel);
    g.fillRect (toolbarArea);
    g.setColour (theme.outline);
    g.drawHorizontalLine (toolbarArea.getBottom() - 1, 0.0f, (float) getWidth());

    // Names for the timeline's top lanes, lined up with them.
    g.setColour (theme.panel);
    g.fillRect (laneHeaderArea);

    auto labels = laneHeaderArea.reduced (14, 0);
    g.setFont (juce::FontOptions (12.5f));
    g.setColour (theme.textDim);
    g.drawText ("Bars", labels.removeFromTop (ui::TimelineComponent::rulerHeight), juce::Justification::centredLeft);
    g.drawText ("Time signature", labels.removeFromTop (ui::TimelineComponent::signatureHeight), juce::Justification::centredLeft);
    g.drawText ("Tempo", labels.removeFromTop (ui::TimelineComponent::tempoHeight), juce::Justification::centredLeft);

    g.setColour (theme.outline);
    g.drawHorizontalLine (laneHeaderArea.getBottom() - 1, (float) laneHeaderArea.getX(), (float) laneHeaderArea.getRight());
    g.drawVerticalLine (laneHeaderArea.getRight() - 1, (float) laneHeaderArea.getY(), (float) getHeight());
}

void ProjectView::resized()
{
    auto area = getLocalBounds();

    toolbarArea = area.removeFromTop (toolbarHeight);
    {
        auto bar = toolbarArea.reduced (12, 8);
        undoButton.setBounds (bar.removeFromLeft (56));
        bar.removeFromLeft (4);
        redoButton.setBounds (bar.removeFromLeft (56));
        bar.removeFromLeft (12);
        addAudioButton.setBounds (bar.removeFromLeft (70));
        bar.removeFromLeft (4);
        addMidiButton.setBounds (bar.removeFromLeft (64));
        bar.removeFromLeft (4);
        addDrumsButton.setBounds (bar.removeFromLeft (72));
        bar.removeFromLeft (4);
        addBusButton.setBounds (bar.removeFromLeft (56));
        bar.removeFromLeft (14);
        mixerButton.setBounds (bar.removeFromRight (76));
        bar.removeFromRight (8);
        midiLight.setBounds (bar.removeFromRight (44).withSizeKeepingCentre (44, 26));
        bar.removeFromRight (8);
        transportBar.setBounds (bar.removeFromLeft (std::min (bar.getWidth(), ui::TransportBar::idealWidth)));
    }

    if (keyboardVisible)
        keyboard->setBounds (area.removeFromBottom (ui::KeyboardPanel::idealHeight));

    if (mixerVisible)
    {
        const auto minimum = mixer->getMinimumHeight();
        const auto height = juce::jlimit (minimum, std::max (minimum, area.getHeight() - 220), mixerHeight);
        mixer->setBounds (area.removeFromBottom (height));
        divider.setBounds (area.removeFromBottom (6));
    }

    auto left = area.removeFromLeft (trackColumnWidth);
    laneHeaderArea = left.removeFromTop (ui::TimelineComponent::headerHeight);
    gridBox.setBounds (laneHeaderArea.withHeight (ui::TimelineComponent::rulerHeight).reduced (8, 5).withTrimmedLeft (60));
    left.removeFromBottom (ui::TimelineComponent::scrollBarHeight);   // line up with the timeline's lanes
    trackViewport.setBounds (left);
    trackList.setSize (left.getWidth() - trackViewport.getScrollBarThickness(), trackList.getIdealHeight());

    timeline->setBounds (area);
}

} // namespace aether
