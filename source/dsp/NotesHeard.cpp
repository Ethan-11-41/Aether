// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "NotesHeard.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include <signalsmith-linear/fft.h>

#include "PitchTracker.h"

namespace aether::dsp::notesheard
{

namespace
{
    constexpr int steps = (int) std::tuple_size_v<Amounts>;
    constexpr double stepsPerSemitone = steps / 12.0;

    int wrapped (int step) noexcept   { return ((step % steps) + steps) % steps; }

    /** Adds a tone (a MIDI note, with cents as fractions), shared between the two steps around it. */
    void addTone (Amounts& amounts, double note, double amount)
    {
        const auto at = note * stepsPerSemitone;
        const auto below = std::floor (at);
        amounts[(size_t) wrapped ((int) below)] += amount * (1.0 - (at - below));
        amounts[(size_t) wrapped ((int) below + 1)] += amount * (at - below);
    }

    double noteOf (double hz) noexcept   { return 69.0 + 12.0 * std::log2 (hz / 440.0); }

    /** Follows one voice: the notes it holds, and how clearly it is one voice. */
    void followVoice (const std::vector<float>& mono, double rate, Heard& heard, const std::function<bool()>& shouldStop)
    {
        constexpr int block = 256;
        PitchTracker tracker;
        tracker.prepare (rate);
        const auto hop = tracker.getHop();
        const auto length = (std::int64_t) mono.size();

        struct Moment { float note = 0.0f, clarity = 0.0f, power = 0.0f; };   // a note of 0: no pitch
        std::vector<Moment> moments;
        moments.reserve ((size_t) (length / hop) + 2);
        std::int64_t next = 0;

        for (std::int64_t at = 0; next < length; at += block)
        {
            if (shouldStop && at % (block * 256) == 0 && shouldStop())
                return;

            std::array<float, block> piece {};
            if (at < length)
                std::copy_n (mono.begin() + at, std::min<std::int64_t> (block, length - at), piece.begin());

            tracker.push (piece.data(), block);

            for (; next < length && next + tracker.getDelay() <= at + block; next += hop)
            {
                const auto reading = tracker.at ((double) next, at + block);
                const auto to = std::min (length, next + hop);
                auto power = 0.0;
                for (auto i = next; i < to; ++i)
                    power += juce::square ((double) mono[(size_t) i]);

                moments.push_back ({ reading.isPitched() ? (float) noteOf (rate / (double) reading.period) : 0.0f,
                                     (float) reading.clarity, (float) (power / (double) (to - next)) });
            }
        }

        // There's sound down to 35 dB below the loud parts.
        std::vector<float> powers;
        for (const auto& m : moments)
            powers.push_back (m.power);

        const auto loud = powers.begin() + (std::ptrdiff_t) (powers.size() * 95 / 100);
        std::nth_element (powers.begin(), loud, powers.end());
        const auto quietest = std::max (1.0e-9f, *loud * 3.0e-4f);
        const auto seconds = hop / rate;

        // Running sums, to average over a whole swing of a vibrato.
        std::vector<double> count (moments.size() + 1), sum (count.size()), squares (count.size());

        for (size_t i = 0; i < moments.size(); ++i)
        {
            auto& m = moments[i];

            if (m.power < quietest)
                m.note = 0.0f;
            else
                heard.soundSeconds += seconds;

            if (m.note > 0.0f && m.clarity >= 0.9f)
                heard.clearSeconds += seconds;

            count[i + 1] = count[i] + (m.note > 0.0f ? 1.0 : 0.0);
            sum[i + 1] = sum[i] + m.note;
            squares[i + 1] = squares[i] + juce::square ((double) m.note);
        }

        // The notes it holds; sliding from one to the next counts less, or not at all.
        const auto around = (size_t) std::max (1, (int) std::lround (0.09 / seconds));

        for (size_t i = 0; i < moments.size(); ++i)
        {
            if (moments[i].note <= 0.0f)
                continue;

            const auto a = i - std::min (i, around), b = std::min (moments.size(), i + around + 1);
            const auto n = count[b] - count[a];
            const auto mean = (sum[b] - sum[a]) / n;
            const auto spread = std::sqrt (std::max (0.0, (squares[b] - squares[a]) / n - mean * mean));

            if (n >= 0.7 * (double) (b - a) && spread < 1.0)
                addTone (heard.voice, mean, seconds * std::min (1.0, 2.0 - 2.0 * spread));
        }
    }

