// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include <juce_core/juce_core.h>

#include "rt/RealtimeAnnotations.h"

namespace aether
{

/** Plays a stereo sound a fixed time later, to keep it in step with the same moment of the song
    coming out of an effect that listens ahead (docs/ARCHITECTURE.md, "Staying in time").

    It is made on the UI thread; process() runs on the audio thread. If it starts while the song
    is playing, or its delay changes, the sound fades from the one into the other. */
class SteadyDelay
{
public:
    /** `whilePlaying`: it's put into a sound that is already playing (otherwise there is nothing
        to fade from). */
    SteadyDelay (int longestDelay, double sampleRate, bool whilePlaying)
        : longest (std::max (1, longestDelay)),
          mask (juce::nextPowerOfTwo (longest + 1) - 1),
          left ((size_t) mask + 1, 0.0f), right ((size_t) mask + 1, 0.0f),
          fadeLength (std::max (1, (int) (0.01 * sampleRate))),
          startLength (std::max (1, (int) (0.005 * sampleRate))),
          started (whilePlaying ? 0 : startLength), current (whilePlaying ? 0 : -1)
    {
    }

    int getLongestDelay() const noexcept   { return longest; }

    /** Delays the sound in place. */
    void process (float* l, float* r, int numSamples, int delay) noexcept AETHER_NONBLOCKING
    {
        delay = std::clamp (delay, 0, longest);

        if (current < 0)
            current = delay;

        if (fadeLeft == 0 && delay != current)
        {
            next = delay;
            fadeLeft = fadeLength;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const auto x = l[i], y = r[i];

            // (What went before the first sound is silence: it starts softly.)
            const auto gain = started < startLength ? (float) ++started / (float) startLength : 1.0f;
            left[(size_t) (position & mask)] = x * gain;
            right[(size_t) (position & mask)] = y * gain;

            const auto from = [this, x, y] (int ago)
            {
                const auto at = (size_t) ((position - ago) & mask);
                return ago == 0 ? std::pair { x, y } : std::pair { left[at], right[at] };
            };

            auto [a, b] = from (current);

            if (fadeLeft > 0)
            {
                const auto along = 1.0f - (float) --fadeLeft / (float) fadeLength;
                const auto [c, d] = from (next);
                a += along * (c - a);
                b += along * (d - b);

                if (fadeLeft == 0)
                    current = next;
            }

            l[i] = a;
            r[i] = b;
            ++position;
        }
    }

private:
    int longest, mask;
    std::vector<float> left, right;
    int fadeLength, startLength, started;
    int current, next = 0, fadeLeft = 0;    // current: -1 until the first sound
    std::int64_t position = 0;
};

} // namespace aether
