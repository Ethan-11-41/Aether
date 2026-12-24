// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "SongKey.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

#include "ClipEdits.h"
#include "DrumPatterns.h"
#include "MidiClips.h"
#include "Mixer.h"
#include "Warp.h"
#include "dsp/PitchCorrection.h"

namespace aether
{

namespace songkey
{

namespace
{
    constexpr int numKeys = 24;       // twelve major, then twelve minor
    constexpr int steps = (int) std::tuple_size_v<dsp::notesheard::Amounts>;
    constexpr int stepsPerSemitone = steps / 12;
    using Scores = std::array<double, numKeys>;

    Key keyAt (int index)   { return { index % 12, index < 12 ? "major" : "minor" }; }

    /** How likely each pitch is in each key (its logarithm). From how often each note of a major
        or minor key is used, from the key's own note up, as counted in 982 pieces of music by
        Albrecht and Shanahan (Music Perception 31, 2013). A note outside the key counts against
        it more than that, because pitch correction would never let the voice reach it. */
    class Likelihood
    {
    public:
        Likelihood()
        {
            constexpr std::array<double, 12> major { 0.238, 0.006, 0.111, 0.006, 0.137, 0.094, 0.016, 0.214, 0.009, 0.080, 0.008, 0.081 },
                                             minor { 0.220, 0.006, 0.104, 0.123, 0.019, 0.103, 0.012, 0.214, 0.062, 0.022, 0.061, 0.052 };
            constexpr double outsideFactor = 0.05;   // about e^-3
            constexpr double spread = 0.25;          // how far off the note one is sung, in semitones
            constexpr double anything = 1.0e-3;

            for (int k = 0; k < numKeys; ++k)
            {
                const auto notes = keyAt (k).getNotes();

                for (int step = 0; step < steps; ++step)
                {
                    auto likely = anything;

                    for (int note = 0; note < 12; ++note)
                    {
                        auto distance = std::abs ((double) step / stepsPerSemitone - note);
                        distance = std::min (distance, 12.0 - distance);
                        const auto often = (k < 12 ? major : minor)[(size_t) ((note - k % 12 + 12) % 12)];
                        likely += often * (((notes >> note) & 1) != 0 ? 1.0 : outsideFactor)
                                * std::exp (-0.5 * juce::square (distance / spread));
                    }

                    table[(size_t) k][(size_t) step] = std::log (likely);
                }
            }
        }

        /** How well a key explains what was heard, if that is `sharp` steps too high as a whole. */
        double of (int key, const dsp::notesheard::Amounts& share, int sharp) const
        {
            auto sum = 0.0;
            for (int step = 0; step < steps; ++step)
                sum += share[(size_t) step] * table[(size_t) key][(size_t) ((step - sharp + steps) % steps)];
            return sum;
        }

    private:
        std::array<dsp::notesheard::Amounts, numKeys> table {};
    };

