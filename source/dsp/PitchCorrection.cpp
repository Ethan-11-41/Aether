// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "PitchCorrection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>

#include "PitchTracker.h"
#include "Presets.h"
#include "model/Scales.h"

namespace aether::dsp::pitchcorrection
{

namespace
{
    /** The Scale menu, after "The song's scale": scales by their ids in model/Scales.h, and at the
        end the notes chosen by hand. (Projects store the position in this list: only add at the end.) */
    constexpr std::array<const char*, 9> scaleIds { "chromatic", "major", "minor", "harmonicMinor", "dorian", "mixolydian",
                                                    "pentatonicMajor", "pentatonicMinor", "blues" };

    constexpr std::uint16_t allNotes = 0x0fff;

    constexpr bool isSame (const char* a, const char* b)
    {
        for (; *a != 0 && *a == *b; ++a, ++b) {}
        return *a == *b;
    }

    /** Their notes, counted from the key note (looked up while compiling: the audio thread can't). */
    constexpr auto scaleNotes = []
    {
        std::array<std::uint16_t, scaleIds.size()> notes {};

        for (size_t i = 0; i < scaleIds.size(); ++i)
            for (const auto& scale : scales::allScales)
                if (isSame (scale.id, scaleIds[i]))
                    notes[i] = scale.notes;

        return notes;
    }();

    static_assert (std::all_of (scaleNotes.begin(), scaleNotes.end(), [] (auto notes) { return notes != 0; }));
    static_assert (ownNotesChoice == (int) scaleIds.size() + 1);

    /** The scale's notes counted from C, for a scale counted from its key note. */
    std::uint16_t fromC (std::uint16_t notes, int key) noexcept AETHER_NONBLOCKING
    {
        const auto shift = ((key % 12) + 12) % 12;
        return (std::uint16_t) (((notes << shift) | (notes >> (12 - shift))) & allNotes);
    }

    double midiNote (double hz) noexcept AETHER_NONBLOCKING   { return 69.0 + 12.0 * std::log2 (hz / 440.0); }

