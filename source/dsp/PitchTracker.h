// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "Biquad.h"
#include "engine/rt/RealtimeAnnotations.h"

namespace aether::dsp
{

/** Follows the pitch of one voice, or of an instrument playing one note at a time, while it
    plays (Milestone 18): the ear of the pitch correction.

    Every 2.7 ms it compares the sound with itself a little later (the normalised
    cross-correlation): where a sound repeats, the distance is its period. Each moment has a few
    possible answers (twice the period fits as well, and half of it often almost); the smoothest
    path through them is taken, looking a little ahead, and "no clear pitch" is always one of the
    answers (breaths, "s", silence, chords).

    prepare() allocates; the rest may run on the audio thread. What it answers doesn't depend on
    how the sound is cut into blocks. */
class PitchTracker
{
public:
    static constexpr double lowestHz = 65.0, highestHz = 1400.0;

    /** What was heard around one moment. */
    struct Reading
    {
        std::int64_t sample = 0;     // the moment, counted from the first sample pushed
        float period = 0.0f;         // in samples; 0: no clear pitch
        float clarity = 0.0f;        // how well it repeats (0 to 1)

        bool isPitched() const noexcept   { return period > 0.0f; }
    };

    void prepare (double sampleRate);
    void reset() noexcept AETHER_NONBLOCKING;

    void push (const float* samples, int numSamples) noexcept AETHER_NONBLOCKING;

    /** The reading for a moment is there once this many samples after it have been pushed. */
    int getDelay() const noexcept   { return delay; }

    /** Samples from one reading to the next. */
    int getHop() const noexcept     { return hop * factor; }

    /** The reading nearest to a moment, of those that were there once `available` samples had
        been pushed (the last few hundred are kept). */
    Reading at (double sample, std::int64_t available) const noexcept AETHER_NONBLOCKING;

private:
    static constexpr int maxCandidates = 6, lookAhead = 1, hop = 32, numReadings = 256;

    struct Candidate
    {
        float lag = 0.0f, clarity = 0.0f;    // lag 0: no clear pitch
        float cost = 0.0f;
        int from = 0;                        // the candidate before it on the best path
    };

    struct Moment
    {
        std::array<Candidate, maxCandidates + 1> candidates {};
        int count = 0;
    };

    void addSlowSample (float x) noexcept AETHER_NONBLOCKING;
    void listen() noexcept AETHER_NONBLOCKING;
    std::int64_t centreOf (std::int64_t moment) const noexcept AETHER_NONBLOCKING;

    double rate = 48000.0;
    int factor = 4, delay = 0;                // factor: the sound is looked at about 12,000 times a second
    BiquadCoefficients rumbleFilter;
    BiquadState rumbleState;

    // The low-pass before that.
    std::vector<float> lowPass, recent;
    int recentPosition = 0, untilNext = 0;

    // The slowed-down sound (each sample is kept twice, so any stretch of it lies in one piece).
    static constexpr int slowSize = 1024;
    std::array<float, slowSize * 2> slow {};
    std::int64_t slowCount = 0;
    int minLag = 8, maxLag = 185, shortestWindow = 60, span = 378, ahead = 189;

    std::vector<float> clarities, stretch;
    std::vector<double> energyBefore;
    double loudest = 0.0;

    std::array<Moment, 8> moments {};         // the last few (a ring)
    std::int64_t momentCount = 0;
    std::array<Reading, numReadings> readings {};
};

} // namespace aether::dsp