    const Likelihood& likelihood()
    {
        static const Likelihood table;
        return table;
    }
}

juce::String Key::getName() const
{
    const auto s = scales::find (scale);
    return juce::String (scales::keyName (note, scales::isMinorLike (s))) + " " + juce::String (s.name).toLowerCase();
}

std::uint16_t Key::getNotes() const noexcept
{
    const auto s = scales::find (scale);
    std::uint16_t bits = 0;
    for (int n = 0; n < 12; ++n)
        if (scales::contains (s, note, n))
            bits |= (std::uint16_t) (1 << n);
    return bits;
}

std::optional<Found> find (const std::vector<Evidence>& heard)
{
    constexpr int mostOutOfTune = stepsPerSemitone / 2;
    Scores scores {};
    std::array<double, 12> notes {};      // how much of each note, if the song is in tune with itself
    std::vector<std::pair<dsp::notesheard::Amounts, std::array<int, numKeys>>> shares;   // ... and how sharp each is, per key
    std::vector<double> weights;
    auto total = 0.0;

    for (const auto& e : heard)
    {
        const auto sum = std::accumulate (e.amounts.begin(), e.amounts.end(), 0.0);
        if (sum <= 0.0 || e.weight <= 0.0)
            continue;

        auto share = e.amounts;
        for (auto& s : share)
            s /= sum;

        std::array<int, numKeys> sharp {};

        for (int k = 0; k < numKeys; ++k)
        {
            auto best = likelihood().of (k, share, 0);

            for (int by = 1; ! e.inTune && by <= mostOutOfTune; ++by)
                for (const auto s : { by, -by })
                    if (const auto l = likelihood().of (k, share, s) - 0.0025 * by * by; l > best)
                    {
                        best = l;
                        sharp[(size_t) k] = s;
                    }

            scores[(size_t) k] += e.weight * best;
        }

        shares.push_back ({ share, sharp });
        weights.push_back (e.weight);
        total += e.weight;
    }

    if (total <= 0.0)
        return std::nullopt;

    const auto best = (int) std::distance (scores.begin(), std::max_element (scores.begin(), scores.end()));
    Found found;
    found.key = keyAt (best);

    // The likeliest one with other notes (C major and A minor have the same).
    auto next = -1;
    for (int k = 0; k < numKeys; ++k)
        if (keyAt (k).getNotes() != found.key.getNotes() && (next < 0 || scores[(size_t) k] > scores[(size_t) next]))
            next = k;
    found.next = keyAt (next);

    for (size_t i = 0; i < shares.size(); ++i)
        for (int step = 0; step < steps; ++step)
        {
            const auto note = ((step - shares[i].second[(size_t) best] + stepsPerSemitone / 2 + steps) / stepsPerSemitone) % 12;
            notes[(size_t) note] += shares[i].first[(size_t) step] * weights[i] / total;
        }

    int different = 0;
    for (int n = 0; n < 12; ++n)
    {
        different += notes[(size_t) n] >= 0.03;
        if ((found.key.getNotes() >> n) & 1)
            found.fit += notes[(size_t) n];
    }

    // Measured on over a thousand songs: with this lead it has the right notes about 19 times out of 20.
    found.sure = scores[(size_t) best] - scores[(size_t) next] >= 0.1 * total && different >= 5 && total >= 6.0;
    return found;
}

Evidence notesIn (const Project& project)
{
    Evidence notes;

    for (int t = 0; t < project.getNumTracks(); ++t)
    {
        const auto track = project.getTrack (t);

        if (track.isMuted() || drumpattern::isDrumTrack (project, track.getId()))
            continue;

        for (const auto& clip : clips::clipsOnTrack (track.getState()))
        {
            if (! clip.isMidi())
                continue;

            for (const auto& note : midi::audibleNotes (clip))
            {
                // Short notes count too, and a very long one doesn't drown the others.
                const auto quarters = std::clamp ((double) note.length / ticksPerQuarter, 0.25, 4.0);
                notes.amounts[(size_t) ((note.pitch % 12) * stepsPerSemitone)] += quarters;
                notes.weight += quarters;
            }
        }
    }

    return notes;
}

bool isPlenty (const Evidence& notes)
{
    int different = 0;
    for (const auto a : notes.amounts)
        different += a > 0.02 * notes.weight;

    return notes.weight >= 24.0 && different >= 5;
}

std::vector<Part> partsToHear (const Project& project, double mostSeconds)
{
    constexpr double pieceSeconds = 10.0;
    std::vector<Part> pieces;
    std::set<juce::String> seen;          // copies are heard once
    auto total = 0.0;

    for (int t = 0; t < project.getNumTracks(); ++t)
    {
        const auto track = project.getTrack (t);

        if (track.isMuted())
            continue;

        for (const auto& clip : clips::clipsOnTrack (track.getState()))
        {
            if (clip.isMidi() || clip.getFile().isEmpty() || clip.getState().hasProperty (ids::soundEffect))
                continue;

            const auto semitones = warp::transposeOf (clip);
            const auto rate = clip.getSourceRate();
            const auto start = (double) clip.getOffset() / rate, seconds = (double) clip.getContentLength() / rate;

            if (! seen.insert (clip.getFile() + "|" + juce::String (start, 2) + "|" + juce::String (seconds, 2) + "|" + juce::String (semitones, 1)).second)
                continue;

            for (auto at = 0.0; at < seconds; at += pieceSeconds)
                pieces.push_back ({ clip.getFile(), start + at, std::min (pieceSeconds, seconds - at), semitones });

            total += seconds;
        }
    }

    if (total <= mostSeconds)
        return pieces;

    // Too much: some of the pieces, spread evenly over all of it.
    std::vector<Part> some;
    auto due = 0.0;

    for (const auto& piece : pieces)
    {
        due += piece.seconds * mostSeconds / total;

        if (due >= 0.5 * piece.seconds)
        {
            some.push_back (piece);
            due -= piece.seconds;
        }
    }

    return some;
}

Evidence evidenceOf (const dsp::notesheard::Heard& heard)
{
    // A voice alone says less than chords do, and may be what's out of tune.
    return { heard.getAmounts(), heard.soundSeconds * (heard.isOneVoice() ? 1.0 : 2.0), false };
}

namespace
{
    dsp::EffectParameterValues settingsOf (const juce::ValueTree& pitchCorrection)
    {
        const auto* type = dsp::findEffectType (dsp::pitchcorrection::typeId);
        dsp::EffectParameterValues values {};

        for (size_t i = 0; type != nullptr && i < type->parameters.size(); ++i)
            values[i] = mixer::getInsertParameter (pitchCorrection, type->parameters[i].id);

        return values;
    }
}

Key keyOf (const Project& project)
{
    return { juce::jlimit (0, 11, (int) project.getState()[ids::songKey]),
             scales::find (project.getState()[ids::scale].toString()).id };
}

std::optional<Key> keyOf (const Project& project, const juce::ValueTree& pitchCorrection)
{
    const auto settings = settingsOf (pitchCorrection);
    const auto ownKey = juce::roundToInt (settings[dsp::pitchcorrection::key]),
               ownScale = juce::roundToInt (settings[dsp::pitchcorrection::scale]);

    if (ownScale == dsp::pitchcorrection::ownNotesChoice)
        return std::nullopt;

    auto key = keyOf (project);

    if (ownKey > 0)
        key.note = ownKey - 1;
    if (const auto* id = dsp::pitchcorrection::scaleIdOf (ownScale))
        key.scale = id;

    return key;
}

std::uint16_t notesOf (const Project& project, const juce::ValueTree& pitchCorrection)
{
    const auto song = keyOf (project);
    return dsp::pitchcorrection::allowedNotes (settingsOf (pitchCorrection), song.note, scales::find (song.scale).notes);
}

} // namespace songkey

namespace edit
{

namespace
{
    const juce::Identifier& settingId (dsp::pitchcorrection::Parameter setting)
    {
        return dsp::findEffectType (dsp::pitchcorrection::typeId)->parameters[(size_t) setting].id;
    }