    float dryGainForMix (float mix) noexcept   { return std::min (1.0f, 2.0f * (1.0f - mix)); }
    float wetGainForMix (float mix) noexcept   { return std::min (1.0f, 2.0f * mix); }
}

const char* scaleIdOf (int choice) noexcept
{
    return choice > 0 && choice < ownNotesChoice ? scaleIds[(size_t) (choice - 1)] : nullptr;
}

std::vector<EffectParameter> parameters()
{
    juce::StringArray keys { "The song's key" }, scaleNames { "The song's scale" };

    for (const auto* name : { "C", "C#/Db", "D", "D#/Eb", "E", "F", "F#/Gb", "G", "G#/Ab", "A", "A#/Bb", "B" })
        keys.add (name);

    for (const auto* id : scaleIds)
        scaleNames.add (scales::find (id).name);

    scaleNames.add ("My own notes");

    std::vector<EffectParameter> list {
        { "key",       "Key",       0.0f, (float) keys.size() - 1.0f, 0.0f, {}, keys, false, false, false, true },
        { "scale",     "Scale",     0.0f, (float) scaleNames.size() - 1.0f, 0.0f, {}, scaleNames, false, false, false, true },
        { "notes",     "Notes",     0.0f, (float) allNotes, (float) allNotes, {}, {}, false, true, true, true },
        { "speed",     "Speed",     0.0f, 100.0f, 60.0f, "%", {}, false },
        { "humanize",  "Humanize",  0.0f, 100.0f, 30.0f, "%", {}, false },
        { "amount",    "Amount",    0.0f, 100.0f, 100.0f, "%", {}, false },
        { "transpose", "Transpose", -12.0f, 12.0f, 0.0f, "st", {}, false, true },
        { "character", "Character", -100.0f, 100.0f, 0.0f, "%", {}, false },
        { "tuning",    "Tuning",    -50.0f, 50.0f, 0.0f, "cents", {}, false, false, false, true },
        { "mix",       "Mix",       0.0f, 100.0f, 100.0f, "%", {}, false },
    };
    jassert ((int) list.size() == numParameters);
    return list;
}

std::vector<EffectPreset> presets()
{
    const auto p = parameters();
    return {
        makePreset (p, "Natural (start here)", "Correct", {}),
        makePreset (p, "Light touch", "Correct", { { "speed", 40.0f }, { "humanize", 60.0f }, { "amount", 70.0f } }),
        makePreset (p, "Tight pop vocal", "Correct", { { "speed", 82.0f }, { "humanize", 15.0f } }),
        makePreset (p, "Robotic (the auto-tune sound)", "Correct", { { "speed", 100.0f }, { "humanize", 0.0f } }),

        makePreset (p, "A third above", "Add a harmony", { { "speed", 75.0f }, { "transpose", 4.0f }, { "mix", 35.0f } }),
        makePreset (p, "A sixth below", "Add a harmony", { { "speed", 75.0f }, { "transpose", -8.0f }, { "mix", 35.0f } }),
        makePreset (p, "A fifth above", "Add a harmony", { { "speed", 75.0f }, { "transpose", 7.0f }, { "mix", 30.0f } }),
        makePreset (p, "An octave below", "Add a harmony", { { "speed", 75.0f }, { "transpose", -12.0f }, { "mix", 35.0f } }),
        makePreset (p, "An octave above", "Add a harmony", { { "speed", 75.0f }, { "transpose", 12.0f }, { "mix", 25.0f } }),

        makePreset (p, "Deeper voice", "Change the voice", { { "character", -45.0f } }),
        makePreset (p, "Lighter voice", "Change the voice", { { "character", 40.0f } }),
        makePreset (p, "Giant", "Change the voice", { { "speed", 75.0f }, { "transpose", -12.0f }, { "character", -70.0f } }),
        makePreset (p, "Chipmunk", "Change the voice", { { "speed", 85.0f }, { "transpose", 12.0f }, { "character", 85.0f } }),
    };
}

std::uint16_t allowedNotes (const EffectParameterValues& v, int songKey, std::uint16_t songScale) noexcept AETHER_NONBLOCKING
{
    const auto choice = (int) std::lround (v[scale]);
    std::uint16_t allowed;

    if (choice >= ownNotesChoice)
    {
        allowed = (std::uint16_t) ((int) std::lround (v[notes]) & allNotes);
    }
    else
    {
        const auto keyChoice = (int) std::lround (v[key]);
        const auto from = choice <= 0 ? songScale : scaleNotes[(size_t) (choice - 1)];
        allowed = fromC (from, keyChoice <= 0 ? songKey : keyChoice - 1);
    }

    return allowed != 0 ? allowed : allNotes;
}

int nearestNote (std::uint16_t allowed, double pitch) noexcept AETHER_NONBLOCKING
{
    const auto middle = (int) std::floor (pitch);
    int best = middle;
    double least = 1.0e9;

    for (int note = middle - 11; note <= middle + 12; ++note)
    {
        const auto distance = std::abs (pitch - note);

        if (((allowed >> (((note % 12) + 12) % 12)) & 1) != 0 && distance < least - 1.0e-9)
        {
            least = distance;
            best = note;
        }
    }

    return best;
}

double speedMs (float speed) noexcept AETHER_NONBLOCKING
{
    const auto slowness = 1.0 - std::clamp ((double) speed / 100.0, 0.0, 1.0);
    return 400.0 * slowness * slowness;
}

namespace
{
    /** Reads a sound between its samples: a windowed sinc, 24 samples long, from a table. */
    class FractionalReader
    {
    public:
        static constexpr int length = 24, phases = 512;
        using Weights = std::array<float, length>;

