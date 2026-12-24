// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "Effect.h"

/** Pitch correction (Milestone 18, "auto-tune"): moves what a voice sings (or an instrument plays,
    one note at a time) to the notes of a key, from a gentle nudge to the robotic effect. */
namespace aether::dsp::pitchcorrection
{

inline const juce::String typeId { "pitch" };
enum Parameter : int { key, scale, notes, speed, humanize, amount, transpose, character, tuning, mix, numParameters };

/** The Scale setting's last choice: the notes set by hand (in the Notes setting). */
inline constexpr int ownNotesChoice = 10;

/** The scale (its id in model/Scales.h) the Scale setting chooses, or null for the song's scale
    and for notes set by hand. */
const char* scaleIdOf (int choice) noexcept;

std::vector<EffectParameter> parameters();
std::vector<EffectPreset> presets();
std::unique_ptr<Effect> create();

/** How far the effect listens ahead, in seconds: everything comes out this much later. */
inline constexpr double lookAheadSeconds = 0.018;

/** The twelve notes it may correct to, as bits (bit 0 = C, 1 = C#, ... 11 = B), from its settings
    and the song's key (`songKey` 0..11, `songScale` as bits from the key note up). Never none. */
std::uint16_t allowedNotes (const EffectParameterValues& values, int songKey, std::uint16_t songScale) noexcept AETHER_NONBLOCKING;

/** The allowed note nearest to a pitch (a MIDI note, with cents as fractions); the lower of two
    equally near. */
int nearestNote (std::uint16_t allowed, double pitch) noexcept AETHER_NONBLOCKING;

/** How long it takes to get most of the way (63 %) to the note, in milliseconds, for a Speed. */
double speedMs (float speed) noexcept AETHER_NONBLOCKING;

} // namespace aether::dsp::pitchcorrection
