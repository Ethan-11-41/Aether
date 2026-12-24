// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "PitchTracker.h"

#include <algorithm>
#include <cmath>

namespace aether::dsp
{

namespace
{
    constexpr double aheadSeconds = 0.012;       // how much of the sound after a moment its reading needs
    constexpr float leastClarity = 0.3f;          // below this it isn't even considered
    constexpr float pitchedClarity = 0.72f;       // about where "no clear pitch" becomes the better answer
    constexpr float octaveCost = 0.045f;          // per octave lower: of two that fit equally, the higher
    constexpr float glideCost = 3.0f;             // per octave from one moment to the next...
    constexpr float leapCost = 0.2f;              // ...but at most this
    constexpr float onOffCost = 0.12f;            // starting or ending a note

    /** How far to either side of a value between() looks. */
    constexpr int reach = 4;

    /** A value between those at `index` and `index + 1` (windowed sinc): the comparison's peaks are
        sharp for high notes, and hardly ever exactly on a sample. */
    float between (const std::vector<float>& values, int index, float along) noexcept AETHER_NONBLOCKING
    {
        if (along < 1.0e-4f)
            return values[(size_t) index];

        constexpr auto pi = juce::MathConstants<float>::pi;
        const auto wave = std::sin (pi * along) / pi;
        auto sum = 0.0f;

        for (int k = 1 - reach; k <= reach; ++k)
        {
            const auto t = along - (float) k;                                 // sin (pi t) is sin (pi along), with alternating sign
            const auto window = 0.5f + 0.5f * std::cos (pi * t / (float) reach);
            sum += values[(size_t) (index + k)] * ((k & 1) != 0 ? -wave : wave) / t * window;
        }

        return sum;
    }