        FractionalReader()
        {
            for (int p = 0; p <= phases; ++p)
            {
                auto& row = table[(size_t) p];
                const auto along = (double) p / phases;
                double sum = 0.0;

                for (int k = 0; k < length; ++k)
                {
                    const auto t = along - (k - length / 2 + 1);
                    const auto x = juce::MathConstants<double>::pi * t;
                    const auto sinc = std::abs (t) < 1.0e-9 ? 1.0 : (p == 0 || p == phases) ? 0.0 : std::sin (x) / x;
                    const auto edge = std::clamp (t / (length / 2), -1.0, 1.0);
                    const auto window = bessel (8.0 * std::sqrt (1.0 - edge * edge)) / bessel (8.0);
                    row[(size_t) k] = (float) (sinc * window);
                    sum += sinc * window;
                }

                for (auto& w : row)
                    w = (float) (w / sum);
            }
        }

        /** What each of the samples from `floor (position) - length / 2 + 1` on counts for. */
        void weightsFor (double along, Weights& weights) const noexcept AETHER_NONBLOCKING
        {
            const auto place = along * phases;
            const auto index = std::min ((int) place, phases - 1);
            const auto rest = (float) (place - index);
            const auto& a = table[(size_t) index];
            const auto& b = table[(size_t) index + 1];

            for (size_t k = 0; k < (size_t) length; ++k)
                weights[k] = a[k] + rest * (b[k] - a[k]);
        }

    private:
        static double bessel (double x)
        {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 40; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        }

        std::array<Weights, phases + 1> table {};
    };

    const FractionalReader& fractionalReader()
    {
        static const FractionalReader reader;
        return reader;
    }

    /** The last moments of a sound. Every sample is kept twice, so any stretch lies in one piece. */
    class History
    {
    public:
        void prepare (int atLeast)
        {
            size = juce::nextPowerOfTwo (atLeast);
            data.assign ((size_t) size * 2, 0.0f);
        }

        void write (std::int64_t sample, float x) noexcept AETHER_NONBLOCKING
        {
            const auto position = (size_t) (sample & (size - 1));
            data[position] = data[position + (size_t) size] = x;
        }

        /** The samples from `sample` on. */
        const float* from (std::int64_t sample) const noexcept AETHER_NONBLOCKING   { return data.data() + (size_t) (sample & (size - 1)); }

    private:
        std::vector<float> data;
        int size = 0;
    };

    /** The voice is taken apart at its own periods and put together again with the periods closer
        together (higher) or further apart (lower), while each of them, which carries the vowel and
        the singer's character, stays as it was sung ("pitch-synchronous overlap-add").

        A Mark says: at output time `out` you hear the input around `in`. Between two marks the one
        fades into the other. All times are counted in input samples; output sample t comes out
        when input sample t + latency has gone in. Without a pitch, in == out: the sound passes
        through as it is. */
    class PitchCorrector final : public Effect
    {
    public:
        void prepare (double newRate, int) override
        {
            rate = newRate > 0.0 ? newRate : 48000.0;
            tracker.prepare (rate);
            latency = std::max ((int) std::ceil (lookAheadSeconds * rate), tracker.getDelay() + 1);
            longestPeriod = (int) std::ceil (rate / PitchTracker::lowestHz * 1.15);
            const auto needed = latency + longestPeriod * 4 + pieceSize + FractionalReader::length * 2;

            for (auto* h : { &left, &right, &middle })
                h->prepare (needed);

            stride = std::max (1, (int) (rate / 48000.0 + 0.1));
            reader = &fractionalReader();
            pushed = 0;
            now = next = { -(double) latency, -(double) latency, 0.0, 1.0, 1.0f, false };
            meant = sounding = {};
            shift = harmony = 0.0;
            heldFor = silentFor = retunedAt = 0.0;
            wetNow = -1.0f;
            nextMoment = -(double) latency;
            momentCount.store (0, std::memory_order_relaxed);
        }

        int getLatencySamples() const noexcept override   { return latency; }

