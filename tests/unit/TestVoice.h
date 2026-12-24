// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <vector>

#include <juce_core/juce_core.h>

/** A made-up singing voice for the pitch correction's tests: pulses at an exactly known pitch,
    through the resonances of an "ah". */
namespace aether::test
{

/** `noteAt` gives the pitch at a time in seconds, as a MIDI note with cents as fractions (0 or
    less: silence there, or an "s" where it's negative). */
inline std::vector<float> sing (double seconds, double rate, const std::function<double (double)>& noteAt, float level = 0.3f)
{
    std::vector<double> out ((size_t) (seconds * rate), 0.0);
    std::mt19937 random (7);
    std::uniform_real_distribution<double> noise (-1.0, 1.0);
    constexpr int fine = 4;                      // pulses placed to a quarter of a sample
    auto phase = 0.0, lastFlow = 0.0;

    for (size_t i = 0; i < out.size(); ++i)
    {
        const auto note = noteAt ((double) i / rate);

        if (note <= 0.0)
        {
            phase = 0.0;
            lastFlow = 0.0;
            continue;
        }

        const auto hz = 440.0 * std::pow (2.0, (note - 69.0) / 12.0);

        for (int k = 0; k < fine; ++k)
        {
            phase += hz / (rate * fine);
            phase -= std::floor (phase);
            const auto flow = phase < 0.42 ? 0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * phase / 0.42)
                            : phase < 0.62 ? std::cos (juce::MathConstants<double>::pi * (phase - 0.42) / 0.4) : 0.0;
            out[i] += (flow - lastFlow) * (rate / hz) / 200.0;
            lastFlow = flow;
        }

        out[i] += 0.002 * noise (random);
    }

    for (const auto& [hz, width] : { std::pair { 730.0, 90.0 }, { 1090.0, 110.0 }, { 2440.0, 170.0 }, { 3400.0, 250.0 } })
    {
        const auto r = std::exp (-juce::MathConstants<double>::pi * width / rate);
        const auto a1 = -2.0 * r * std::cos (juce::MathConstants<double>::twoPi * hz / rate), a2 = r * r;
        auto y1 = 0.0, y2 = 0.0;

        for (auto& x : out)
        {
            const auto y = x * (1.0 + a1 + a2) - a1 * y1 - a2 * y2;
            y2 = y1;
            y1 = y;
            x = y;
        }
    }

    auto peak = 1.0e-9;
    for (const auto x : out)
        peak = std::max (peak, std::abs (x));

    std::vector<float> voice (out.size());
    for (size_t i = 0; i < out.size(); ++i)
    {
        voice[i] = (float) (out[i] / peak) * level;

        if (noteAt ((double) i / rate) < 0.0)
            voice[i] += (float) noise (random) * level * 0.3f;
    }
    return voice;
}

/** The pitch around a sample, as a MIDI note, looked for within a semitone of `near`: how far the
    sound must move to fit itself best, several periods later. */
inline double noteOf (const std::vector<float>& sound, double rate, size_t around, double near)
{
    const auto period = rate / (440.0 * std::pow (2.0, (near - 69.0) / 12.0));
    const auto periods = std::max (1, (int) (0.02 * rate / period));
    const auto window = (int) (0.03 * rate);
    const auto from = (int) (period * periods * 0.95), to = (int) (period * periods * 1.06) + 1;
    const auto start = (int) around - (window + from) / 2;

    if (start < 0 || start + window + to + 2 >= (int) sound.size())
        return 0.0;

    const auto fitAt = [&] (int lag)
    {
        auto sum = 0.0, a = 1.0e-12, b = 1.0e-12;
        for (int i = 0; i < window; ++i)
        {
            const double x = sound[(size_t) (start + i)], y = sound[(size_t) (start + i + lag)];
            sum += x * y;
            a += x * x;
            b += y * y;
        }
        return sum / std::sqrt (a * b);
    };

    int best = from;
    auto most = -2.0;
    for (int lag = from; lag <= to; ++lag)
        if (const auto fit = fitAt (lag); fit > most)
        {
            most = fit;
            best = lag;
        }

    const auto before = fitAt (best - 1), after = fitAt (best + 1);
    const auto bend = before - 2.0 * most + after;
    const auto lag = best + (bend < -1.0e-12 ? 0.5 * (before - after) / bend : 0.0);
    return 69.0 + 12.0 * std::log2 (rate * periods / lag / 440.0);
}

} // namespace aether::test
