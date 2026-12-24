// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "AudioOnsets.h"

#include <algorithm>
#include <cmath>
#include <complex>

#include <signalsmith-linear/fft.h>

namespace aether::audioonsets
{

namespace
{
    constexpr double hopSeconds = 0.005;
    constexpr double minimumGap = 0.045;       // hits closer together than this are one hit
    constexpr double noiseMargin = 3.0;        // sounds count from about this many times the noise's power
    constexpr double quietest = 1.0e-6;        // ... or 60 dB below the loudest sound, if there's no noise
    constexpr double leastRise = 0.07;         // the least a hit rises (log10 of power, average of all bands)
    constexpr double leastOfStrong = 0.12;     // ... and at least this much of the strong hits' rise
    constexpr int leadFrames = 8;              // silence put before the start, so a hit on sample 0 counts

    double percentile (std::vector<float> values, double fraction)
    {
        if (values.empty())
            return 0.0;

        const auto k = (size_t) (std::clamp (fraction, 0.0, 1.0) * (double) (values.size() - 1));
        std::nth_element (values.begin(), values.begin() + (std::ptrdiff_t) k, values.end());
        return values[k];
    }

    /** How loud each band of the spectrum is, every 5 ms, on a scale where the band's own
        background noise is about 0 and ten times the power is 1 more. */
    class Loudness
    {
    public:
        Loudness (const std::vector<float>& mono, double sampleRate, int hop)
        {
            auto size = 256;   // the FFT that is about 21 ms long
            while (size * 1.5 < sampleRate * 0.0213)
                size *= 2;

            // Bands a third of an octave wide from 35 Hz to 16 kHz, each at least one bin.
            const auto binHz = sampleRate / size;
            std::vector<int> edges;
            for (auto hz = 35.0; hz < std::min (16000.0, sampleRate * 0.45); hz *= std::cbrt (2.0))
                if (const auto bin = std::max (1, (int) std::lround (hz / binHz)); edges.empty() || bin > edges.back())
                    edges.push_back (bin);

            const auto length = (int) mono.size();
            bands = (int) edges.size() - 1;
            frames = leadFrames + length / hop + 1;
            level.assign ((size_t) frames * (size_t) bands, 0.0f);

            for (int b = 0; b < bands; ++b)
                lowestHz.push_back (edges[(size_t) b] * binHz);

            // Each band's power (a Hann window around each frame's middle).
            std::vector<float> window ((size_t) size), x ((size_t) size);
            double windowPower = 0.0;
            for (int i = 0; i < size; ++i)
            {
                window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (i + 0.5) / size));
                windowPower += juce::square ((double) window[(size_t) i]);
            }

            signalsmith::linear::RealFFT<float> fft ((size_t) size);
            std::vector<std::complex<float>> spectrum ((size_t) size / 2);
            const auto scale = (float) (2.0 / (size * windowPower));
            auto loudest = 0.0f;

            for (int f = 0; f < frames; ++f)
            {
                const auto from = (f - leadFrames) * hop - size / 2;
                if (from + size <= 0)
                    continue;

                for (int i = 0; i < size; ++i)
                {
                    const auto k = from + i;
                    x[(size_t) i] = k >= 0 && k < length ? mono[(size_t) k] * window[(size_t) i] : 0.0f;
                }

                fft.fft (x.data(), spectrum.data());

                for (int b = 0; b < bands; ++b)
                {
                    auto sum = 0.0f;
                    for (int k = edges[(size_t) b]; k < edges[(size_t) b + 1]; ++k)
                        sum += std::norm (spectrum[(size_t) k]);

                    const auto power = sum * scale;
                    at (f, b) = power;
                    loudest = std::max (loudest, power);
                }
            }

            silent = loudest < 1.0e-9f;

            // Each band's noise: how loud it is in its quietest tenth (over 55 ms at a time).
            for (int b = 0; b < bands; ++b)
            {
                constexpr int span = 11;
                std::vector<float> averages;
                double sum = 0.0;

                for (int f = leadFrames; f < frames; ++f)
                {
                    sum += at (f, b);
                    if (f - leadFrames >= span)
                        sum -= at (f - span, b);
                    if (f - leadFrames >= span - 1)
                        averages.push_back ((float) std::max (0.0, sum / span));
                }

                const auto noise = (float) std::max (loudest * quietest + 1.0e-12, 1.6 * percentile (std::move (averages), 0.1));
                zero.push_back ((float) noiseMargin * noise);

                for (int f = 0; f < frames; ++f)
                    at (f, b) = std::log10 (1.0f + at (f, b) / zero.back());
            }
        }