        std::int64_t getPitchMoments (std::int64_t position, std::vector<PitchMoment>& list) const override
        {
            const auto newest = momentCount.load (std::memory_order_acquire);

            // (Some of the oldest may be overwritten while they're read, so they aren't given out.)
            for (auto i = std::clamp (position, std::max<std::int64_t> (0, newest - numMoments * 3 / 4), newest); i < newest; ++i)
                list.push_back (std::bit_cast<PitchMoment> (moments[(size_t) (i % numMoments)].load (std::memory_order_relaxed)));

            return newest;
        }

        void process (float* l, float* r, int numSamples, const EffectParameterValues& v,
                      const EffectContext& context) noexcept AETHER_NONBLOCKING override
        {
            allowed = allowedNotes (v, context.songKey, context.songScale);
            settings.retuneSeconds = speedMs (v[speed]) * 0.001;
            settings.humanize = v[humanize] / 100.0;
            settings.amount = v[amount] / 100.0;
            settings.transpose = (int) std::lround (v[transpose]);
            settings.character = std::pow (1.5, (double) v[character] / 100.0);
            settings.tuning = v[tuning] / 100.0;

            for (int done = 0; done < numSamples; done += pieceSize)
                processPiece (l + done, r + done, std::min (pieceSize, numSamples - done), std::clamp (v[mix] / 100.0f, 0.0f, 1.0f));
        }

    private:
        static constexpr int pieceSize = 256;

        struct Mark
        {
            double out = 0.0, in = 0.0;
            double period = 0.0;         // the voice's period there (0: no pitch)
            double pace = 1.0;           // how fast the sound around `in` is read (the character)
            float level = 1.0f;
            bool pitched = false;
        };

        struct Settings
        {
            double retuneSeconds = 0.0, humanize = 0.0, amount = 1.0, character = 1.0, tuning = 0.0;
            int transpose = 0;
        };

        void processPiece (float* l, float* r, int count, float mixAmount) noexcept AETHER_NONBLOCKING
        {
            std::array<float, pieceSize> mono;

            for (int i = 0; i < count; ++i)
            {
                left.write (pushed + i, l[i]);
                right.write (pushed + i, r[i]);
                mono[(size_t) i] = 0.55f * l[i] + 0.45f * r[i];   // (not quite even: something is left if they're opposite)
                middle.write (pushed + i, mono[(size_t) i]);
            }

            tracker.push (mono.data(), count);
            const auto first = pushed - latency;    // the output's time
            pushed += count;

            const auto dryTarget = dryGainForMix (mixAmount), wetTarget = wetGainForMix (mixAmount);
            if (wetNow < 0.0f) { wetNow = wetTarget; dryNow = dryTarget; }
            const auto smoothing = (float) (1.0 - std::exp (-1.0 / (0.01 * rate)));

            for (int i = 0; i < count;)
            {
                const auto t = first + i;

                while ((double) t >= next.out)
                    advance (t);

                const auto until = std::min (count, i + (int) (std::ceil (next.out) - (double) t));
                blend (t, l + i, r + i, until - i);

                const auto* dryLeft = left.from (t);
                const auto* dryRight = right.from (t);

                for (int k = 0; i < until; ++i, ++k)
                {
                    wetNow += (wetTarget - wetNow) * smoothing;
                    dryNow += (dryTarget - dryNow) * smoothing;
                    if (std::abs (dryNow) < 1.0e-6f) dryNow = 0.0f;
                    if (std::abs (wetNow - 1.0f) < 1.0e-6f) wetNow = 1.0f;
                    l[i] = l[i] * wetNow + dryLeft[k] * dryNow;
                    r[i] = r[i] * wetNow + dryRight[k] * dryNow;
                }
            }
        }

