// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// The timeline's clip commands (split, duplicate, delete, nudge, select, snap, file drops),
// driven without opening a window.

#include <optional>

#include <catch2/catch_test_macros.hpp>

#include "model/ClipEdits.h"
#include "model/EditCommands.h"
#include "model/MidiClips.h"
#include "model/MidiTiming.h"
#include "model/TimelineEdits.h"
#include "model/Warp.h"
#include "ui/TimelineComponent.h"

using namespace aether;

namespace
{
    constexpr Tick q = ticksPerQuarter;   // 24000 samples at 120 BPM and 48 kHz

    struct Fixture
    {
        Fixture()
        {
            trackA = edit::addTrack (project, TrackKind::audio).getId();
            trackB = edit::addTrack (project, TrackKind::audio).getId();
            clipA = edit::addAudioClip (project, trackA, { "Audio/a.wav", "a", 48000.0, 4 * 24000 }, 4 * q);   // bar 2, 4 beats
            clipB = edit::addAudioClip (project, trackB, { "Audio/b.wav", "b", 48000.0, 2 * 24000 }, 8 * q);

            viewport.setViewedComponent (&trackList, false);
            viewport.setBounds (0, 0, 300, 600);
            timeline = std::make_unique<ui::TimelineComponent> (theme, project, engine, cache, [] { return ProjectLocation(); },
                                                                viewport, trackList);
            timeline->setBounds (0, 0, 1000, 600);
            trackList.setSize (300, trackList.getIdealHeight());
            engine.prepare (48000.0, 512);
        }

        Clip clip (const juce::String& id) const   { return clips::findClip (project, id); }

        juce::ScopedJuceInitialiser_GUI juce;
        ui::Theme theme = ui::Theme::dark();
        Project project;
        AudioEngine engine;
        AudioFileCache cache;
        juce::String trackA, trackB, clipA, clipB;
        ui::TrackListComponent trackList { theme, project };
        juce::Viewport viewport;
        std::unique_ptr<ui::TimelineComponent> timeline;
    };
}

TEST_CASE ("Splitting at the playhead cuts the selected clips there", "[ui][timeline][clips]")
{
    Fixture f;
    f.engine.locate (6 * q);   // half way through clip A
    f.timeline->selectClips ({ f.clipA, f.clipB });

    REQUIRE (f.timeline->splitClipsAtPlayhead());
    CHECK (clips::allClips (f.project).size() == 3);      // B isn't under the playhead, so it isn't cut
    CHECK (f.clip (f.clipA).getDuration() == 2 * 24000);

    // The right-hand part is selected, so pressing Delete next removes it.
    REQUIRE (f.timeline->getSelectedClips().size() == 1);
    CHECK (f.clip (f.timeline->getSelectedClips()[0]).getStart() == 6 * q);

    // The whole split was one undo step.
    f.project.getUndoManager().undo();
    CHECK (clips::allClips (f.project).size() == 2);
}

TEST_CASE ("With nothing selected, split cuts the clips on the selected track", "[ui][timeline][clips]")
{
    Fixture f;
    f.trackList.selectTrack (f.trackB);
    f.engine.locate (9 * q);

    REQUIRE (f.timeline->splitClipsAtPlayhead());
    CHECK (clips::clipsOnTrack (f.project.findTrack (f.trackB).getState()).size() == 2);
    CHECK (clips::clipsOnTrack (f.project.findTrack (f.trackA).getState()).size() == 1);
}

TEST_CASE ("Nudging moves selected clips by a grid step or by 10 ms", "[ui][timeline][clips]")
{
    Fixture f;
    f.timeline->setGrid (GridSize::beat);
    f.timeline->selectClips ({ f.clipA, f.clipB });

    f.timeline->nudge (+1, false);
    CHECK (f.clip (f.clipA).getStart() == 5 * q);
    CHECK (f.clip (f.clipB).getStart() == 9 * q);   // they keep their spacing

    f.timeline->nudge (-1, true);   // 10 ms earlier
    const auto map = timeline::buildTempoMap (f.project);
    CHECK (std::abs (map.ticksToSeconds (f.clip (f.clipA).getStart()) - (2.5 - 0.010)) < 1.0e-6);

    // Nothing selected: the playhead moves instead.
    f.timeline->clearClipSelection();
    f.engine.locate (0);
    f.timeline->nudge (+1, false);
    CHECK (f.engine.getTransportStatus().position == q);
}