    /** Several notes at once: the clearest tones of the spectrum, in steps of about 0.2 seconds. */
    void findTones (const std::vector<float>& mono, double rate, Heard& heard, const std::function<bool()>& shouldStop)
    {
        auto size = 2048;     // about 0.35 seconds, to tell low notes apart
        while (size * 1.5 < rate * 0.35)
            size *= 2;

        const auto hop = size / 2;
        std::vector<float> window ((size_t) size), x ((size_t) size), level ((size_t) size / 2);
        for (int i = 0; i < size; ++i)
            window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i + 0.5) / size));

        signalsmith::linear::RealFFT<float> fft ((size_t) size);
        std::vector<std::complex<float>> spectrum ((size_t) size / 2);
        const auto lowest = std::max (2, (int) std::ceil (65.0 * size / rate));
        const auto highest = std::min (size / 2 - 2, (int) (2000.0 * size / rate));
        std::vector<std::pair<float, int>> peaks;

        for (int from = 0; from < (int) mono.size(); from += hop)
        {
            if (shouldStop && shouldStop())
                return;

            for (int i = 0; i < size; ++i)
                x[(size_t) i] = from + i < (int) mono.size() ? mono[(size_t) (from + i)] * window[(size_t) i] : 0.0f;

            fft.fft (x.data(), spectrum.data());
            for (int k = lowest - 1; k <= highest + 1; ++k)
                level[(size_t) k] = std::abs (spectrum[(size_t) k]);

            peaks.clear();
            for (int k = lowest; k <= highest; ++k)
                if (level[(size_t) k] > level[(size_t) k - 1] && level[(size_t) k] >= level[(size_t) k + 1])
                    peaks.push_back ({ level[(size_t) k], k });

            const auto count = std::min<size_t> (30, peaks.size());
            std::partial_sort (peaks.begin(), peaks.begin() + (std::ptrdiff_t) count, peaks.end(), std::greater<>());

            if (peaks.empty() || peaks.front().first <= 1.0e-4f * (float) size)
                continue;     // silence

            // Louder moments count more, but not by much.
            const auto strongest = peaks.front().first;
            const auto weight = std::sqrt ((double) strongest / size) * hop / rate;

            for (size_t p = 0; p < count && peaks[p].first > 0.02f * strongest; ++p)
            {
                // Between two steps of the spectrum: the top of the curve through the three around it.
                const auto k = peaks[p].second;
                const auto a = std::log ((double) level[(size_t) k - 1] + 1.0e-12), b = std::log ((double) level[(size_t) k]),
                           c = std::log ((double) level[(size_t) k + 1] + 1.0e-12);
                const auto shift = std::clamp (0.5 * (a - c) / std::min (-1.0e-9, a - 2.0 * b + c), -0.5, 0.5);
                addTone (heard.tones, noteOf ((k + shift) * rate / size), weight * peaks[p].first / strongest);
            }
        }
    }
}

void Heard::add (const Heard& other, double semitones)
{
    const auto shift = (int) std::lround (semitones * stepsPerSemitone);

    for (int i = 0; i < steps; ++i)
    {
        voice[(size_t) wrapped (i + shift)] += other.voice[(size_t) i];
        tones[(size_t) wrapped (i + shift)] += other.tones[(size_t) i];
    }

    soundSeconds += other.soundSeconds;
    clearSeconds += other.clearSeconds;
}

Heard listen (const juce::AudioBuffer<float>& sound, double sampleRate, int from, int length, const std::function<bool()>& shouldStop)
{
    Heard heard;
    from = std::clamp (from, 0, sound.getNumSamples());
    length = std::clamp (length, 0, sound.getNumSamples() - from);

    if (sampleRate <= 0.0 || length < (int) (0.1 * sampleRate) || sound.getNumChannels() == 0)
        return heard;

    std::vector<float> mono ((size_t) length);
    for (int ch = 0; ch < sound.getNumChannels(); ++ch)
        juce::FloatVectorOperations::addWithMultiply (mono.data(), sound.getReadPointer (ch, from), 1.0f / (float) sound.getNumChannels(), length);

    followVoice (mono, sampleRate, heard, shouldStop);
    findTones (mono, sampleRate, heard, shouldStop);
    return heard;
}

} // namespace aether::dsp::notesheard