        float& at (int frame, int band)               { return level[(size_t) frame * (size_t) bands + (size_t) band]; }
        float at (int frame, int band) const          { return level[(size_t) frame * (size_t) bands + (size_t) band]; }

        /** The band's power (not relative to its noise). */
        double powerAt (int frame, int band) const    { return zero[(size_t) band] * (std::pow (10.0, (double) at (frame, band)) - 1.0); }

        /** How much louder a band is than the loudest it was 10 to 30 ms before. (Not just 10 ms
            before: notes ringing together wobble up and down, which isn't a hit.) It only counts
            above the noise's own level, so the recording's noise starting isn't a hit either. */
        float riseAt (int frame, int band) const
        {
            auto before = noiseLevel;
            for (int k = 2; k <= 6 && k <= frame; ++k)
                before = std::max (before, at (frame - k, band));

            return std::max (0.0f, at (frame, band) - before);
        }

        int frames = 0, bands = 0;
        std::vector<double> lowestHz;   // where each band starts
        bool silent = false;

    private:
        const float noiseLevel = (float) std::log10 (1.0 + 1.0 / noiseMargin);
        std::vector<float> level, zero;
    };

    /** The part of the spectrum that a hit is placed by. */
    enum class Part { low, middle, high };

    /** The sample where the sound that starts near `centre` begins, in one part of the spectrum. */
    int startOf (const std::vector<float>& mono, double sampleRate, int centre, Part part)
    {
        const auto ms = std::max (1, (int) std::lround (sampleRate * 0.001));
        const auto from = centre - 60 * ms, to = centre + 30 * ms;   // (the filter settles in the first part)
        std::vector<float> sound ((size_t) (to - from), 0.0f);

        for (int i = std::max (0, from); i < std::min ((int) mono.size(), to); ++i)
            sound[(size_t) (i - from)] = mono[(size_t) i];

        juce::IIRFilter filter;
        filter.setCoefficients (part == Part::high     ? juce::IIRCoefficients::makeHighPass (sampleRate, 2000.0)
                                : part == Part::middle ? juce::IIRCoefficients::makeBandPass (sampleRate, 700.0, 0.6)
                                                       : juce::IIRCoefficients::makeLowPass (sampleRate, 250.0));
        filter.processSamples (sound.data(), (int) sound.size());

        std::vector<double> sums (sound.size() + 1, 0.0);
        for (size_t i = 0; i < sound.size(); ++i)
            sums[i + 1] = sums[i] + juce::square ((double) sound[i]);

        const auto energy = [&] (int start, int end)
        {
            const auto last = (int) sound.size();
            return sums[(size_t) std::clamp (end - from, 0, last)] - sums[(size_t) std::clamp (start - from, 0, last)];
        };

        // The first moment that is a fifth as loud as the sound gets, and well above what came before.
        const auto window = part == Part::low ? 3 * ms : ms;
        const auto first = centre - 14 * ms, last = centre + 22 * ms;
        auto loudest = 0.0, background = 0.0;

        for (int i = first; i <= last; i += std::max (1, ms / 2))
            loudest = std::max (loudest, energy (i, i + window));

        for (int k = 14; k < 35; ++k)
            background += energy (centre - (k + 1) * ms, centre - (k + 1) * ms + window) / 21.0;

        const auto enough = std::max (0.2 * loudest, std::min (3.0 * background, 0.7 * loudest));
        auto start = centre;

        for (int i = first; i <= last; i += std::max (1, ms / 4))
            if (energy (i, i + window) >= enough)
            {
                start = i;
                break;
            }

        // The sound starts somewhere inside that window: from its first few percent on.
        const auto inside = energy (start, start + window);
        for (int i = start; i < start + window; ++i)
            if (energy (start, i + 1) >= 0.05 * inside)
                return std::clamp (i, 0, (int) mono.size() - 1);

        return std::clamp (start, 0, (int) mono.size() - 1);
    }
}

