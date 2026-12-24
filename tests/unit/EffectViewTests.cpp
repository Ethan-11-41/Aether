// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// The effects' own windows (Milestone 13): every setting has a control, the presets menu, the
// pictures (drawn for every effect and preset), dragging the EQ's points, and the live meters.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "TestVoice.h"
#include "dsp/Eq.h"
#include "dsp/PitchCorrection.h"
#include "engine/MixerResources.h"
#include "model/EditCommands.h"
#include "model/Mixer.h"
#include "model/NoteEdits.h"
#include "model/Recording.h"
#include "model/SongKey.h"
#include "ui/EffectView.h"
#include "ui/PitchPicture.h"

using namespace aether;
using Catch::Matchers::WithinAbs;

namespace
{
    using Mods = juce::ModifierKeys;

    struct Fixture
    {
        Fixture()
        {
            track = edit::addTrack (project, TrackKind::audio, -1, true, "Vocals").getId();
            project.getUndoManager().clearUndoHistory();
        }

        static juce::MouseEvent event (juce::Component& c, juce::Point<float> position, juce::Point<float> down, bool dragged = false)
        {
            return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), position, Mods::leftButtonModifier,
                                     juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &c, &c,
                                     juce::Time::getCurrentTime(), down, juce::Time::getCurrentTime(), 1, dragged);
        }

        void drag (juce::Component& c, juce::Point<float> from, juce::Point<float> to)
        {
            c.mouseDown (event (c, from, from));
            c.mouseDrag (event (c, (from + to) / 2.0f, from, true));
            c.mouseDrag (event (c, to, from, true));
            c.mouseUp (event (c, to, from, true));
        }

        float setting (const juce::String& insertId, const juce::Identifier& id) const
        {
            return mixer::getInsertParameter (mixer::findInsert (project, insertId), id);
        }

        juce::ScopedJuceInitialiser_GUI juceInit;
        ui::Theme theme = ui::Theme::dark();
        Project project;
        juce::String track;
    };

    /** Counts how often a component asks to be drawn again. */
    class DrawCounter final : public juce::CachedComponentImage
    {
    public:
        static void watch (juce::Component& c, int& count)     { c.setCachedComponentImage (new DrawCounter (count)); count = 0; }
        void paint (juce::Graphics&) override                  {}
        bool invalidateAll() override                          { ++count; return true; }
        bool invalidate (const juce::Rectangle<int>&) override { ++count; return true; }
        void releaseResources() override                       {}

    private:
        explicit DrawCounter (int& c) : count (c) {}
        int& count;
    };
}

TEST_CASE ("Every effect's window has a control for every setting, and draws with every preset", "[ui][effects]")
{
    Fixture f;
    juce::Image image (juce::Image::ARGB, ui::EffectView::idealWidth, 700, true);

    for (const auto& type : dsp::effectTypes())
    {
        if (type.isInstrument)
            continue;

        INFO (type.name);
        auto& undo = f.project.getUndoManager();
        undo.beginNewTransaction();
        const auto insert = edit::addInsert (f.project, mixer::masterId, type.id);
        REQUIRE (insert.isNotEmpty());

        ui::EffectView view (f.theme, f.project, insert);
        CHECK (view.getNumControls() == (int) std::count_if (type.parameters.begin(), type.parameters.end(),
                                                             [] (const auto& p) { return ! p.hidden; }));
        CHECK (view.getNumGroups() >= 1);
        CHECK (view.getTitle() == type.name + " - Master");
        CHECK (view.getHeight() == view.getIdealHeight());
        CHECK (view.getHeight() < 700);
        CHECK (view.getPresetBox().getNumItems() == (int) type.presets.size());
        CHECK (view.getPresetText() == type.presets.front().name);   // a new effect is on its first preset
        CHECK (view.getPicture().getHeight() >= 180);

        view.meter = [] { return 6.0f; };
        view.getPicture().tick();

        // Every preset draws (and the switched-off look too).
        for (const auto& preset : type.presets)
        {
            REQUIRE (edit::setInsertPreset (f.project, insert, preset.name));
            CHECK (view.getPresetText() == preset.name);
            juce::Graphics g (image);
            view.paintEntireComponent (g, false);
        }

        edit::setInsertBypassed (f.project, insert, true);
        {
            juce::Graphics g (image);
            view.paintEntireComponent (g, false);
        }

        // A smaller window still fits everything (the picture shrinks, the knobs wrap).
        view.setSize (660, 480);
        juce::Graphics g (image);
        view.paintEntireComponent (g, false);

        edit::removeInsert (f.project, insert);
    }
}