        //==============================================================================
        /** Fills `count` samples from time t on, all between `now` and `next`. */
        void blend (std::int64_t t, float* l, float* r, int count) noexcept AETHER_NONBLOCKING
        {
            const auto straight = now.pace == 1.0 && next.pace == 1.0 && now.level == 1.0f && next.level == 1.0f;

            // The same stretch on both sides of the fade (a sound without pitch): just that.
            if (straight && std::abs ((now.in - now.out) - (next.in - next.out)) < 1.0e-7)
            {
                readStraight (now, t, l, r, count, {}, false);
                return;
            }

            const auto distance = next.out - now.out;
            const auto reachNow = now.pitched ? std::min (distance, now.period / now.pace) : distance;
            const auto reachNext = next.pitched ? std::min (distance, next.period / next.pace) : distance;

            // Two unpitched stretches that differ (their character is changed) are like two noises:
            // they keep their level if their powers add up, not their waves.
            const auto noises = ! now.pitched && ! next.pitched;

            std::fill (l, l + count, 0.0f);
            std::fill (r, r + count, 0.0f);

            for (int done = 0; done < count; done += pieceSize)
            {
                const auto n = std::min (pieceSize, count - done);
                const auto from = (double) (t + done);
                std::array<float, pieceSize> fadeOut, fadeIn;

                for (int i = 0; i < n; ++i)
                {
                    const auto after = from + i - now.out, before = next.out - from - i;
                    fadeOut[(size_t) i] = after < reachNow ? fade (after / reachNow) : 0.0f;
                    fadeIn[(size_t) i] = before < reachNext ? fade (before / reachNext) : 0.0f;

                    if (noises)
                    {
                        fadeOut[(size_t) i] = std::sqrt (fadeOut[(size_t) i]);
                        fadeIn[(size_t) i] = std::sqrt (fadeIn[(size_t) i]);
                    }

                    fadeOut[(size_t) i] *= now.level;
                    fadeIn[(size_t) i] *= next.level;
                }

                for (const auto* side : { &now, &next })
                {
                    const auto& gains = side == &now ? fadeOut : fadeIn;

                    if (side->pace == 1.0)
                        readStraight (*side, t + done, l + done, r + done, n, gains.data(), true);
                    else
                        readAtPace (*side, t + done, l + done, r + done, n, gains.data());
                }
            }
        }

        static float fade (double x) noexcept AETHER_NONBLOCKING
        {
            return (float) (0.5 + 0.5 * std::cos (juce::MathConstants<double>::pi * std::clamp (x, 0.0, 1.0)));
        }

        /** The input around a mark at its own speed: a delay, the same for every sample. */
        void readStraight (const Mark& mark, std::int64_t t, float* l, float* r, int count, const float* gains, bool add) const noexcept AETHER_NONBLOCKING
        {
            const auto offset = mark.in - mark.out;
            const auto whole = std::floor (offset);
            const auto along = offset - whole;
            const auto first = t + (std::int64_t) whole;

            if (along < 1.0e-7)
            {
                const auto* a = left.from (first);
                const auto* b = right.from (first);

                for (int i = 0; i < count; ++i)
                {
                    const auto gain = gains != nullptr ? gains[i] : 1.0f;
                    l[i] = (add ? l[i] : 0.0f) + a[i] * gain;
                    r[i] = (add ? r[i] : 0.0f) + b[i] * gain;
                }
                return;
            }

            FractionalReader::Weights weights;
            reader->weightsFor (along, weights);
            const auto* a = left.from (first - FractionalReader::length / 2 + 1);
            const auto* b = right.from (first - FractionalReader::length / 2 + 1);

            for (int i = 0; i < count; ++i, ++a, ++b)
            {
                auto x = 0.0f, y = 0.0f;
                for (int k = 0; k < FractionalReader::length; ++k)
                {
                    x += a[k] * weights[(size_t) k];
                    y += b[k] * weights[(size_t) k];
                }

                const auto gain = gains != nullptr ? gains[i] : 1.0f;
                l[i] = (add ? l[i] : 0.0f) + x * gain;
                r[i] = (add ? r[i] : 0.0f) + y * gain;
            }
        }