TEST_CASE ("Duplicate, delete and select all", "[ui][timeline][clips]")
{
    Fixture f;
    f.timeline->selectClips ({ f.clipA });
    REQUIRE (f.timeline->duplicateSelectedClips());
    CHECK (clips::allClips (f.project).size() == 3);
    CHECK (f.clip (f.timeline->getSelectedClips()[0]).getStart() == 8 * q);   // the copy is selected

    f.timeline->selectAllClips();
    CHECK (f.timeline->getSelectedClips().size() == 3);

    REQUIRE (f.timeline->deleteSelectedClips());
    CHECK (clips::allClips (f.project).isEmpty());
    CHECK_FALSE (f.timeline->hasSelectedClips());

    // Undo brings them back; the selection forgets clips that no longer exist.
    f.project.getUndoManager().undo();
    CHECK (clips::allClips (f.project).size() == 3);
    f.timeline->selectClips ({ f.clipA });
    edit::deleteClips (f.project, { f.clipA });
    CHECK_FALSE (f.timeline->hasSelectedClips());
}

TEST_CASE ("Snapping can be switched off and back on", "[ui][timeline][grid]")
{
    Fixture f;
    int changes = 0;
    f.timeline->onGridChanged = [&] { ++changes; };

    f.timeline->setGrid (GridSize::sixteenth);
    f.timeline->toggleSnap();
    CHECK (f.timeline->getGrid() == GridSize::off);
    f.timeline->toggleSnap();
    CHECK (f.timeline->getGrid() == GridSize::sixteenth);
    CHECK (changes == 3);
}

TEST_CASE ("Dropped files go on the track and at the position under the mouse", "[ui][timeline][import]")
{
    Fixture f;
    f.timeline->setGrid (GridSize::bar);

    juce::Array<juce::File> dropped;
    juce::String droppedTrack = "unset";
    Tick droppedAt = -1;
    f.timeline->onImportFiles = [&] (const juce::Array<juce::File>& files, const juce::String& trackId, Tick position)
    {
        dropped = files;
        droppedTrack = trackId;
        droppedAt = position;
    };

    const auto music = juce::File::getSpecialLocation (juce::File::tempDirectory);
    const auto loop = music.getChildFile ("loop.wav").getFullPathName();
    CHECK (f.timeline->isInterestedInFileDrag ({ loop }));
    CHECK (f.timeline->isInterestedInFileDrag ({ music.getChildFile ("song.MP3").getFullPathName() }));
    CHECK_FALSE (f.timeline->isInterestedInFileDrag ({ music.getChildFile ("notes.txt").getFullPathName() }));

    // Second track's lane, just after bar 3 (the view starts at 0 with 40 pixels per beat).
    const auto y = ui::TimelineComponent::headerHeight + ui::TrackListComponent::rowHeight + 10;
    f.timeline->filesDropped ({ loop }, (int) (8 * 40 + 15), y);
    CHECK (dropped.size() == 1);
    CHECK (droppedTrack == f.trackB);
    CHECK (droppedAt == 8 * q);   // snapped to the bar

    // Below the last track: no track, so new ones are made.
    f.timeline->filesDropped ({ loop }, 10, ui::TimelineComponent::headerHeight + 500);
    CHECK (droppedTrack.isEmpty());
}

TEST_CASE ("Going to the start scrolls the timeline back to the start", "[ui][timeline]")
{
    Fixture f;
    f.timeline->getView().setViewStart (40 * q);   // scrolled well into the song
    f.engine.locate (44 * q);
    f.timeline->updatePlayhead();
    CHECK (f.timeline->getView().getViewStart() == 40 * q);   // the playhead is in view: no scrolling

    f.engine.locate (0);                                       // Go to start (Home)
    f.timeline->updatePlayhead();
    CHECK (f.timeline->getView().getViewStart() == 0);
}