TEST_CASE ("An effect's window shows its preset, moves through them, and follows undo", "[ui][effects]")
{
    Fixture f;
    const auto insert = edit::addInsert (f.project, f.track, "compressor");
    ui::EffectView view (f.theme, f.project, insert);
    CHECK (view.getTitle() == "Compressor - Vocals");
    CHECK (view.getPresetText() == "Gentle (start here)");

    // The next preset in the menu: the first vocal one.
    view.choosePresetOffset (1);
    CHECK (view.getPresetText() == "Vocal: even");
    CHECK (f.project.getUndoManager().getUndoDescription() == "Choose \"Vocal: even\" (Compressor)");
    view.choosePresetOffset (-1);
    CHECK (view.getPresetText() == "Gentle (start here)");
    view.choosePresetOffset (-1);   // wraps around to the last
    CHECK (view.getPresetText() == "Master: punchy");

    // Choosing from the menu.
    const auto* type = dsp::findEffectType ("compressor");
    view.getPresetBox().setSelectedId (dsp::findPresetIndex (*type, "Vocal: rap / spoken") + 1, juce::sendNotificationSync);
    CHECK (view.getPresetText() == "Vocal: rap / spoken");
    CHECK (f.setting (insert, "ratio") == 6.0f);

    // Changing a setting: "(changed)"; undo brings the preset back.
    edit::setInsertParameter (f.project, insert, "ratio", 10.0f);
    CHECK (view.getPresetText() == "Vocal: rap / spoken (changed)");
    f.project.getUndoManager().undo();
    CHECK (view.getPresetText() == "Vocal: rap / spoken");

    // The track's name in the title.
    int titleChanges = 0;
    view.onTitleChanged = [&] { ++titleChanges; };
    edit::renameTrack (f.project, f.track, "Lead vocal");
    CHECK (titleChanges == 1);
    CHECK (view.getTitle() == "Compressor - Lead vocal");
}

TEST_CASE ("An effect's window asks to close when its effect is removed", "[ui][effects]")
{
    Fixture f;
    const auto insert = edit::addInsert (f.project, f.track, "reverb");
    ui::EffectView view (f.theme, f.project, insert);
    int closes = 0;
    view.onEffectRemoved = [&] { ++closes; };

    edit::addInsert (f.project, f.track, "delay");   // another effect: stays open
    CHECK (closes == 0);

    edit::removeInsert (f.project, insert);
    CHECK (closes == 1);
    f.project.getUndoManager().undo();   // (already closing)
    CHECK (closes == 1);
}

