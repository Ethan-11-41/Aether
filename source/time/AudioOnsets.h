// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "TempoDetect.h"

/** Finding where things start in a recording (Milestone 17): drum hits, plucked or struck notes,
    strummed chords. Their times go to the same beat finder as MIDI (time/TempoDetect), so a
    recording played without the metronome can be made steady, or the song's tempo can follow it.

    How: every 5 ms, the sound's spectrum (in bands a third of an octave wide) is compared with
    just before; how much louder the bands got, added up, is how much of a hit there is. Each
    band is measured against its own background noise, so hiss, hum and room noise in a quiet
    moment don't count. Peaks that stand out from their surroundings are hits; each is then moved
    to the exact sample where its sound starts, listening to the part of the spectrum that jumped
    (so a hi-hat over a ringing bass is found where the hi-hat starts). Hits less than 45 ms apart
    (a clap's bursts, a flam) are one hit. A hit whose sound is mostly low (a kick drum, a bass
    note) is marked as low: low hits count more for where bars start, as bass notes do in MIDI.

    Plain C++, not for the audio thread (a 3-minute recording takes a fraction of a second).
*/
namespace aether::audioonsets
{

struct Hit
{
    juce::int64 sample = 0;   // where it starts in the recording
    float strength = 0.0f;    // 0..1 (1: the strongest hits): how much it stands out
    float low = 0.0f;         // 0..1: how much of it is low (kick drum, bass)
};

/** The hits in `audio` (both channels together), in order. */
std::vector<Hit> detect (const juce::AudioBuffer<float>& audio, double sampleRate);

/** The hits as "notes" for the beat finder: `seconds` from the recording's start (plus
    `startSeconds`), loud hits as hard notes, low hits as low notes. */
std::vector<tempodetect::PlayedNote> asNotes (const std::vector<Hit>& hits, double sampleRate, double startSeconds = 0.0);

} // namespace aether::audioonsets