    float valueAt (const std::vector<float>& values, float position) noexcept AETHER_NONBLOCKING
    {
        const auto index = (int) position;
        return between (values, index, position - (float) index);
    }
}

void PitchTracker::prepare (double sampleRate)
{
    rate = sampleRate > 0.0 ? sampleRate : 48000.0;
    factor = std::max (1, (int) std::lround (rate / 12000.0));
    const auto slowRate = rate / factor;

    // Rumble and pops below any voice.
    rumbleFilter = BiquadCoefficients::highPass (55.0, 0.7071, rate);

    // A windowed-sinc low-pass at 30 % of the slow rate: nothing folds back into the voice.
    const auto length = 8 * factor + 1;
    lowPass.assign ((size_t) length, 0.0f);
    double sum = 0.0;

    for (int i = 0; i < length; ++i)
    {
        const auto t = (double) (i - length / 2);
        const auto x = juce::MathConstants<double>::twoPi * 0.3 * t / factor;
        const auto sinc = std::abs (t) < 1.0e-9 ? 1.0 : std::sin (x) / x;
        const auto window = 0.5 + 0.5 * std::cos (juce::MathConstants<double>::twoPi * t / (length + 1));
        lowPass[(size_t) i] = (float) (sinc * window);
        sum += sinc * window;
    }

    for (auto& c : lowPass)
        c = (float) (c / sum);

    recent.assign ((size_t) length * 2, 0.0f);

    minLag = std::max (reach + 2, (int) std::floor (slowRate / highestHz));
    maxLag = (int) std::ceil (slowRate / lowestHz);
    shortestWindow = (int) std::lround (slowRate * 0.006);
    span = (maxLag + reach) * 2;
    ahead = std::min (span / 2, (int) std::lround (slowRate * aheadSeconds));

    clarities.assign ((size_t) (maxLag + reach + 2), 0.0f);
    stretch.assign ((size_t) span + 8, 0.0f);
    energyBefore.assign (stretch.size() + 1, 0.0);

    // From a moment to the end of what its reading looks at, then the look-ahead of the path.
    delay = (ahead + lookAhead * hop) * factor + length / 2 + 1;
    reset();
}

void PitchTracker::reset() noexcept AETHER_NONBLOCKING
{
    rumbleState.reset();
    std::fill (recent.begin(), recent.end(), 0.0f);
    recentPosition = 0;
    untilNext = factor;
    slow.fill (0.0f);
    slowCount = 0;
    loudest = 0.0;
    moments = {};
    momentCount = 0;
    readings = {};
}

void PitchTracker::push (const float* samples, int numSamples) noexcept AETHER_NONBLOCKING
{
    const auto length = (int) lowPass.size();

    for (int i = 0; i < numSamples; ++i)
    {
        const auto x = rumbleState.process (rumbleFilter, samples[i]);
        recent[(size_t) recentPosition] = recent[(size_t) (recentPosition + length)] = x;
        recentPosition = recentPosition + 1 == length ? 0 : recentPosition + 1;

        if (--untilNext > 0)
            continue;

        untilNext = factor;
        const auto* oldest = recent.data() + recentPosition;
        auto y = 0.0f;

        for (int k = 0; k < length; ++k)
            y += oldest[k] * lowPass[(size_t) k];

        addSlowSample (y);
    }
}

void PitchTracker::addSlowSample (float x) noexcept AETHER_NONBLOCKING
{
    const auto position = (size_t) (slowCount % slowSize);
    slow[position] = slow[position + slowSize] = x;
    ++slowCount;

    if (slowCount % hop == 0)
        listen();
}

std::int64_t PitchTracker::centreOf (std::int64_t moment) const noexcept AETHER_NONBLOCKING
{
    // Moment 0 is worked out when `hop` slow samples are there, and lies `ahead` before the last.
    const auto slowIndex = (moment + 1) * hop - 1 - ahead;
    return slowIndex * factor + factor - 1 - (std::int64_t) lowPass.size() / 2;
}

void PitchTracker::listen() noexcept AETHER_NONBLOCKING
{
    // The stretch around the moment, and the energy up to each of its samples.
    const auto length = span + 1;
    const auto newest = slowCount - 1;
    const auto* from = slow.data() + (size_t) ((newest + 1 - length + (std::int64_t) slowSize * 4) % slowSize);
    energyBefore[0] = 0.0;

    for (int i = 0; i < length; ++i)
    {
        stretch[(size_t) i] = from[i];
        energyBefore[(size_t) i + 1] = energyBefore[(size_t) i] + (double) from[i] * from[i];
    }

    const auto energy = energyBefore[(size_t) length] / length;
    loudest = std::max (energy, loudest * 0.9997);   // (forgets over about 10 seconds)
    const auto quiet = energy < 1.0e-8 || energy < loudest * 1.0e-4;

    // How well the sound fits itself, `lag` later, around the moment: from one stretch of the
    // sound as long as the lag (at least 6 ms) to the next. (For low notes, whose stretches are
    // long, it's a little before the moment, so as not to need more of what comes after it.)
    const auto centre = span - ahead;

    for (int lag = minLag - reach; lag <= maxLag + reach + 1; ++lag)
    {
        const auto window = std::max (shortestWindow, std::min (lag, maxLag));
        const auto start = std::min (centre - (window + lag) / 2, span - window - lag);
        const auto* a = stretch.data() + start;
        const auto* b = a + lag;
        auto sum = 0.0f;

        for (int i = 0; i < window; ++i)
            sum += a[i] * b[i];

        const auto energyA = energyBefore[(size_t) (start + window)] - energyBefore[(size_t) start];
        const auto energyB = energyBefore[(size_t) (start + lag + window)] - energyBefore[(size_t) (start + lag)];
        clarities[(size_t) lag] = (float) (sum / std::sqrt (energyA * energyB + 1.0e-12));
    }

    // The peaks are the possible answers; the best few are kept, next to "no clear pitch".
    auto& moment = moments[(size_t) (momentCount % (std::int64_t) moments.size())];
    moment.count = 1;
    moment.candidates[0] = {};
    moment.candidates[0].cost = 1.0f - pitchedClarity;

    for (int lag = minLag; lag <= maxLag && ! quiet; ++lag)
    {
        const auto before = clarities[(size_t) lag - 1], here = clarities[(size_t) lag], after = clarities[(size_t) lag + 1];

        if (here < leastClarity || here < before || here <= after)
            continue;

        // Between the samples: the top of the parabola through three points, first the samples
        // themselves, then closer ones around where that says it is.
        Candidate c;
        c.lag = (float) lag;
        auto low = before, middle = here, high = after, apart = 1.0f;

        for (int step = 0; step < 3; ++step)
        {
            const auto bend = low - 2.0f * middle + high;
            c.lag += bend < -1.0e-9f ? std::clamp (0.5f * (low - high) / bend, -1.0f, 1.0f) * apart : 0.0f;
            c.lag = std::clamp (c.lag, (float) lag - 1.0f, (float) lag + 1.0f);
            middle = valueAt (clarities, c.lag);
            apart = step == 0 ? 0.25f : 0.08f;
            low = valueAt (clarities, c.lag - apart);
            high = valueAt (clarities, c.lag + apart);
        }

        c.clarity = std::min (1.0f, middle);
        c.cost = 1.0f - c.clarity + octaveCost * std::log2 (c.lag / (float) minLag);

        if (moment.count <= maxCandidates)
        {
            moment.candidates[(size_t) moment.count++] = c;
            continue;
        }

        auto worst = std::max_element (moment.candidates.begin() + 1, moment.candidates.end(),
                                       [] (const Candidate& x, const Candidate& y) { return x.cost < y.cost; });
        if (c.cost < worst->cost)
            *worst = c;
    }

    // (The price of being low is for choosing between pitches: "no clear pitch" pays the same as
    // the best of them, so a low voice isn't harder to hear than a high one.)
    if (moment.count > 1)
    {
        const auto best = std::min_element (moment.candidates.begin() + 1, moment.candidates.begin() + moment.count,
                                            [] (const Candidate& x, const Candidate& y) { return x.cost < y.cost; });
        moment.candidates[0].cost += best->cost - (1.0f - best->clarity);
    }

    // The best path to each of them from the moment before.
    if (momentCount > 0)
    {
        const auto& last = moments[(size_t) ((momentCount - 1) % (std::int64_t) moments.size())];
        auto least = 1.0e9f;

        for (int i = 0; i < moment.count; ++i)
        {
            auto& c = moment.candidates[(size_t) i];
            auto best = 1.0e9f;

            for (int j = 0; j < last.count; ++j)
            {
                const auto& p = last.candidates[(size_t) j];
                auto step = 0.0f;

                if ((c.lag > 0.0f) != (p.lag > 0.0f))
                    step = onOffCost;
                else if (c.lag > 0.0f)
                    step = std::min (leapCost, glideCost * std::abs (std::log2 (c.lag / p.lag)));

                if (p.cost + step < best)
                {
                    best = p.cost + step;
                    c.from = j;
                }
            }

            c.cost += best;
            least = std::min (least, c.cost);
        }

        for (int i = 0; i < moment.count; ++i)
            moment.candidates[(size_t) i].cost -= least;
    }

    // Looking back from here along the best path settles the moment a little earlier.
    ++momentCount;

    if (momentCount <= lookAhead)
        return;

    int index = 0;
    for (int i = 1; i < moment.count; ++i)
        if (moment.candidates[(size_t) i].cost < moment.candidates[(size_t) index].cost)
            index = i;

    for (int back = 0; back < lookAhead; ++back)
        index = moments[(size_t) ((momentCount - 1 - back) % (std::int64_t) moments.size())].candidates[(size_t) index].from;

    const auto settled = momentCount - 1 - lookAhead;
    const auto& answer = moments[(size_t) (settled % (std::int64_t) moments.size())].candidates[(size_t) index];
    const auto reachesBack = std::max (0, (int) std::lround (answer.lag) - ahead);
    readings[(size_t) (settled % numReadings)] = { centreOf (settled) - (answer.lag > 0.0f ? reachesBack * factor : 0),
                                                   answer.lag * (float) factor, answer.clarity };
}

PitchTracker::Reading PitchTracker::at (double sample, std::int64_t available) const noexcept AETHER_NONBLOCKING
{
    // The last one settled once `available` samples were there (and the last one there is now).
    const auto momentsThen = std::min (available / factor / hop, momentCount);
    const auto last = momentsThen - 1 - lookAhead;

    if (last < 0)
        return {};

    const auto nearest = (std::int64_t) std::llround ((sample - (double) centreOf (0)) / getHop());
    const auto oldest = std::max<std::int64_t> (0, momentCount - lookAhead - numReadings);
    return readings[(size_t) (std::clamp (nearest, std::min (oldest, last), last) % numReadings)];
}

} // namespace aether::dsp