TEST_CASE ("Dragging the EQ's points changes the bands, one undo step per drag", "[ui][effects][eq]")
{
    Fixture f;
    const auto insert = edit::addInsert (f.project, f.track, "eq");
    ui::EffectView view (f.theme, f.project, insert);
    auto& picture = view.getPicture();
    REQUIRE (picture.getNumHandles() == 7);

    // The mids point (the fourth): up and to the right.
    const auto from = picture.getHandlePosition (3);
    f.drag (picture, from, from + juce::Point<float> (60.0f, -40.0f));
    CHECK (f.setting (insert, "band2Gain") > 3.0f);
    CHECK (f.setting (insert, "band2Freq") > 1300.0f);
    CHECK (f.project.getUndoManager().getUndoDescription() == "Change EQ mids");
    CHECK (view.getPresetText() == "Flat (start here) (changed)");

    // The point follows the setting.
    CHECK (picture.getHandlePosition (3).getDistanceFrom (from + juce::Point<float> (60.0f, -40.0f)) < 2.0f);

    // Double-click: back to 0 dB.
    const auto p = picture.getHandlePosition (3);
    picture.mouseDoubleClick (Fixture::event (picture, p, p));
    CHECK (f.setting (insert, "band2Gain") == 0.0f);

    // Dragging the low cut (off at first) switches it on.
    CHECK (f.setting (insert, "lowCutOn") == 0.0f);
    const auto cut = picture.getHandlePosition (0);
    f.drag (picture, cut, cut + juce::Point<float> (30.0f, 0.0f));
    CHECK (f.setting (insert, "lowCutOn") == 1.0f);
    CHECK (f.setting (insert, "lowCut") > 80.0f);

    // One drag, one step.
    f.project.getUndoManager().undo();
    CHECK (f.setting (insert, "lowCutOn") == 0.0f);
    CHECK_THAT (f.setting (insert, "lowCut"), WithinAbs (80.0, 0.01));

    // Scrolling over a bell band makes it wider or narrower.
    const auto band = picture.getHandlePosition (2);
    juce::MouseWheelDetails wheel {};
    wheel.deltaY = 0.25f;
    picture.mouseWheelMove (Fixture::event (picture, band, band), wheel);
    CHECK (f.setting (insert, "band1Q") < 1.0f);

    // Clicking where there's no point changes nothing.
    const auto before = f.project.getUndoManager().getNumActionsInCurrentTransaction();
    f.drag (picture, { 2.0f, 2.0f }, { 50.0f, 50.0f });
    CHECK (f.project.getUndoManager().getNumActionsInCurrentTransaction() == before);
}

TEST_CASE ("An effect's picture is drawn again only when it has changed", "[ui][effects]")
{
    Fixture f;
    constexpr int seconds = 30;   // ticks in one

    // The live meters: still while they rest, whatever they rest at.
    for (const auto* type : { "compressor", "limiter", "gate", "deesser" })
    {
        INFO (type);
        const auto insert = edit::addInsert (f.project, f.track, type);
        ui::EffectView view (f.theme, f.project, insert);
        auto reading = 0.0f;
        int drawn = 0;
        view.meter = [&] { return reading; };
        DrawCounter::watch (view.getPicture(), drawn);
        const auto wait = [&] (int ticks) { drawn = 0; for (int i = 0; i < ticks; ++i) view.getPicture().tick(); return drawn; };

        wait (1);
        CHECK (wait (10 * seconds) == 0);
        reading = 6.0f;
        CHECK (wait (4 * seconds) == 4 * seconds);     // the line of the last five seconds moves
        CHECK (wait (2 * seconds) < 2 * seconds);
        CHECK (wait (2 * seconds) == 0);
        reading = 0.0f;
        CHECK (wait (1) == 1);
        CHECK (wait (6 * seconds) >= 4 * seconds);
        CHECK (wait (2 * seconds) == 0);

        // Changing a setting always shows.
        drawn = 0;
        edit::setInsertBypassed (f.project, insert, true);
        CHECK (drawn > 0);
        edit::removeInsert (f.project, insert);
    }

    // Those that move by themselves do; the filter only while it sweeps.
    for (const auto* type : { "chorus", "filter", "eq", "reverb", "delay", "saturation" })
    {
        INFO (type);
        const auto insert = edit::addInsert (f.project, f.track, type);
        const auto sweeps = juce::String (type) == "filter";
        ui::EffectView view (f.theme, f.project, insert);
        int drawn = 0;

        if (sweeps)
            edit::setInsertParameter (f.project, insert, "lfoDepth", 0.0f);

        DrawCounter::watch (view.getPicture(), drawn);
        for (int i = 0; i < seconds; ++i)
            view.getPicture().tick();
        CHECK (drawn == (juce::String (type) == "chorus" ? seconds : 0));

        if (sweeps)
        {
            edit::setInsertParameter (f.project, insert, "lfoDepth", 50.0f);
            drawn = 0;
            for (int i = 0; i < seconds; ++i)
                view.getPicture().tick();
            CHECK (drawn == seconds);
        }

        edit::removeInsert (f.project, insert);
    }
}