        /** The input around a mark, read faster or slower (a smaller or bigger mouth). */
        void readAtPace (const Mark& mark, std::int64_t t, float* l, float* r, int count, const float* gains) const noexcept AETHER_NONBLOCKING
        {
            FractionalReader::Weights weights;

            for (int i = 0; i < count; ++i)
            {
                if (gains[i] <= 0.0f)
                    continue;

                const auto position = mark.in + ((double) (t + i) - mark.out) * mark.pace;
                const auto whole = std::floor (position);
                reader->weightsFor (position - whole, weights);
                const auto first = (std::int64_t) whole - FractionalReader::length / 2 + 1;
                const auto* a = left.from (first);
                const auto* b = right.from (first);
                auto x = 0.0f, y = 0.0f;

                for (int k = 0; k < FractionalReader::length; ++k)
                {
                    x += a[k] * weights[(size_t) k];
                    y += b[k] * weights[(size_t) k];
                }

                l[i] += x * gains[i];
                r[i] += y * gains[i];
            }
        }

        //==============================================================================
        /** Output time t has reached the next mark: decides where the one after it is, from the
            input up to t + latency. */
        void advance (std::int64_t t) noexcept AETHER_NONBLOCKING
        {
            now = next;
            const auto available = t + latency + 1;
            const auto reading = tracker.at (now.out + (now.pitched ? now.period : 0.0), available);

            if (! reading.isPitched())
            {
                // On to the unchanged sound, over one period of what was sung last.
                const auto step = now.pitched ? now.period : rate * 0.004;
                remember (now.out + step, {});
                next = { now.out + step, now.out + step, 0.0, settings.character, 1.0f, false };
                silentFor += step;
                return;
            }

            const auto period = (double) reading.period;

            if (! now.pitched)
            {
                // A note begins: the first mark is where the voice's pulse is strongest.
                auto at = now.out + period * 0.9;
                at += std::clamp (pulseOffset (at, period, available), -0.5 * period, 0.5 * period);
                next = { at, at, period, settings.character, 1.0f, true };
                shift *= std::exp (-silentFor / (0.2 * rate));
                meant = sounding = {};
                silentFor = 0.0;
                retunedAt = now.out;
                return;
            }

            // The voice goes on: how long is its period right here?
            auto step = measurePeriod (now.in, period, available);
            const auto pitch = midiNote (rate / step) - settings.tuning;
            const auto change = retune (pitch, (now.out - retunedAt) / rate);
            const auto ratio = std::pow (2.0, change / 12.0);
            const auto out = now.out + step / ratio;
            retunedAt = now.out;
            remember (out, { (float) pitch, (float) (pitch + change) });

            // The piece of the voice to put there: the one nearest in time. Going higher, some are
            // used twice; going lower, some are left out.
            auto in = now.in;

            for (int i = 0; i < 6 && std::abs (in + step - out) <= std::abs (in - out); ++i)
            {
                in += step;

                if (in + step * 0.5 < out)
                    step = measurePeriod (in, step, available);
            }

            // Keep the marks on the pulses, moving there slowly. (Input and output together, so that
            // what is heard doesn't move.)
            const auto off = std::clamp (0.25 * pulseOffset (in, step, available), -0.04 * step, 0.04 * step);

            // (Where the periods, as they're heard, don't fill the time any more, it would be quieter.)
            const auto level = (float) std::sqrt (std::max (1.0, 0.99 * settings.character / ratio));
            next = { std::max (out + off, now.out + 1.0), in + off, step, settings.character, level, true };
        }

