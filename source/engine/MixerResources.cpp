// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "MixerResources.h"

namespace aether
{

void MixerResources::beginBuild()
{
    for (auto& [id, entry] : channels) entry.used = false;
    for (auto& [id, entry] : sends)    entry.used = false;
    for (auto& [id, entry] : effects)  entry.used = false;
    for (auto& [id, entry] : insertStates) entry.used = false;
    for (auto& [id, entry] : delays) entry.used = false;
    for (auto& [id, entry] : instruments) entry.used = false;
    for (auto& [id, entry] : sampleMaps) entry.used = false;
}

template <typename T>
void MixerResources::dropUnused (std::map<juce::String, Entry<T>>& entries)
{
    for (auto it = entries.begin(); it != entries.end();)
        it = it->second.used ? std::next (it) : entries.erase (it);
}

void MixerResources::endBuild()
{
    dropUnused (channels);
    dropUnused (sends);
    dropUnused (effects);
    dropUnused (insertStates);
    dropUnused (delays);
    dropUnused (instruments);
    dropUnused (sampleMaps);
    builtOnce = true;
}

std::shared_ptr<InsertState> MixerResources::insertState (const juce::String& insertId, bool on, double sampleRate)
{
    auto& entry = insertStates[insertId];

    if (entry.object == nullptr)
    {
        entry.object = std::make_shared<InsertState>();
        entry.object->amount = builtOnce || ! on ? 0.0f : 1.0f;
        entry.object->softStart = builtOnce ? InsertState::softStartLength (sampleRate) : 0;
    }

    entry.used = true;
    return entry.object;
}

std::shared_ptr<SteadyDelay> MixerResources::delay (const juce::String& id, int samples, double sampleRate)
{
    auto& entry = delays[id];

    if (entry.object == nullptr || entry.sampleRate != sampleRate || entry.object->getLongestDelay() < samples)
    {
        // (Room for more, so that adding another effect only changes the delay.)
        const auto longest = std::max (samples * 2, (int) (0.1 * sampleRate));
        entry.object = std::make_shared<SteadyDelay> (longest, sampleRate, builtOnce);
        entry.sampleRate = sampleRate;
    }

    entry.used = true;
    return entry.object;
}

std::shared_ptr<ChannelState> MixerResources::channel (const juce::String& channelId)
{
    auto& entry = channels[channelId];

    if (entry.object == nullptr)
        entry.object = std::make_shared<ChannelState>();

    entry.used = true;
    return entry.object;
}

std::shared_ptr<SendState> MixerResources::send (const juce::String& sendId)
{
    auto& entry = sends[sendId];

    if (entry.object == nullptr)
        entry.object = std::make_shared<SendState>();

    entry.used = true;
    return entry.object;
}

std::shared_ptr<dsp::Effect> MixerResources::effect (const juce::String& insertId, const juce::String& type, double sampleRate)
{
    auto& entry = effects[insertId];

    if (entry.object == nullptr || entry.type != type || entry.sampleRate != sampleRate)
    {
        std::shared_ptr<dsp::Effect> made = dsp::createEffect (type);

        if (made != nullptr)
            made->prepare (sampleRate, mixChunkSize);

        entry.object = std::move (made);
        entry.type = type;
        entry.sampleRate = sampleRate;
    }

    entry.used = true;
    return entry.object;
}

std::shared_ptr<dsp::Instrument> MixerResources::instrument (const juce::String& instrumentId, const juce::String& type, double sampleRate)
{
    auto& entry = instruments[instrumentId];

    if (entry.object == nullptr || entry.type != type || entry.sampleRate != sampleRate)
    {
        std::shared_ptr<dsp::Instrument> made = dsp::createInstrument (type);

        if (made != nullptr)
            made->prepare (sampleRate, mixChunkSize);

        entry.object = std::move (made);
        entry.type = type;
        entry.sampleRate = sampleRate;
    }

    entry.used = true;
    return entry.object;
}

std::shared_ptr<const dsp::SampleMap> MixerResources::sampleMap (const juce::String& instrumentId, dsp::SampleMap&& candidate)
{
    auto& entry = sampleMaps[instrumentId];

    if (entry.object == nullptr || entry.object->zones != candidate.zones)
        entry.object = std::make_shared<const dsp::SampleMap> (std::move (candidate));

    entry.used = true;
    return entry.object;
}

std::pair<float, float> MixerResources::takePeaks (const juce::String& channelId)
{
    const auto it = channels.find (channelId);

    if (it == channels.end() || it->second.object == nullptr)
        return { 0.0f, 0.0f };

    return { it->second.object->takePeak (0), it->second.object->takePeak (1) };
}

float MixerResources::effectMeter (const juce::String& insertId) const
{
    const auto it = effects.find (insertId);
    return it != effects.end() && it->second.object != nullptr ? it->second.object->getMeter() : 0.0f;
}

std::int64_t MixerResources::pitchMoments (const juce::String& insertId, std::int64_t position, std::vector<dsp::PitchMoment>& moments) const
{
    const auto it = effects.find (insertId);
    return it != effects.end() && it->second.object != nullptr ? it->second.object->getPitchMoments (position, moments) : position;
}

} // namespace aether