TEST_CASE ("The engine tells an effect's window what the effect is doing", "[engine][effects]")
{
    MixerResources resources;
    resources.beginBuild();
    auto compressor = resources.effect ("insert-1", "compressor", 48000.0);
    resources.endBuild();
    REQUIRE (compressor != nullptr);
    CHECK (resources.effectMeter ("insert-1") == 0.0f);
    CHECK (resources.effectMeter ("no-such-insert") == 0.0f);

    // A loud sine, well above the threshold.
    const auto* type = dsp::findEffectType ("compressor");
    dsp::EffectParameterValues values {};
    for (size_t i = 0; i < type->parameters.size(); ++i)
        values[i] = type->parameters[i].defaultValue;

    std::vector<float> left (256), right (256);
    for (int block = 0; block < 200; ++block)
    {
        for (size_t i = 0; i < left.size(); ++i)
            left[i] = right[i] = 0.9f * (float) std::sin (0.05 * (double) (block * 256 + (int) i));

        compressor->process (left.data(), right.data(), (int) left.size(), values, {});
    }

    CHECK (resources.effectMeter ("insert-1") > 3.0f);
}

namespace
{
    /** A pitch correction's window on the Vocals track, with a voice that sings what it's told. */
    struct PitchWindow : Fixture
    {
        PitchWindow()
            : insert (edit::addInsert (project, track, "pitch")),
              view (theme, project, insert),
              picture (dynamic_cast<ui::PitchPicture&> (view.getPicture()))
        {
            view.pitchMoments = [this] (std::int64_t position, std::vector<dsp::PitchMoment>& list)
            {
                for (; position < (std::int64_t) sung.size(); ++position)
                    list.push_back (sung[(size_t) position]);
                return position;
            };
        }

        /** Sings (0: silence) for a while, with the window following. */
        void sing (float note, float corrected, double seconds)
        {
            for (int i = 0; i < (int) std::lround (seconds * 100.0); ++i)
            {
                sung.push_back ({ note, corrected });
                if (i % 3 == 0)
                    picture.tick();
            }
            picture.tick();
        }

        void click (int note)
        {
            const auto p = picture.getHandlePosition (note);
            picture.mouseMove (event (picture, p, p));
            picture.mouseDown (event (picture, p, p));
        }

        std::uint16_t notes() const   { return songkey::notesOf (project, mixer::findInsert (project, insert)); }

        void draw()
        {
            juce::Image image (juce::Image::ARGB, view.getWidth(), view.getHeight(), true);
            juce::Graphics g (image);
            view.paintEntireComponent (g, false);
        }

        juce::String insert;
        ui::EffectView view;
        ui::PitchPicture& picture;
        std::vector<dsp::PitchMoment> sung;
    };
}

TEST_CASE ("Clicking the pitch correction's keys chooses the notes it moves to", "[ui][effects][pitch]")
{
    PitchWindow w;
    CHECK (w.view.getTitle() == "Pitch correction - Vocals");
    CHECK (w.picture.getNumHandles() == 12);
    CHECK (w.picture.getKeyText() == "Every note");
    CHECK (w.picture.getHint().contains ("no key yet"));

    edit::setScale (w.project, 10, "major");
    CHECK (w.picture.getKeyText() == "Bb major");
    CHECK (w.picture.getHint().startsWith ("Click a key"));
    CHECK (w.notes() == songkey::Key { 10, "major" }.getNotes());

    // Its own key and scale.
    edit::setInsertParameter (w.project, w.insert, "key", 4.0f);
    CHECK (w.picture.getKeyText() == "Eb major");
    edit::setInsertParameter (w.project, w.insert, "scale", 9.0f);
    CHECK (w.picture.getKeyText() == "D#/Eb blues");
    edit::setInsertParameter (w.project, w.insert, "key", 0.0f);
    edit::setInsertParameter (w.project, w.insert, "scale", 0.0f);

    // Every key can be clicked, black ones too; each click is one undo step.
    for (int note = 0; note < 12; ++note)
    {
        INFO ("note " << note);
        const auto before = w.notes();
        w.click (note);
        CHECK (w.notes() == (before ^ (1 << note)));
        CHECK (w.picture.getKeyText() == "My own notes");
        w.project.getUndoManager().undo();
        CHECK (w.notes() == before);
        CHECK (w.picture.getKeyText() == "Bb major");
    }

    // Elsewhere, nothing happens; the last note stays, and it says why.
    const auto before = w.notes();
    w.picture.mouseDown (Fixture::event (w.picture, { 600.0f, 60.0f }, { 600.0f, 60.0f }));
    CHECK (w.notes() == before);

    for (int note = 0; note < 12; ++note)
        if (note != 5 && ((w.notes() >> note) & 1) != 0)
            w.click (note);
    CHECK (w.notes() == (1 << 5));
    w.click (5);
    CHECK (w.notes() == (1 << 5));
    CHECK (w.picture.getHint().contains ("has to stay"));
    w.click (7);
    CHECK_FALSE (w.picture.getHint().contains ("has to stay"));

    // Sung into live, it says why you hear yourself late.
    edit::setMonitoring (w.project, { w.track }, true);
    CHECK (w.picture.getHint().contains ("18 ms late"));
    edit::setInsertBypassed (w.project, w.insert, true);
    CHECK_FALSE (w.picture.getHint().contains ("late"));
    w.draw();
}