TEST_CASE ("Copy and paste put the clips at the playhead, keeping their layout", "[ui][timeline][clipboard]")
{
    Fixture f;
    const auto trackC = edit::addTrack (f.project, TrackKind::audio).getId();
    f.timeline->selectClips ({ f.clipA, f.clipB });
    REQUIRE (f.timeline->copySelectedClips());
    REQUIRE (f.timeline->canPaste());

    // Paste at beat 20 on track B: A's copy goes there, B's copy one track below (track C).
    f.trackList.selectTrack (f.trackB);
    f.engine.locate (20 * q);
    REQUIRE (f.timeline->pasteClips());
    REQUIRE (f.timeline->getSelectedClips().size() == 2);   // the copies are selected

    const auto first = f.clip (f.timeline->getSelectedClips()[0]);
    const auto second = f.clip (f.timeline->getSelectedClips()[1]);
    CHECK (first.getStart() == 20 * q);
    CHECK (second.getStart() == 24 * q);                    // still 4 beats after the first
    CHECK (first.getTrackState() == f.project.findTrack (f.trackB).getState());
    CHECK (second.getTrackState() == f.project.findTrack (trackC).getState());
    CHECK (f.project.getUndoManager().getUndoDescription() == "Paste clips");

    // Pasting where there's no track below: that clip goes back to the track it came from.
    f.trackList.selectTrack (trackC);
    REQUIRE (f.timeline->pasteClips());
    CHECK (f.clip (f.timeline->getSelectedClips()[1]).getTrackState() == f.project.findTrack (f.trackB).getState());
}

TEST_CASE ("Cut removes the clips in one undo step, and they can be pasted", "[ui][timeline][clipboard]")
{
    Fixture f;
    f.timeline->selectClips ({ f.clipA });
    REQUIRE (f.timeline->cutSelectedClips());
    CHECK_FALSE (f.clip (f.clipA).isValid());
    CHECK_FALSE (f.timeline->hasSelectedClips());
    CHECK (f.project.getUndoManager().getUndoDescription() == "Cut clip");

    f.trackList.selectTrack (f.trackA);
    f.engine.locate (0);
    REQUIRE (f.timeline->pasteClips());
    CHECK (clips::allClips (f.project).size() == 2);

    // A MIDI clip can't be pasted onto an audio track (and its own track is gone): nothing happens.
    const auto keys = edit::addTrack (f.project, TrackKind::midi).getId();
    const auto midiClip = edit::addMidiClip (f.project, keys, "m", 0, q, {});
    f.timeline->selectClips ({ midiClip });
    REQUIRE (f.timeline->copySelectedClips());
    edit::deleteTracks (f.project, { keys });
    f.trackList.selectTrack (f.trackA);
    CHECK_FALSE (f.timeline->pasteClips());
}

TEST_CASE ("Dragging a box over empty space selects the clips it touches", "[ui][timeline][selection]")
{
    Fixture f;
    f.timeline->setVisible (true);
    auto* lanes = f.timeline->getComponentAt (500, ui::TimelineComponent::headerHeight + 10);
    REQUIRE (lanes != nullptr);

    auto event = [lanes] (juce::Point<float> at, juce::Point<float> down, bool dragged)
    {
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(),
                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, lanes, lanes,
                                 juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, dragged);
    };

    // 40 pixels per beat, rows 56 pixels high: clip A is beats 4-8 on row 0, clip B beats 8-10 on row 1.
    const juce::Point<float> start (150.0f, 5.0f);   // beat 3.75, above nothing
    lanes->mouseDown (event (start, start, false));
    lanes->mouseDrag (event ({ 330.0f, 100.0f }, start, true));
    CHECK (f.timeline->getSelectedClips().size() == 2);

    lanes->mouseDrag (event ({ 330.0f, 30.0f }, start, true));   // only the first row now
    CHECK (f.timeline->getSelectedClips() == juce::StringArray { f.clipA });
    lanes->mouseUp (event ({ 330.0f, 30.0f }, start, true));

    // A plain click on empty space clears the selection.
    lanes->mouseDown (event (start, start, false));
    lanes->mouseUp (event (start, start, false));
    CHECK_FALSE (f.timeline->hasSelectedClips());
}