        /** The voice's period around a moment, exactly: how far to move the sound for it to fit
            itself best, near `guess`. */
        double measurePeriod (double moment, double guess, std::int64_t available) const noexcept AETHER_NONBLOCKING
        {
            const auto margin = std::max (3 * stride, (int) std::ceil (guess * 0.12));
            const auto middleLag = (int) std::lround (guess);
            const auto shortest = std::max (2, middleLag - margin), longest = std::min (middleLag + margin, longestPeriod * 5 / 4);
            const auto window = std::max (middleLag, (int) (rate * 0.003));

            // Around the moment, but not beyond what has been heard.
            const auto start = std::min ((std::int64_t) std::llround (moment) - window / 2, available - longest - 1 - window);
            const auto* a = middle.from (start);

            auto energyA = 1.0e-12f;
            for (int i = 0; i < window; i += stride)
                energyA += a[i] * a[i];

            const auto fitAt = [&] (int lag)
            {
                const auto* b = a + lag;
                auto sum = 0.0f, energyB = 1.0e-12f;

                if (stride == 1)
                {
                    for (int i = 0; i < window; ++i)
                    {
                        sum += a[i] * b[i];
                        energyB += b[i] * b[i];
                    }
                }
                else
                {
                    // (Every second sample or so is plenty at 96 or 192 kHz.)
                    for (int i = 0; i < window; i += stride)
                    {
                        sum += a[i] * b[i];
                        energyB += b[i] * b[i];
                    }
                }

                return (double) sum / std::sqrt ((double) energyA * energyB);
            };

            auto best = -1.0e9;
            int bestLag = 0;

            const auto search = [&] (int from, int to, int step)
            {
                for (int lag = from; lag <= to; lag += step)
                {
                    const auto fit = fitAt (lag);
                    if (fit > best)
                    {
                        best = fit;
                        bestLag = lag;
                    }
                }
            };

            search (shortest, longest, stride);

            if (stride > 1)
            {
                const auto around = bestLag;
                search (std::max (shortest, around - stride + 1), std::min (longest, around + stride - 1), 1);
            }

            if (bestLag <= shortest || bestLag >= longest || best < 0.3)
                return guess;

            const auto before = fitAt (bestLag - 1), after = fitAt (bestLag + 1);
            const auto bend = before - 2.0 * best + after;
            return bestLag + (bend < -1.0e-12 ? std::clamp (0.5 * (before - after) / bend, -0.5, 0.5) : 0.0);
        }

        /** How far after (or before) a moment the voice's energy is centred, within a period: just
            after the vocal folds snap shut. 0 if it's spread evenly. */
        double pulseOffset (double moment, double period, std::int64_t available) const noexcept AETHER_NONBLOCKING
        {
            const auto length = (int) std::lround (period);
            const auto start = std::min ((std::int64_t) std::llround (moment) - length / 2, available - length);
            const auto* x = middle.from (start);
            const auto turn = juce::MathConstants<double>::twoPi / period;
            const auto turnCos = std::cos (turn), turnSin = std::sin (turn);
            const auto angle = ((double) start - moment) * turn;
            auto c = std::cos (angle), s = std::sin (angle);
            double sumCos = 0.0, sumSin = 0.0, energy = 1.0e-12;

            for (int i = 0; i < length; ++i)
            {
                const auto e = (double) x[i] * x[i];
                sumCos += e * c;
                sumSin += e * s;
                energy += e;
                const auto nextCos = c * turnCos - s * turnSin;
                s = s * turnCos + c * turnSin;
                c = nextCos;
            }

            if (sumCos * sumCos + sumSin * sumSin < energy * energy * 0.01)
                return 0.0;

            return std::atan2 (sumSin, sumCos) / turn;
        }

        /** Which note the voice is on: the nearest one, but it isn't changed for a moment's wavering
            across the middle between two. The more patient, the longer it waits to see whether it's
            a new note or a wide vibrato (0 to 1). True if it's a new one. */
        struct NoteChoice
        {
            int note = -1;
            double beyondFor = 0.0;      // how long another one has been nearer (seconds)