    juce::ValueTree findPitchCorrection (const Project& project, const juce::String& insertId)
    {
        auto insert = mixer::findInsert (project, insertId);
        return insert[ids::type].toString() == dsp::pitchcorrection::typeId ? insert : juce::ValueTree();
    }
}

void setSongKey (Project& project, const songkey::Key& key, const juce::String& pitchCorrectionId)
{
    auto& undo = project.getUndoManager();
    undo.beginNewTransaction ("Set the song's key");
    project.getState().setProperty (ids::songKey, ((key.note % 12) + 12) % 12, &undo);
    project.getState().setProperty (ids::scale, scales::find (key.scale).id, &undo);

    if (auto insert = findPitchCorrection (project, pitchCorrectionId); insert.isValid())
    {
        // 0: "The song's".
        insert.setProperty (settingId (dsp::pitchcorrection::key), 0.0f, &undo);
        insert.setProperty (settingId (dsp::pitchcorrection::scale), 0.0f, &undo);
    }
}

bool toggleCorrectionNote (Project& project, const juce::String& insertId, int note)
{
    auto insert = findPitchCorrection (project, insertId);

    if (! insert.isValid() || ! juce::isPositiveAndBelow (note, 12))
        return false;

    const auto notes = songkey::notesOf (project, insert) ^ (1 << note);

    if (notes == 0)
        return false;

    auto& undo = project.getUndoManager();
    undo.beginNewTransaction (((notes >> note) & 1) != 0 ? "Allow a note" : "Leave out a note");
    insert.setProperty (settingId (dsp::pitchcorrection::notes), (float) notes, &undo);
    insert.setProperty (settingId (dsp::pitchcorrection::scale), (float) dsp::pitchcorrection::ownNotesChoice, &undo);
    return true;
}

} // namespace edit

} // namespace aether