TEST_CASE ("Double-clicking a MIDI clip opens it; double-clicking an empty MIDI lane makes a clip", "[ui][timeline][midi]")
{
    Fixture f;
    f.timeline->setVisible (true);
    const auto keys = edit::addTrack (f.project, TrackKind::midi, -1, true, "Keys").getId();   // row 2
    const auto existing = edit::addMidiClip (f.project, keys, "Riff", 0, 4 * q, { { 60, 100, 0, q } });
    f.trackList.setSize (300, f.trackList.getIdealHeight());

    juce::StringArray opened;
    f.timeline->onEditNotes = [&] (const juce::String& id) { opened.add (id); };

    auto* lanes = f.timeline->getComponentAt (500, ui::TimelineComponent::headerHeight + 10);
    REQUIRE (lanes != nullptr);

    auto event = [lanes] (juce::Point<float> at)
    {
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, lanes, lanes,
                                 juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 2, false);
    };

    // 40 pixels per beat; rows are 56 pixels high, so row 2 is y 112 to 168.
    const auto rowY = 2.0f * (float) ui::TrackListComponent::rowHeight + 20.0f;
    lanes->mouseDoubleClick (event ({ 60.0f, rowY }));   // beat 1.5: on the clip
    REQUIRE (opened.size() == 1);
    CHECK (opened[0] == existing);

    lanes->mouseDoubleClick (event ({ 40.0f * 9.0f + 10.0f, rowY }));   // in bar 3: empty
    REQUIRE (opened.size() == 2);
    const auto made = clips::findClip (f.project, opened[1]);
    REQUIRE (made.isValid());
    CHECK (made.isMidi());
    CHECK (made.getStart() == 8 * q);              // the start of that bar
    CHECK (made.getLengthTicks() == 4 * q);        // one bar long
    CHECK (made.getTrackState()[ids::id].toString() == keys);

    // An audio track's empty space: nothing is made.
    lanes->mouseDoubleClick (event ({ 40.0f * 20.0f, 20.0f }));
    CHECK (opened.size() == 2);
}

TEST_CASE ("On a clip that follows the tempo, double-clicking adds a warp marker, and it can be dragged", "[ui][timeline][warp]")
{
    Fixture f;
    f.timeline->setVisible (true);
    REQUIRE (edit::setFollowTempo (f.project, { f.clipA }, true));

    auto* lanes = f.timeline->getComponentAt (500, ui::TimelineComponent::headerHeight + 10);
    REQUIRE (lanes != nullptr);

    auto event = [lanes] (juce::Point<float> at, juce::Point<float> down)
    {
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                 juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, lanes, lanes,
                                 juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, at != down);
    };

    // Clip A: bar 2 (x 160) for 4 beats, 40 pixels per beat. Double-click its waveform at beat
    // 5.5 (x 220): 1.5 beats in, 0.75 s into the recording.
    lanes->mouseDoubleClick (event ({ 220.0f, 40.0f }, { 220.0f, 40.0f }));
    auto markers = warp::markersOf (f.clip (f.clipA));
    REQUIRE (markers.size() == 2);   // the clip's start, and the new one
    CHECK (markers[1].sample == 36000);

    // Drag its handle (at the top of the waveform) half a beat later: beat 6.
    const juce::Point<float> handle { 220.0f, 22.0f };
    lanes->mouseDown (event (handle, handle));
    lanes->mouseDrag (event ({ 240.0f, 22.0f }, handle));
    lanes->mouseUp (event ({ 240.0f, 22.0f }, handle));

    CHECK (f.project.getUndoManager().getUndoDescription() == "Move warp marker");
    const warp::ClipTiming timing (f.clip (f.clipA));
    CHECK (std::llround (timing.tickAt (timeline::buildTempoMap (f.project), 36000.0)) == 6 * q);
    CHECK (f.clip (f.clipA).getStart() == 4 * q);   // the clip itself didn't move
    CHECK (f.clip (f.clipA).getEnd (timeline::buildTempoMap (f.project)) == 8 * q + q / 2);
}

