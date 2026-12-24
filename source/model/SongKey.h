// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <optional>
#include <vector>

#include "Project.h"
#include "Scales.h"
#include "dsp/NotesHeard.h"

/** Finding the song's key (Milestone 18): from its MIDI notes, and from its recordings if there
    aren't enough of those. The key matters most to pitch correction, which moves a voice to the
    key's notes. */
namespace aether::songkey
{

/** A key: which note it's on (0 = C ... 11 = B), and its scale's id (see Scales.h). */
struct Key
{
    int note = 0;
    juce::String scale { "major" };

    /** "C minor", "F#/Gb major". */
    juce::String getName() const;

    /** Its notes, as bits (bit 0 = C ... 11 = B). */
    std::uint16_t getNotes() const noexcept;

    /** True if its notes are written with flats (Bb rather than A#). */
    bool usesFlats() const noexcept   { return scales::usesFlats (note, scales::isMinorLike (scales::find (scale))); }

    bool operator== (const Key&) const = default;
};

/** Something heard in the song: some notes, or a recording. */
struct Evidence
{
    dsp::notesheard::Amounts amounts {};
    double weight = 0.0;          // how much it counts next to the rest: about how many seconds of notes it is
    bool inTune = true;           // MIDI notes are; a recording can be out of tune as a whole
};

struct Found
{
    Key key;
    bool sure = false;            // false: `next` is nearly as likely
    Key next;                     // the likeliest key with other notes
    double fit = 0.0;             // how much of what was heard is in the key (0 to 1)
};

/** The key ("major" or "minor") that explains what was heard best. Nothing, if there's nothing to
    go by. */
std::optional<Found> find (const std::vector<Evidence>& heard);

/** The song's MIDI notes, except on drum and muted tracks. */
Evidence notesIn (const Project& project);

/** True if notes are plenty to go by, so there's no need to listen to recordings. */
bool isPlenty (const Evidence& notes);

/** Part of a recording. */
struct Part
{
    juce::String file;                       // as in Clip::getFile
    double startSeconds = 0.0, seconds = 0.0;
    double semitones = 0.0;                  // how much higher it's played
};

/** Which parts of the song's recordings to listen to: everything that's played, except Aether's
    own sound effects and muted tracks; from long songs, ten seconds here and there, about
    `mostSeconds` together. */
std::vector<Part> partsToHear (const Project& project, double mostSeconds = 240.0);

/** What was heard in a recording, for `find`. */
Evidence evidenceOf (const dsp::notesheard::Heard& heard);

/** The song's key, chosen or found ("off": none). */
Key keyOf (const Project& project);

/** The key a pitch correction goes by: the song's, or its own. Nothing if its notes are set by hand. */
std::optional<Key> keyOf (const Project& project, const juce::ValueTree& pitchCorrection);

/** The notes a pitch correction moves the voice to, as bits (bit 0 = C ... 11 = B). */
std::uint16_t notesOf (const Project& project, const juce::ValueTree& pitchCorrection);

} // namespace aether::songkey

namespace aether::edit
{
    /** Sets the song's key; a pitch correction given (its insert's id) then follows it. One undo step. */
    void setSongKey (Project& project, const songkey::Key& key, const juce::String& pitchCorrectionId = {});

    /** Allows a note (0 = C ... 11 = B) in a pitch correction, or takes it away. Its scale becomes
        "My own notes", starting from the notes it had. The last note can't be taken away. One undo
        step; false if nothing changed. */
    bool toggleCorrectionNote (Project& project, const juce::String& insertId, int note);
}
