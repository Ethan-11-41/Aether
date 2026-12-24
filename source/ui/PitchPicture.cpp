// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "PitchPicture.h"

#include <cmath>

#include "dsp/Effect.h"
#include "dsp/PitchCorrection.h"
#include "model/MidiClips.h"
#include "model/Mixer.h"
#include "model/SongKey.h"

namespace aether::ui
{

namespace
{
    namespace pc = dsp::pitchcorrection;

    constexpr int perSecond = dsp::Effect::pitchMomentsPerSecond;
    constexpr int quietBeforeStill = perSecond * 3 / 2;    // the picture stands still after this much silence
    constexpr float panelWidth = 262.0f;
    constexpr float leastRange = 14.0f, mostRange = 38.0f; // semitones from the bottom to the top

    constexpr bool isBlack (int note) noexcept   { return note == 1 || note == 3 || note == 6 || note == 8 || note == 10; }
}

PitchPicture::PitchPicture (const Theme& t, Project& p, const juce::String& id)
    : EffectPicture (t, p, id)
{
    findButton.setTooltip ("Listens to the song's notes and recordings, and sets the key they're in (for the whole song: "
                           "the piano roll shows it too)");
    findButton.onClick = [this] { search(); };
    addAndMakeVisible (findButton);
    otherKeyButton.setTooltip ("Sets the song's key to the other one that fits, to hear which sounds right");
    otherKeyButton.onClick = [this] { useOtherKey(); };
    addChildComponent (otherKeyButton);
}

//==============================================================================
std::uint16_t PitchPicture::allowedNotes() const   { return songkey::notesOf (project, insert()); }

juce::String PitchPicture::getKeyText() const
{
    const auto key = songkey::keyOf (project, insert());

    if (! key)
        return "My own notes";

    return scales::highlights (scales::find (key->scale)) ? key->getName() : juce::String ("Every note");
}

bool PitchPicture::usesFlats() const
{
    return songkey::keyOf (project, insert()).value_or (songkey::keyOf (project)).usesFlats();
}

juce::String PitchPicture::getHint() const
{
    const auto channel = insert().getParent().getParent();

    if (found.isNotEmpty())
        return found;

    // Heard live, the voice comes out a little later.
    if (channel.hasType (ids::Track) && Track (channel).isMonitoring() && ! (bool) insert()[ids::bypass])
        return "While you sing into this track, you hear yourself " + juce::String (juce::roundToInt (pc::lookAheadSeconds * 1000.0))
             + " ms late because of this effect. The recording itself isn't changed by it, so you can switch it off while you record.";

    if (juce::roundToInt (value (pc::scale)) == 0 && ! scales::highlights (scales::find (songkey::keyOf (project).scale)))
        return "The song has no key yet, so it only moves the voice to the nearest of all the notes. "
               "Press \"Find the key\", or choose one below.";

    return "Click a key to leave that note out, or to allow it.";
}

void PitchPicture::search()
{
    if (searching || findKey == nullptr)
        return;

    searching = true;
    showFound ({});
    findButton.setButtonText ("Listening...");
    findButton.setEnabled (false);
    repaint();

    findKey ([safeThis = juce::Component::SafePointer<PitchPicture> (this)] (const KeySearch::Result& result)
    {
        if (safeThis == nullptr)
            return;

        auto& me = *safeThis;
        me.searching = false;
        me.findButton.setButtonText ("Find the key");
        me.findButton.setEnabled (true);

        if (! result.found)
        {
            me.showFound (result.describe() + (result.stillLoading ? "" : " Choose the key below."));
            return;
        }

        edit::setSongKey (me.project, result.found->key, me.insertId);
        me.foundKey = result.found->key;

        if (result.found->sure)
            me.showFound (result.describe());
        else
            me.showFound (result.describe() + " Try both, and keep the one that sounds right.", result.found->next);
    });
}

void PitchPicture::showFound (const juce::String& text, std::optional<songkey::Key> other)
{
    found = text;
    foundNotes = allowedNotes();
    otherKey = std::move (other);
    otherKeyButton.setVisible (otherKey.has_value());

    if (otherKey)
        otherKeyButton.setButtonText ("Use " + otherKey->getName());

    repaint();
}

void PitchPicture::useOtherKey()
{
    if (! otherKey || ! foundKey)
        return;

    // And back again with the next click.
    const auto other = *otherKey, before = *foundKey;
    edit::setSongKey (project, other, insertId);
    foundKey = other;
    showFound ("Now it's " + other.getName() + ". Listen: if some notes go to the wrong place, " + before.getName() + " is the better one.", before);
}

//==============================================================================
void PitchPicture::tick()
{
    // What it found is old news once the notes are changed.
    if (found.isNotEmpty() && ! searching && allowedNotes() != foundNotes)
        showFound ({});

    fresh.clear();
    if (pitchMoments != nullptr)
        position = pitchMoments (position, fresh);

    for (const auto& moment : fresh)
    {
        quietMoments = moment.sung > 0.0f ? 0 : quietMoments + 1;

        // Nobody sings (or it isn't playing): what was sung last stays where it is.
        if (quietMoments <= quietBeforeStill && (moment.sung > 0.0f || ! shown.empty()))
            shown.push_back (moment);
    }

    constexpr size_t most = secondsShown * perSecond;
    if (shown.size() > most)
        shown.erase (shown.begin(), shown.end() - (std::ptrdiff_t) most);

    findStretches();

    // The notes in view follow the voice.
    const auto wanted = viewFor();
    const auto before = view;

    if (view.high <= view.low)
    {
        view = wanted;
    }
    else
    {
        const auto follow = [] (float& edge, float to) { edge = std::abs (to - edge) < 0.02f ? to : edge + (to - edge) * 0.14f; };
        follow (view.low, wanted.low);
        follow (view.high, wanted.high);
    }

    if (! fresh.empty() || ! juce::exactlyEqual (before.low, view.low) || ! juce::exactlyEqual (before.high, view.high))
        repaint();
}

void PitchPicture::findStretches()
{
    // Where the pitch carries on for a moment. What doesn't (the last trace of a note ringing out,
    // a click, half an "s") isn't singing, and isn't drawn.
    constexpr size_t shortest = perSecond / 20;
    stretches.clear();

    for (size_t from = 0; from < shown.size();)
    {
        auto to = from + 1;

        if (shown[from].sung > 0.0f)
        {
            while (to < shown.size() && shown[to].sung > 0.0f && std::abs (shown[to].sung - shown[to - 1].sung) < 1.5f)
                ++to;

            if (to - from >= shortest)
                stretches.push_back ({ from, to });
        }

        from = to;
    }
}

PitchPicture::View PitchPicture::viewFor() const
{
    auto low = 200.0f, high = 0.0f;

    // The latest matter most: going back in time, as long as it all fits.
    for (auto s = stretches.rbegin(); s != stretches.rend(); ++s)
    {
        auto newLow = low, newHigh = high;

        for (auto i = s->first; i < s->second; ++i)
        {
            newLow = std::min ({ newLow, shown[i].sung, shown[i].corrected });
            newHigh = std::max ({ newHigh, shown[i].sung, shown[i].corrected });
        }

        if (newHigh - newLow > mostRange - 4.0f && high > 0.0f)
            break;

        low = newLow;
        high = newHigh;
    }

    if (high <= 0.0f)
        return { 52.0f, 72.0f };      // nothing sung yet

    const auto middle = (low + high) / 2.0f, range = std::clamp (high - low + 4.0f, leastRange, mostRange);
    return { middle - range / 2.0f, middle + range / 2.0f };
}

int PitchPicture::noteNow() const
{
    if (quietMoments > 0 || stretches.empty() || stretches.back().second < shown.size())
        return -1;

    return ((juce::roundToInt (shown.back().corrected) % 12) + 12) % 12;
}

juce::String PitchPicture::getSungText() const
{
    if (noteNow() < 0)
        return {};

    // An average (over a swing of a vibrato), so it can be read.
    const auto [from, to] = stretches.back();
    const auto count = std::min<size_t> (perSecond / 5, to - from);
    auto sum = 0.0;
    for (auto i = to - count; i < to; ++i)
        sum += shown[i].sung;

    const auto note = sum / (double) count - value (pc::tuning) / 100.0;
    const auto nearest = juce::roundToInt (note);
    const auto cents = juce::roundToInt ((note - nearest) * 100.0);
    return midi::noteName (nearest, usesFlats())
         + (std::abs (cents) < 5 ? juce::String (", in tune") : ", " + juce::String (std::abs (cents)) + " cents " + (cents < 0 ? "flat" : "sharp"));
}

//==============================================================================
void PitchPicture::resized()
{
    auto area = getLocalBounds().toFloat().reduced (8.0f);
    panelArea = area.removeFromLeft (panelWidth);
    area.removeFromLeft (10.0f);
    graphArea = area;

    auto panel = panelArea;
    panel.removeFromTop (24.0f);      // the key's name
    const auto textHeight = panel.getHeight() > 180.0f ? 76.0f : 62.0f;
    textArea = panel.removeFromBottom (textHeight);
    auto buttons = panel.removeFromBottom (26.0f);
    findButton.setBounds (buttons.removeFromLeft (112.0f).toNearestInt());
    otherKeyButton.setBounds (buttons.withTrimmedLeft (8.0f).toNearestInt());
    panel.removeFromBottom (7.0f);
    keysArea = panel;
}

juce::Rectangle<float> PitchPicture::keyArea (int note) const
{
    // Seven white keys side by side; the black ones over the gaps between them.
    constexpr int whiteBefore[] { 0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6 };
    const auto width = keysArea.getWidth() / 7.0f;

    if (isBlack (note))
        return { keysArea.getX() + width * (float) whiteBefore[note] - width * 0.33f, keysArea.getY(), width * 0.66f, keysArea.getHeight() * 0.62f };

    return { keysArea.getX() + width * (float) whiteBefore[note], keysArea.getY(), width, keysArea.getHeight() };
}

juce::Point<float> PitchPicture::getHandlePosition (int note) const
{
    const auto key = keyArea (note);
    return isBlack (note) ? key.getCentre() : juce::Point<float> (key.getCentreX(), key.getBottom() - key.getHeight() * 0.18f);
}

int PitchPicture::keyAt (juce::Point<float> p) const
{
    // The black keys are on top.
    for (const auto black : { true, false })
        for (int note = 0; note < 12; ++note)
            if (isBlack (note) == black && keyArea (note).contains (p))
                return note;

    return -1;
}

void PitchPicture::mouseMove (const juce::MouseEvent& e)
{
    const auto note = keyAt (e.position);
    setMouseCursor (note >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    setTooltip (note >= 0 ? (((allowedNotes() >> note) & 1) != 0 ? "The voice can be moved to this note. Click to leave it out."
                                                                 : "The voice is never moved to this note. Click to allow it.")
                          : graphArea.contains (e.position)
                                ? "The last seconds: what was sung, and where it was moved to. The brighter rows are the notes it's allowed to use."
                                : "");

    if (std::exchange (hovering, note) != note)
        repaint();
}

void PitchPicture::mouseExit (const juce::MouseEvent&)
{
    if (std::exchange (hovering, -1) >= 0)
        repaint();
}

void PitchPicture::mouseDown (const juce::MouseEvent& e)
{
    if (const auto note = keyAt (e.position); note >= 0 && ! e.mods.isPopupMenu())
    {
        showFound (edit::toggleCorrectionNote (project, insertId, note) ? juce::String()
                                                                        : "One note has to stay, for the voice to go to.");
    }
}

//==============================================================================
void PitchPicture::paint (juce::Graphics& g)
{
    drawBackground (g, getLocalBounds().toFloat());

    // The key's name, and what to do next.
    g.setColour (theme.text);
    g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    g.drawText (getKeyText(), panelArea.withHeight (20.0f), juce::Justification::centredLeft);
    g.setColour (theme.textDim);
    g.setFont (juce::FontOptions (12.0f));
    g.drawText ("the notes it moves to", panelArea.withHeight (20.0f), juce::Justification::centredRight);
    g.setColour (found.isNotEmpty() ? theme.text : theme.textDim);
    g.drawFittedText (getHint(), textArea.withTrimmedTop (6.0f).toNearestInt(), juce::Justification::topLeft, 5, 1.0f);

    drawKeys (g);
    drawLines (g);
}

void PitchPicture::drawKeys (juce::Graphics& g) const
{
    const auto allowed = allowedNotes();
    const auto now = noteNow();
    const auto flats = usesFlats();
    const auto off = (bool) insert()[ids::bypass];
    const auto lit = off ? theme.textDim : theme.accent;

    for (const auto black : { false, true })
        for (int note = 0; note < 12; ++note)
        {
            if (isBlack (note) != black)
                continue;

            const auto key = keyArea (note).reduced (1.0f, 0.0f);
            const auto on = ((allowed >> note) & 1) != 0;
            auto colour = on ? (black ? lit.withMultipliedBrightness (0.66f) : lit)
                             : (black ? theme.background : theme.outline.brighter (0.15f));

            if (note == hovering)
                colour = colour.brighter (0.25f);

            juce::Path shape;
            shape.addRoundedRectangle (key.getX(), key.getY(), key.getWidth(), key.getHeight(), 3.0f, 3.0f, false, false, true, true);
            g.setColour (colour);
            g.fillPath (shape);
            g.setColour (note == now ? theme.text : theme.meterBackground);
            g.strokePath (shape, juce::PathStrokeType (note == now ? 2.5f : 1.0f));

            g.setColour (on ? theme.accentText : theme.textDim);
            g.setFont (juce::FontOptions (black ? 10.0f : 12.0f, on ? juce::Font::bold : juce::Font::plain));
            g.drawText (midi::noteName (60 + note, flats).dropLastCharacters (1), key.withTrimmedTop (key.getHeight() - 18.0f), juce::Justification::centred);
        }
}

void PitchPicture::drawLines (juce::Graphics& g) const
{
    if (graphArea.getWidth() < 60.0f)
        return;

    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (graphArea.toNearestInt());

    const auto allowed = allowedNotes();
    const auto shownView = view.high > view.low ? view : viewFor();
    const auto laneHeight = graphArea.getHeight() / (shownView.high - shownView.low);
    const auto yFor = [&] (float note) { return graphArea.getBottom() - (note - shownView.low) * laneHeight; };

    // A row for each note, brighter if it's allowed.
    g.setFont (juce::FontOptions (juce::jlimit (9.0f, 11.5f, laneHeight)));
    const auto tuning = value (pc::tuning) / 100.0f;
    const auto flats = usesFlats();

    for (auto note = (int) std::floor (shownView.low) - 1; note <= (int) std::ceil (shownView.high) + 1; ++note)
    {
        const auto lane = juce::Rectangle<float> (graphArea.getX(), yFor ((float) note + tuning) - laneHeight / 2.0f, graphArea.getWidth(), laneHeight);
        const auto on = ((allowed >> (((note % 12) + 12) % 12)) & 1) != 0;

        if (on)
        {
            g.setColour (theme.accent.withAlpha (0.13f));
            g.fillRect (lane.reduced (0.0f, 0.75f));
            g.setColour (theme.textDim);

            if (laneHeight >= 8.0f)
                g.drawText (midi::noteName (note, flats), lane.withWidth (34.0f).expanded (0.0f, 3.0f).translated (5.0f, 0.0f), juce::Justification::centredLeft);
        }
    }

    // What was sung, and where it went: the newest at the right.
    const auto lines = graphArea.withTrimmedLeft (38.0f);
    const auto step = lines.getWidth() / (float) (secondsShown * perSecond - 1);

    const auto draw = [&] (float dsp::PitchMoment::* pitch, juce::Colour colour, float thickness)
    {
        juce::Path line;

        for (const auto& [from, to] : stretches)
            for (auto i = from; i < to; ++i)
            {
                const auto x = lines.getRight() - step * (float) (shown.size() - 1 - i);

                if (i == from)
                    line.startNewSubPath (x, yFor (shown[i].*pitch));
                else
                    line.lineTo (x, yFor (shown[i].*pitch));
            }

        g.setColour (colour);
        g.strokePath (line, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };

    draw (&dsp::PitchMoment::sung, theme.warning.withAlpha (0.9f), 1.6f);
    draw (&dsp::PitchMoment::corrected, theme.accent.brighter (0.2f), 2.4f);

    // What the lines are.
    auto legend = graphArea.reduced (6.0f, 4.0f).removeFromTop (19.0f);
    const auto box = [&] (juce::Rectangle<float> area)
    {
        g.setColour (theme.meterBackground.withAlpha (0.85f));
        g.fillRoundedRectangle (area, 4.0f);
    };

    if ((bool) insert()[ids::bypass])
    {
        g.setFont (juce::FontOptions (13.0f));
        box (legend.removeFromRight (std::min (legend.getWidth(), 300.0f)));
        g.setColour (theme.warning);
        g.drawText ("Switched off: you hear the voice as it was sung", graphArea.reduced (12.0f, 4.0f).removeFromTop (19.0f), juce::Justification::centredRight);
    }
    else
    {
        g.setFont (juce::FontOptions (11.5f));
        const std::pair<juce::String, juce::Colour> entries[] { { "what was sung", theme.warning }, { "where it's moved to", theme.accent.brighter (0.2f) } };
        constexpr auto lineWidth = 18.0f, gap = 8.0f;
        auto width = gap;
        for (const auto& [name, colour] : entries)
            width += lineWidth + 6.0f + juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), name) + gap;

        auto area = legend.removeFromRight (width);
        box (area);
        area.removeFromLeft (gap);

        for (const auto& [name, colour] : entries)
        {
            g.setColour (colour);
            g.fillRect (area.removeFromLeft (lineWidth).withSizeKeepingCentre (lineWidth - 2.0f, 2.5f));
            area.removeFromLeft (6.0f);
            g.setColour (theme.text);
            g.drawText (name, area.removeFromLeft (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), name) + gap), juce::Justification::centredLeft);
        }
    }

    if (shown.empty())
    {
        g.setColour (theme.textDim);
        g.setFont (juce::FontOptions (13.5f));
        g.drawFittedText ("Play the song: the voice is drawn here as it's sung, and where it's moved to.\nIt follows one voice at a time, not chords.",
                          lines.reduced (20.0f, 30.0f).toNearestInt(), juce::Justification::centred, 3);
    }
    else if (const auto sung = getSungText(); sung.isNotEmpty())
    {
        const auto text = graphArea.reduced (6.0f, 4.0f).removeFromBottom (21.0f).removeFromRight (142.0f);
        box (text);
        g.setColour (theme.text);
        g.setFont (juce::FontOptions (13.0f));
        g.drawText (sung, text.reduced (6.0f, 0.0f), juce::Justification::centredRight);
    }
}

} // namespace aether::ui