namespace
{
    /** Mouse events on the timeline's lanes. */
    struct LaneMouse
    {
        explicit LaneMouse (ui::TimelineComponent& timeline)
            : lanes (timeline.getComponentAt (500, ui::TimelineComponent::headerHeight + 10))
        {
            REQUIRE (lanes != nullptr);
        }

        juce::MouseEvent event (juce::Point<float> at, juce::Point<float> down, int modifiers = 0) const
        {
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at,
                                     juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | modifiers),
                                     juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, lanes, lanes,
                                     juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, at != down);
        }

        void drag (juce::Point<float> from, juce::Point<float> to, int modifiers = 0)
        {
            lanes->mouseDown (event (from, from, modifiers));
            lanes->mouseDrag (event (to, from, modifiers));
            lanes->mouseUp (event (to, from, modifiers));
        }

        void doubleClick (juce::Point<float> at, int modifiers = 0)   { lanes->mouseDoubleClick (event (at, at, modifiers)); }

        juce::Component* lanes = nullptr;
    };

    /** The item of a menu (or its sub-menus) whose text starts with `text`. */
    std::optional<juce::PopupMenu::Item> findItem (const juce::PopupMenu& menu, const juce::String& text)
    {
        for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
            if (it.getItem().text.startsWith (text))
                return it.getItem();

        return std::nullopt;
    }
}

TEST_CASE ("A new warp marker goes exactly on the hit under the mouse", "[ui][timeline][warp]")
{
    Fixture f;
    f.timeline->setVisible (true);
    REQUIRE (edit::setFollowTempo (f.project, { f.clipA }, true));
    LaneMouse mouse (*f.timeline);

    // Clip A starts at x 160; 40 pixels per beat (24000 samples). Hits 3 pixels after x 220, 5
    // before it (closest wins), and a faint one right on it.
    f.timeline->findHits = [] (const Clip&)
    {
        return std::vector<audioonsets::Hit> { { 33000, 0.9f, 0.2f }, { 36000, 0.05f, 0.2f }, { 37800, 0.8f, 0.2f }, { 60000, 0.9f, 0.2f } };
    };

    mouse.doubleClick ({ 220.0f, 40.0f });
    REQUIRE (warp::markersOf (f.clip (f.clipA)).size() == 2);
    CHECK (warp::markersOf (f.clip (f.clipA))[1].sample == 37800);

    // With Alt, or with no hit near, exactly where the mouse is.
    f.project.getUndoManager().undo();
    mouse.doubleClick ({ 220.0f, 40.0f }, juce::ModifierKeys::altModifier);
    CHECK (warp::markersOf (f.clip (f.clipA))[1].sample == 36000);

    f.project.getUndoManager().undo();
    mouse.doubleClick ({ 240.0f, 40.0f });
    CHECK (warp::markersOf (f.clip (f.clipA))[1].sample == 48000);

    // From the menu too, where it was clicked: not where the grid is.
    f.project.getUndoManager().undo();
    const auto item = findItem (f.timeline->createClipMenu (f.clipA, 6 * q + q / 4), "Add a warp marker here");
    REQUIRE (item.has_value());
    item->action();
    CHECK (warp::markersOf (f.clip (f.clipA))[1].sample == 54000);
}