            bool follow (double pitch, int nearest, std::uint16_t notes, double seconds, double patience) noexcept AETHER_NONBLOCKING
            {
                const auto stillAllowed = note >= 0 && ((notes >> (note % 12)) & 1) != 0;
                beyondFor = nearest == note ? 0.0 : beyondFor + seconds;

                if (stillAllowed
                    && (nearest == note
                        || (std::abs (pitch - note) <= std::max (0.5 * std::abs (nearest - note) + 0.15, 0.65 + 0.65 * patience)
                            && beyondFor <= 0.08 + 0.03 * patience)))
                    return false;

                note = nearest;
                beyondFor = 0.0;
                return true;
            }
        };

        /** How many semitones to move the voice by, which is at `pitch` (a MIDI note) now, `seconds`
            after the last time. */
        double retune (double pitch, double seconds) noexcept AETHER_NONBLOCKING
        {
            const auto nearest = nearestNote (allowed, pitch);
            const auto patience = std::clamp (settings.retuneSeconds / 0.06, 0.0, 1.0);
            const auto begins = meant.note < 0;

            if (meant.follow (pitch, nearest, allowed, seconds, patience))
                heldFor = 0.0;

            heldFor += seconds;

            // The way there: quick or slow, and with Humanize slower the longer the note is held.
            const auto held = std::clamp ((heldFor - 0.12) / 0.25, 0.0, 1.0);
            const auto time = settings.retuneSeconds + settings.humanize * 0.35 * held * held;
            auto wanted = settings.amount * (meant.note - pitch);

            if (nearest != meant.note)
                wanted += (shift - wanted) * patience;     // (while waiting, the voice moves as it's sung)

            shift += (wanted - shift) * (time > 1.0e-4 ? 1.0 - std::exp (-seconds / time) : 1.0);

            // Transposing stays in the scale: a third above, say, is sometimes 4 semitones and
            // sometimes 3. It changes as soon as the voice is on another note, however gentle the rest.
            auto transposed = 0.0;

            if (settings.transpose != 0)
            {
                sounding.follow (pitch, nearest, allowed, seconds, 0.0);
                transposed = nearestNote (allowed, sounding.note + settings.transpose) - sounding.note;
            }

            const auto glide = std::min (0.012, settings.retuneSeconds);
            harmony += (transposed - harmony) * (begins || glide < 1.0e-4 ? 1.0 : 1.0 - std::exp (-seconds / glide));

            return std::clamp (shift + harmony, -24.0, 24.0);
        }

        /** Notes for the window what was sung up to output time `until`. */
        void remember (double until, PitchMoment moment) noexcept AETHER_NONBLOCKING
        {
            const auto packed = std::bit_cast<std::uint64_t> (moment);
            auto count = momentCount.load (std::memory_order_relaxed);

            for (; nextMoment < until; nextMoment += rate / pitchMomentsPerSecond)
                moments[(size_t) (count++ % numMoments)].store (packed, std::memory_order_relaxed);

            momentCount.store (count, std::memory_order_release);
        }

        double rate = 48000.0;
        int latency = 864, longestPeriod = 850, stride = 1;
        PitchTracker tracker;
        const FractionalReader* reader = nullptr;
        History left, right, middle;
        std::int64_t pushed = 0;             // input samples so far
        Mark now, next;

        Settings settings;
        std::uint16_t allowed = allNotes;
        NoteChoice meant, sounding;          // the note the voice means, for the correction and for transposing
        double shift = 0.0;                  // semitones it's being corrected by
        double harmony = 0.0;                // and transposed by (in the scale)
        double heldFor = 0.0, silentFor = 0.0;
        double retunedAt = 0.0;              // the output time of the last change
        float wetNow = -1.0f, dryNow = 0.0f;

        // For the window: the last ten seconds.
        static constexpr std::int64_t numMoments = 1024;
        std::array<std::atomic<std::uint64_t>, (size_t) numMoments> moments {};
        std::atomic<std::int64_t> momentCount { 0 };
        double nextMoment = 0.0;
    };
}

std::unique_ptr<Effect> create()   { return std::make_unique<PitchCorrector>(); }

} // namespace aether::dsp::pitchcorrection
