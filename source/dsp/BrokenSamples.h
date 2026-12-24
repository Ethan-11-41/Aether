// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <cmath>

#include "engine/rt/RealtimeAnnotations.h"

namespace aether::dsp
{

/** Replaces samples that aren't sound by silence: not a number, infinite, or absurdly loud (more
    than 60 dB over full scale). A damaged file or a misbehaving driver can hold one, and a single
    one would go round in an effect's echoes for ever: silence, until the song is opened again.

    Every effect gets its sound cleaned like this (see AudioEngine::runInsert), so effects needn't
    look out for it themselves. */
inline void silenceBrokenSamples (float* data, int numSamples) noexcept AETHER_NONBLOCKING
{
    for (int i = 0; i < numSamples; ++i)
        data[i] = std::abs (data[i]) <= 1000.0f ? data[i] : 0.0f;   // (false for "not a number")
}

} // namespace aether::dsp