TEST_CASE ("Clicking an edge or a warp marker without dragging it changes nothing", "[ui][timeline][clips]")
{
    Fixture f;
    f.timeline->setVisible (true);
    REQUIRE (edit::setFollowTempo (f.project, { f.clipA }, true));
    REQUIRE (edit::addWarpMarker (f.project, f.clipA, 30000));                                  // beat 5.25: x 210
    REQUIRE (edit::trimClipEnd (f.project, f.clipA, 7 * q + q / 3));                            // off the grid: x 293.3
    LaneMouse mouse (*f.timeline);
    const auto before = f.project.getState().toXmlString();

    // The mouse moves a pixel or two while clicking (snapping would pull either to a beat line).
    mouse.drag ({ 210.0f, 22.0f }, { 212.0f, 22.0f });
    mouse.drag ({ 292.0f, 45.0f }, { 290.0f, 45.0f });
    CHECK (f.project.getState().toXmlString() == before);

    // Really dragged, they move.
    mouse.drag ({ 292.0f, 45.0f }, { 281.0f, 45.0f });
    CHECK (f.clip (f.clipA).getEnd (timeline::buildTempoMap (f.project)) == 7 * q);
}

TEST_CASE ("A clip's menu fixes notes and recordings together, and puts a recording back", "[ui][timeline][timing]")
{
    Fixture f;
    const auto keys = edit::addTrack (f.project, TrackKind::midi, -1, true, "Keys").getId();
    const auto notes = edit::addMidiClip (f.project, keys, "Riff", 0, 4 * q, { { 60, 100, 0, q } });

    juce::StringArray toFix, toQuantize;
    f.timeline->onFixTiming = [&] (const juce::StringArray& ids) { toFix = ids; };
    f.timeline->onQuantize = [&] (const juce::StringArray& ids) { toQuantize = ids; };

    // The recording and the notes played with it, both selected: from either's menu.
    f.timeline->selectClips ({ f.clipA, notes });
    for (const auto& id : { f.clipA, notes })
    {
        INFO ("clip " << f.clip (id).getName());
        toFix = toQuantize = {};
        const auto menu = f.timeline->createClipMenu (id, 5 * q);
        const auto fix = findItem (menu, "Fix timing");
        REQUIRE (fix.has_value());
        CHECK (fix->text.contains ("(the 2 selected clips)"));
        fix->action();
        CHECK (toFix.size() == 2);

        const auto quantize = findItem (menu, "Quantize");
        REQUIRE (quantize.has_value());
        quantize->action();
        CHECK (toQuantize.size() == 2);
        CHECK_FALSE (findItem (menu, "Put the timing back").has_value());
    }

    // A clip that isn't one of the selected ones: only that one.
    findItem (f.timeline->createClipMenu (f.clipB, 8 * q), "Fix timing")->action();
    CHECK (toFix == juce::StringArray { f.clipB });

    // A looping recording can't be fixed.
    edit::setClipLooping (f.project, f.clipB, true);
    CHECK_FALSE (findItem (f.timeline->createClipMenu (f.clipB, 8 * q), "Fix timing")->isEnabled);
    CHECK_FALSE (findItem (f.timeline->createClipMenu (f.clipB, 8 * q), "Quantize")->isEnabled);

    // A recording whose timing was fixed can be put back from its menu.
    const auto take = edit::addAudioClip (f.project, f.trackA, { "Audio/take.wav", "Take", 48000.0, 16 * 25000 }, 0);
    std::vector<audioonsets::Hit> hitList;
    for (int k = 0; k < 16; ++k)
        hitList.push_back ({ 25000 * k + 500, k % 4 == 0 ? 1.0f : 0.7f, k % 4 == 0 ? 0.9f : 0.1f });
    const miditiming::AudioHits hits = [&hitList] (const Clip&) { return hitList; };
    REQUIRE (edit::makeTimingSteady (f.project, { take }, miditiming::findBeat (f.project, { take }, 0.0, hits), {}, hits));
    REQUIRE (warp::followsTempo (f.clip (take)));

    f.timeline->selectClips ({ take });
    const auto back = findItem (f.timeline->createClipMenu (take, q), "Put the timing back as I played it");
    REQUIRE (back.has_value());
    back->action();
    CHECK_FALSE (warp::followsTempo (f.clip (take)));
    CHECK (warp::markersOf (f.clip (take)).empty());
}