TEST_CASE ("The pitch correction's window draws what's sung, and stands still in silence", "[ui][effects][pitch]")
{
    PitchWindow w;
    w.draw();
    w.sing (0.0f, 0.0f, 1.0);
    CHECK (w.picture.getNumMomentsShown() == 0);     // nobody has sung yet
    CHECK (w.picture.getSungText().isEmpty());

    w.sing (68.7f, 69.0f, 0.5);
    CHECK (w.picture.getNumMomentsShown() == 50);
    CHECK (w.picture.getSungText() == "A4, 30 cents flat");
    w.sing (71.02f, 71.0f, 0.5);
    CHECK (w.picture.getSungText() == "B4, in tune");
    edit::setScale (w.project, 3, "major");
    w.sing (70.25f, 70.0f, 0.5);
    CHECK (w.picture.getSungText() == "Bb4, 25 cents sharp");
    w.sing (71.4f, 72.0f, 0.5);
    CHECK (w.picture.getSungText() == "C5, 60 cents flat");     // (the nearest note of the key: B isn't in it)
    w.draw();

    // After stopping, what was sung stays to be looked at.
    w.sing (0.0f, 0.0f, 10.0);
    const auto shown = w.picture.getNumMomentsShown();
    CHECK (shown < 400);
    CHECK (w.picture.getSungText().isEmpty());
    int drawn = 0;
    DrawCounter::watch (w.picture, drawn);
    w.sing (0.0f, 0.0f, 10.0);
    CHECK (w.picture.getNumMomentsShown() == shown);
    CHECK (drawn == 0);     // (the effect goes on listening, but there's nothing new to draw)
    w.picture.setCachedComponentImage (nullptr);

    // Singing on, it moves again, up to the last six seconds.
    w.sing (46.0f, 46.0f, 8.0);
    CHECK (w.picture.getNumMomentsShown() == 600);
    CHECK (w.picture.getSungText() == "Bb2, in tune");
    w.draw();

    // A speck (the last trace of a note) isn't singing.
    w.sing (0.0f, 0.0f, 0.2);
    w.sing (90.0f, 90.0f, 0.03);
    CHECK (w.picture.getSungText().isEmpty());
    w.draw();
}

