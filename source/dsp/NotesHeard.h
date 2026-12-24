// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <array>
#include <functional>

#include <juce_audio_basics/juce_audio_basics.h>

/** Which notes are heard in a recording (Milestone 18), to find the song's key. */
namespace aether::dsp::notesheard
{

/** How long each pitch is heard, whatever its octave: 120 steps of a tenth of a semitone, from C
    up to the next C. (Finer than notes, so a recording that's out of tune can still be matched to
    them.) Only how the steps compare matters. */
using Amounts = std::array<double, 120>;

/** What was heard in a recording, or in part of it. It's listened to in two ways: as one voice,
    followed note by note the way pitch correction does it, and as several notes at once, by the
    clearest tones in it. */
struct Heard
{
    Amounts voice {}, tones {};
    double soundSeconds = 0.0;      // how long there's any sound
    double clearSeconds = 0.0;      // how long of that is clearly one note at a time

    /** A voice, or an instrument playing one note at a time. (One voice is that clear nearly all
        the time, breaths and consonants included; chords and whole songs less than half.) */
    bool isOneVoice() const noexcept             { return clearSeconds >= 0.6 * soundSeconds; }
    const Amounts& getAmounts() const noexcept   { return isOneVoice() ? voice : tones; }

    /** Adds another part of the same recording, played `semitones` higher. */
    void add (const Heard& other, double semitones = 0.0);
};

/** Listens to part of a recording. Not for the audio thread: it takes nearly a hundredth of the
    part's length. It gives up when `shouldStop` says so. */
Heard listen (const juce::AudioBuffer<float>& sound, double sampleRate, int from, int length,
              const std::function<bool()>& shouldStop = {});

} // namespace aether::dsp::notesheard
