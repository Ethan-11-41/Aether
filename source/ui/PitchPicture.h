// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <vector>

#include "EffectPictures.h"
#include "model/SongKey.h"

namespace aether::ui
{

/** The top of the pitch correction's window (Milestone 18).

    On the left, an octave of piano keys: the lit ones are the notes it moves the voice to (click
    one to allow it or leave it out), with the key's name above and a button that finds the song's
    key (and one to try the other key, if two fit nearly as well). On the right, the last few
    seconds: what was sung as one line, and where it was moved to as another. The picture stands
    still while nobody sings, so a phrase can be looked at after stopping. */
class PitchPicture final : public EffectPicture
{
public:
    PitchPicture (const Theme& theme, Project& project, const juce::String& insertId);

    void tick() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

    /** The twelve keys, from C, and where to click each. */
    int getNumHandles() const override   { return 12; }
    juce::Point<float> getHandlePosition (int note) const override;

    // For the tests.
    juce::TextButton& getFindButton() noexcept             { return findButton; }
    juce::TextButton& getOtherKeyButton() noexcept         { return otherKeyButton; }
    juce::String getKeyText() const;                       // "C minor", "Every note", "My own notes"
    juce::String getHint() const;                          // what's written under the keys
    int getNumMomentsShown() const noexcept                { return (int) shown.size(); }

    /** "A4, 32 cents flat": how far the voice is just now from the nearest note it may be moved
        to (empty when nobody sings). */
    juce::String getSungText() const;

private:
    struct View { float low = 0.0f, high = 0.0f; };        // the notes at the bottom and top edges

    juce::Rectangle<float> keyArea (int note) const;
    int keyAt (juce::Point<float> position) const;
    std::uint16_t allowedNotes() const;
    bool usesFlats() const;
    int noteNow() const;                                   // 0..11, or -1: where the voice is moved to now
    View viewFor() const;
    void findStretches();
    void drawKeys (juce::Graphics&) const;
    void drawLines (juce::Graphics&) const;
    void drawCaption (juce::Graphics&) const;
    void search();
    void showFound (const juce::String& text, std::optional<songkey::Key> otherKey = {});
    void useOtherKey();

    static constexpr int secondsShown = 6;

    juce::TextButton findButton { "Find the key" };
    juce::TextButton otherKeyButton;                       // "Use F major": when two keys fit nearly as well
    juce::String found;                                    // what "Find the key" says, until the notes change
    std::uint16_t foundNotes = 0;
    std::optional<songkey::Key> foundKey, otherKey;
    bool searching = false;
    int hovering = -1;
    juce::Rectangle<float> panelArea, keysArea, textArea, captionArea, graphArea;

    std::int64_t position = 0;                             // the next moment to ask for
    std::vector<dsp::PitchMoment> fresh, shown;            // just arrived; in the picture (the newest last)
    std::vector<std::pair<size_t, size_t>> stretches;      // from where to where in `shown` a voice is held
    int quietMoments = 0;                                  // how many since something was sung
    View view;                                             // follows the voice up and down, smoothly
};

} // namespace aether::ui