std::vector<Hit> detect (const juce::AudioBuffer<float>& audio, double sampleRate)
{
    const auto length = audio.getNumSamples();
    const auto hop = std::max (1, (int) std::lround (sampleRate * hopSeconds));

    if (length < hop * 8 || audio.getNumChannels() == 0 || sampleRate <= 0.0)
        return {};

    // Both channels together.
    std::vector<float> mono ((size_t) length, 0.0f);
    for (int c = 0; c < audio.getNumChannels(); ++c)
        juce::FloatVectorOperations::addWithMultiply (mono.data(), audio.getReadPointer (c), 1.0f / (float) audio.getNumChannels(), length);

    const Loudness loudness (mono, sampleRate, hop);
    const auto frames = loudness.frames, bands = loudness.bands;

    if (loudness.silent)
        return {};

    // How much of a hit there is at each moment: the bands' rises, averaged.
    std::vector<float> rise ((size_t) frames, 0.0f);
    for (int f = 2; f < frames; ++f)
    {
        auto sum = 0.0f;
        for (int b = 0; b < bands; ++b)
            sum += loudness.riseAt (f, b);
        rise[(size_t) f] = sum / (float) bands;
    }

    // Peaks that stand out: the highest within 30 ms, above the typical level around them (half a
    // second either side) and above a floor from the whole recording.
    const auto floor = std::max (leastRise, leastOfStrong * percentile (rise, 0.98));
    const auto apart = (int) std::lround (0.03 / hopSeconds), around = (int) std::lround (0.5 / hopSeconds);
    std::vector<int> peaks;

    for (int f = 2; f < frames; ++f)
    {
        const auto v = rise[(size_t) f];
        if (v < floor)
            continue;

        auto highest = true;
        for (int g = std::max (0, f - apart); g <= std::min (frames - 1, f + apart) && highest; ++g)
            highest = g < f ? rise[(size_t) g] < v : rise[(size_t) g] <= v;
        if (! highest)
            continue;

        std::vector<float> nearby;
        for (int g = std::max (0, f - around); g < std::min (frames, f + around); g += 2)
            nearby.push_back (rise[(size_t) g]);

        if (v >= 1.6 * percentile (std::move (nearby), 0.5) + 0.02)
            peaks.push_back (f);
    }

    std::vector<Hit> hits;

    for (const auto f : peaks)
    {
        // Which part of the spectrum jumped (the highest that clearly did: it's the most exact),
        // and how much of the new sound is low.
        double jump[3] {}, gained = 0.0, gainedLow = 0.0;
        int count[3] {};

        for (int b = 0; b < bands; ++b)
        {
            const auto hz = loudness.lowestHz[(size_t) b];
            const auto part = hz < 250.0 ? 0 : hz < 2000.0 ? 1 : 2;
            jump[part] += std::max ({ loudness.riseAt (f - 1, b), loudness.riseAt (f, b), loudness.riseAt (std::min (frames - 1, f + 1), b) });
            ++count[part];

            const auto gain = std::max (0.0, loudness.powerAt (std::min (frames - 1, f + 3), b) - loudness.powerAt (std::max (0, f - 3), b));
            gained += gain;
            if (hz < 150.0)   // (a snare drum's body is just above this)
                gainedLow += gain;
        }

        for (int p = 0; p < 3; ++p)
            jump[p] /= std::max (1, count[p]);

        const auto most = std::max ({ jump[0], jump[1], jump[2] });
        const auto part = jump[2] >= 0.5 * most ? Part::high : jump[1] >= 0.5 * most ? Part::middle : Part::low;

        const Hit hit { (juce::int64) startOf (mono, sampleRate, (f - leadFrames) * hop, part), rise[(size_t) f],
                        (float) (gained > 0.0 ? gainedLow / gained : 0.0) };

        // Two hits very close together are one: it starts at the first, unless that's only a
        // faint noise before the hit itself.
        if (! hits.empty() && (double) (hit.sample - hits.back().sample) < minimumGap * sampleRate)
        {
            auto& before = hits.back();
            if (before.strength < 0.35f * hit.strength)
                before.sample = hit.sample;
            if (hit.strength > before.strength)
            {
                before.strength = hit.strength;
                before.low = hit.low;
            }
            continue;
        }

        hits.push_back (hit);
    }

    // Strengths from 0 to 1.
    auto strongest = 0.0f;
    for (const auto& h : hits)
        strongest = std::max (strongest, h.strength);

    for (auto& h : hits)
        h.strength /= strongest;

    return hits;
}

std::vector<tempodetect::PlayedNote> asNotes (const std::vector<Hit>& hits, double sampleRate, double startSeconds)
{
    std::vector<tempodetect::PlayedNote> notes;

    for (const auto& h : hits)
    {
        tempodetect::PlayedNote n;
        n.seconds = startSeconds + (double) h.sample / sampleRate;
        // Strong hits as hard notes, and low hits a little like bass notes (for where bars start).
        n.velocity = juce::jlimit (1, 127, (int) std::lround (127.0f * h.strength));
        n.pitch = h.low > 0.45f ? 48 : 64;
        n.length = 0.25;
        notes.push_back (n);
    }

    return notes;
}

} // namespace aether::audioonsets