TEST_CASE ("The pitch correction's window finds the song's key", "[ui][effects][pitch][key]")
{
    PitchWindow w;
    std::function<void (const KeySearch::Result&)> answer;
    w.view.findKey = [&] (std::function<void (const KeySearch::Result&)> done) { answer = std::move (done); };
    auto& find = w.picture.getFindButton();
    auto& other = w.picture.getOtherKeyButton();
    CHECK_FALSE (other.isVisible());

    // It listens; meanwhile it can't be asked again.
    edit::setInsertParameter (w.project, w.insert, "key", 5.0f);
    find.onClick();
    REQUIRE (answer != nullptr);
    CHECK_FALSE (find.isEnabled());
    CHECK (find.getButtonText() == "Listening...");
    w.picture.tick();

    // Sure: the song gets that key, and the effect follows the song.
    KeySearch::Result result;
    result.found = songkey::Found { { 9, "minor" }, true, { 4, "minor" }, 0.972 };
    answer (result);
    CHECK (find.isEnabled());
    CHECK (find.getButtonText() == "Find the key");
    CHECK (w.picture.getKeyText() == "A minor");
    CHECK (w.project.getState()[ids::scale].toString() == "minor");
    CHECK (w.setting (w.insert, "key") == 0.0f);
    CHECK (w.picture.getHint() == "The song is in A minor: 97% of what's played is in that key.");
    CHECK_FALSE (other.isVisible());
    w.picture.tick();
    CHECK (w.picture.getHint().contains ("97%"));

    // Not sure: the other key is a click away, and back.
    find.onClick();
    result.found->sure = false;
    answer (result);
    CHECK (w.picture.getHint().startsWith ("Probably A minor, but E minor fits nearly as well."));
    REQUIRE (other.isVisible());
    CHECK (other.getButtonText() == "Use E minor");
    other.onClick();
    CHECK (w.picture.getKeyText() == "E minor");
    CHECK (other.getButtonText() == "Use A minor");
    other.onClick();
    CHECK (w.picture.getKeyText() == "A minor");
    w.picture.tick();
    CHECK (other.isVisible());
    w.draw();

    // Changing the notes by hand (or undoing) ends that.
    edit::setScale (w.project, 0, "major");
    CHECK (w.picture.getKeyText() == "C major");
    w.click (1);
    w.picture.tick();
    CHECK_FALSE (other.isVisible());
    CHECK (w.picture.getHint().startsWith ("Click a key"));

    // Nothing to go by.
    find.onClick();
    result.found = std::nullopt;
    answer (result);
    CHECK (w.picture.getHint().startsWith ("There's nothing to go by yet"));
    result.stillLoading = true;
    find.onClick();
    answer (result);
    CHECK (w.picture.getHint().contains ("still loading"));
    CHECK (w.picture.getKeyText() == "My own notes");

    // An answer after the window has closed is ignored.
    {
        ui::EffectView closing (w.theme, w.project, w.insert);
        closing.findKey = w.view.findKey;
        dynamic_cast<ui::PitchPicture&> (closing.getPicture()).getFindButton().onClick();
    }
    result.found = songkey::Found { { 2, "major" }, true, { 4, "minor" }, 1.0 };
    answer (result);
    CHECK (w.picture.getKeyText() == "My own notes");
}

TEST_CASE ("The engine tells the pitch correction's window what was sung", "[engine][effects][pitch]")
{
    MixerResources resources;
    resources.beginBuild();
    auto effect = resources.effect ("insert-1", "pitch", 48000.0);
    resources.endBuild();
    REQUIRE (effect != nullptr);

    const auto* type = dsp::findEffectType ("pitch");
    dsp::EffectParameterValues values {};
    for (size_t i = 0; i < type->parameters.size(); ++i)
        values[i] = type->parameters[i].defaultValue;
    values[dsp::pitchcorrection::speed] = 100.0f;
    values[dsp::pitchcorrection::humanize] = 0.0f;

    auto voice = test::sing (1.0, 48000.0, [] (double) { return 57.3; });
    std::vector<dsp::PitchMoment> moments;
    std::int64_t position = 0;

    for (size_t i = 0; i + 480 <= voice.size(); i += 480)
    {
        effect->process (voice.data() + i, voice.data() + i, 480, values, {});
        position = resources.pitchMoments ("insert-1", position, moments);
    }

    REQUIRE (moments.size() > 90);
    CHECK (position == (std::int64_t) moments.size());
    CHECK_THAT (moments[60].sung, WithinAbs (57.3, 0.03));
    CHECK_THAT (moments[60].corrected, WithinAbs (57.0, 0.03));
    CHECK (resources.pitchMoments ("no-such-insert", 5, moments) == 5);
}
