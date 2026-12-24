// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "AudioEngine.h"

#include "devices/MidiKeyboards.h"
#include "dsp/BrokenSamples.h"
#include "model/Mixer.h"
#include "model/Recording.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aether
{

namespace
{
    float blockPeak (const float* data, int numSamples) noexcept AETHER_NONBLOCKING
    {
        float peak = 0.0f;

        for (int i = 0; i < numSamples; ++i)
            peak = std::max (peak, std::abs (data[i]));

        return peak;
    }
}

AudioEngine::AudioEngine()
    : timelineExchange (std::make_unique<TimelineSnapshot>()),
      probeExchange (std::make_unique<ProbeJob>())
{
    metronome.prepare (sampleRate);
    testTone.prepare (sampleRate);
}

AudioEngine::~AudioEngine() = default;

//==============================================================================
void AudioEngine::setTimeline (std::unique_ptr<TimelineSnapshot> timeline)
{
    if (timeline != nullptr)
        timelineExchange.publish (std::move (timeline));
}

void AudioEngine::collectGarbage()
{
    timelineExchange.collectGarbage();
    probeExchange.collectGarbage();
}

void AudioEngine::record()
{
    commands.tryPush ({ Command::Type::record, 0 });
}

RecordingStatus AudioEngine::getRecordingStatus() const noexcept
{
    RecordingStatus status;
    status.completed = reportRecordingsCompleted.load (std::memory_order_acquire);
    status.interruptions = reportInterruptions.load (std::memory_order_relaxed);
    status.recording = reportRecording.load (std::memory_order_acquire);
    status.startSample = reportRecordStart.load (std::memory_order_relaxed);
    status.frames = reportRecordedFrames.load (std::memory_order_relaxed);
    return status;
}

namespace
{
    bool wantedLive (const juce::MidiMessage& m)
    {
        return m.isNoteOnOrOff() || m.isSustainPedalOn() || m.isSustainPedalOff() || m.isPitchWheel()
            || m.isAllNotesOff() || m.isAllSoundOff() || m.isControllerOfType (1);   // 1: the mod wheel
    }

    LiveMidiMessage toLive (const juce::MidiMessage& m)
    {
        LiveMidiMessage live;
        live.timeMs = juce::Time::getMillisecondCounterHiRes();
        live.size = (std::uint8_t) std::min (3, m.getRawDataSize());
        std::memcpy (live.data, m.getRawData(), live.size);
        return live;
    }

    /** What a live MIDI message means to an instrument. False if nothing. */
    bool toNoteEvent (const LiveMidiMessage& m, dsp::NoteEvent& e) noexcept AETHER_NONBLOCKING
    {
        if (m.size < 1)
            return false;

        const auto status = m.data[0] & 0xf0;
        e = {};

        if (status == 0x90 && m.size >= 3 && m.data[2] > 0)
        {
            e.type = dsp::NoteEvent::Type::noteOn;
            e.pitch = m.data[1] & 0x7f;
            e.velocity = m.data[2] & 0x7f;
            return true;
        }

        if ((status == 0x80 || status == 0x90) && m.size >= 3)
        {
            e.type = dsp::NoteEvent::Type::noteOff;
            e.pitch = m.data[1] & 0x7f;
            return true;
        }

        if (status == 0xb0 && m.size >= 3 && m.data[1] == 1)
        {
            e.type = dsp::NoteEvent::Type::modWheel;
            e.value = (float) (m.data[2] & 0x7f) / 127.0f;
            return true;
        }

        if (status == 0xb0 && m.size >= 3 && m.data[1] == 64)
        {
            e.type = dsp::NoteEvent::Type::sustain;
            e.value = m.data[2] >= 64 ? 1.0f : 0.0f;
            return true;
        }

        // "All sound off" stops everything. "All notes off" lets go of the keys, but not the pedal:
        // some keyboards send it every time the last key comes up.
        if (status == 0xb0 && m.size >= 3 && (m.data[1] == 120 || m.data[1] == 123))
        {
            e.type = m.data[1] == 120 ? dsp::NoteEvent::Type::allNotesOff : dsp::NoteEvent::Type::keysUp;
            return true;
        }

        if (status == 0xe0 && m.size >= 3)
        {
            e.type = dsp::NoteEvent::Type::pitchBend;
            e.value = (float) (((m.data[2] & 0x7f) << 7 | (m.data[1] & 0x7f)) - 8192) / 8192.0f;
            return true;
        }

        return false;
    }
}

void AudioEngine::sendLiveMidi (const juce::MidiMessage& message)
{
    if (wantedLive (message))
        uiMidi.tryPush (toLive (message));
}

void AudioEngine::releaseLiveNotes()
{
    // As messages from the keyboard, so that a recording hears them too.
    sendLiveMidi (juce::MidiMessage::allSoundOff (1));
    sendLiveMidi (juce::MidiMessage::pitchWheel (1, 8192));   // the middle
}

void AudioEngine::sendPreviewNote (const juce::String& trackId, int pitch, int velocity, bool on)
{
    previewQueue.tryPush ({ hashTrackId (trackId), (std::uint8_t) juce::jlimit (0, 127, pitch),
                            (std::uint8_t) juce::jlimit (1, 127, velocity), on });
}

void AudioEngine::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    midiActivity.fetch_add (1, std::memory_order_relaxed);

    if (! wantedLive (message))
        return;

    auto live = toLive (message);

    // The keyboard's touch setting: how hard each note comes out.
    if (live.size >= 3 && (live.data[0] & 0xf0) == 0x90 && live.data[2] > 0)
        live.data[2] = (std::uint8_t) midikeyboards::applyTouch (live.data[2],
                                                                 midikeyboards::touchFromInt (keyboardTouch.load (std::memory_order_relaxed)));

    deviceMidi.tryPush (live);
}

void AudioEngine::startLatencyCapture (std::shared_ptr<LatencyCapture> capture)
{
    auto job = std::make_unique<ProbeJob>();
    job->capture = std::move (capture);
    probeExchange.publish (std::move (job));
}

void AudioEngine::play()
{
    commands.tryPush ({ Command::Type::play, 0 });
}

void AudioEngine::stop()
{
    commands.tryPush ({ Command::Type::stop, 0 });
}

void AudioEngine::releaseAllNotes()
{
    commands.tryPush ({ Command::Type::releaseNotes, 0 });
}

void AudioEngine::locate (Tick position)
{
    commands.tryPush ({ Command::Type::locate, position });

    // Show the new position straight away, even if no audio device is running to confirm it.
    reportTick.store (position, std::memory_order_relaxed);
}

void AudioEngine::setMetronomeLevelDb (float decibels) noexcept
{
    decibels = std::clamp (decibels, -60.0f, 6.0f);
    metronomeLevelDb.store (decibels, std::memory_order_relaxed);
    metronomeGain.store (std::pow (10.0f, decibels / 20.0f), std::memory_order_relaxed);
}

void AudioEngine::setCountInBars (int bars) noexcept
{
    countInBars.store (std::clamp (bars, 0, maxCountInBars), std::memory_order_relaxed);
}

TransportStatus AudioEngine::getTransportStatus() const noexcept
{
    TransportStatus status;
    status.playing = reportPlaying.load (std::memory_order_relaxed);
    status.countingIn = reportCountingIn.load (std::memory_order_relaxed);
    status.position = reportTick.load (std::memory_order_relaxed);
    status.countInBeatsLeft = reportCountInBeatsLeft.load (std::memory_order_relaxed);
    return status;
}

//==============================================================================
void AudioEngine::prepare (double newSampleRate, int /*maximumBlockSize*/)
{
    if (newSampleRate <= 0.0)
        newSampleRate = 48000.0;

    // Keep the playhead at the same moment in time if the sample rate changes.
    if (newSampleRate != sampleRate)
        positionSamples = (std::int64_t) std::llround ((double) positionSamples * newSampleRate / sampleRate);

    sampleRate = newSampleRate;
    rampSamples = std::max (1, (int) std::lround (sampleRate * 0.01));
    currentRate.store (sampleRate, std::memory_order_relaxed);
    testTone.prepare (sampleRate);
    metronome.prepare (sampleRate);
}

std::int64_t AudioEngine::tickToSample (const TempoMap& tempo, Tick tick) const noexcept AETHER_NONBLOCKING
{
    return (std::int64_t) std::llround (tempo.ticksToSeconds (tick) * sampleRate);
}

Tick AudioEngine::sampleToTick (const TempoMap& tempo, std::int64_t sample) const noexcept AETHER_NONBLOCKING
{
    return tempo.secondsToTicks ((double) sample / sampleRate);
}

void AudioEngine::handleCommands (const TimelineSnapshot& timeline) noexcept AETHER_NONBLOCKING
{
    Command command;

    while (commands.tryPop (command))
    {
        switch (command.type)
        {
            case Command::Type::play:
                if (! playing && ! countingIn)
                    startPlaying (timeline);
                break;

            case Command::Type::stop:
                if (playing)
                    stopClipNotes = true;

                playing = false;
                countingIn = false;
                startWait = 0;
                stopRecording();
                break;

            case Command::Type::record:
                recordPending = timeline.recordRing != nullptr && recordingInto == nullptr;

                if (! playing && ! countingIn)
                    startPlaying (timeline);
                break;

            case Command::Type::locate:
                positionSamples = tickToSample (timeline.tempo, std::max<Tick> (0, command.position));
                stopClipNotes = stopClipNotes || playing;
                jumpedAtEnd = false;
                playedSoFar = 0;
                ++run;

                // What's there has to go through the effects first (a recording doesn't wait).
                if (playing && recordingInto == nullptr)
                    startWait = timeline.longestLead;
                break;

            case Command::Type::releaseNotes:
                releaseNotes = true;

                // Nothing is held any more, for the next recording either.
                for (auto& key : liveKeys)
                    if (key.state != LiveKey::State::ended)
                    {
                        key.state = LiveKey::State::ended;
                        key.endedAt = liveClock;
                    }
                livePedal = false;
                break;
        }
    }
}

void AudioEngine::startPlaying (const TimelineSnapshot& timeline) noexcept AETHER_NONBLOCKING
{
    ++run;
    playedSoFar = 0;
    jumpedAtEnd = false;

    // The channels whose effects listen ahead start first, and the playhead with what's heard. A
    // count-in is time enough for that.
    startWait = timeline.longestLead;

    if (countInBars.load (std::memory_order_relaxed) > 0)
        startCountIn (timeline);
    else
        playing = true;
}

void AudioEngine::startCountIn (const TimelineSnapshot& timeline) noexcept AETHER_NONBLOCKING
{
    // Count in at the tempo and time signature where playback will start.
    const auto& tempo = timeline.tempo;
    const auto start = sampleToTick (tempo, positionSamples);
    const auto beatTicks = tempo.beatLengthAt (start);

    countInBeatsPerBar = tempo.signatureAt (start).numerator;
    countInTotalBeats = countInBars.load (std::memory_order_relaxed) * countInBeatsPerBar;
    countInSamplesPerBeat = 60.0 / tempo.tempoAt (start) * ((double) beatTicks / (double) ticksPerQuarter) * sampleRate;
    countInElapsed = 0;
    countingIn = true;
    startWait = (int) std::max<std::int64_t> (0, startWait - countInLength());
}

int AudioEngine::runCountIn (int blockOffset, int numSamples) noexcept AETHER_NONBLOCKING
{
    // Returns how many of these samples (which start at `blockOffset`) the count-in used.
    const auto totalSamples = countInLength();
    const auto used = (int) std::min<std::int64_t> (numSamples, totalSamples - countInElapsed);

    for (int beat = 0; beat < countInTotalBeats; ++beat)
    {
        const auto beatSample = (std::int64_t) std::llround (beat * countInSamplesPerBeat);

        if (beatSample >= countInElapsed && beatSample < countInElapsed + used)
            metronome.trigger (blockOffset + (int) (beatSample - countInElapsed), beat % countInBeatsPerBar == 0);
    }

    countInElapsed += used;
    const auto beatsDone = (int) ((double) countInElapsed / std::max (1.0, countInSamplesPerBeat));
    reportCountInBeatsLeft.store (countInTotalBeats - beatsDone, std::memory_order_relaxed);

    if (countInElapsed >= totalSamples)
    {
        countingIn = false;
        playing = true;   // carry on straight into playback, in this same block
    }

    return used;
}

void AudioEngine::clickBeats (const TempoMap& tempo, std::int64_t fromSample, std::int64_t toSample, int blockOffset) noexcept AETHER_NONBLOCKING
{
    // Every beat whose (rounded) sample position is in [fromSample, toSample) gets a click at
    // exactly that sample. Starting the search one sample early guarantees no beat is missed,
    // and the half-open range means a beat is never clicked twice across block boundaries.
    auto beat = tempo.firstBeatAtOrAfter (sampleToTick (tempo, fromSample - 1));

    for (int guard = 0; guard < 10000; ++guard)
    {
        const auto sample = tickToSample (tempo, beat.tick);

        if (sample >= toSample)
            break;

        if (sample >= fromSample)
            metronome.trigger (blockOffset + (int) (sample - fromSample), beat.beatInBar == 0);

        beat = tempo.nextBeat (beat);
    }
}

void AudioEngine::renderClips (const TrackPlayback& track, std::int64_t fromSample, std::int64_t toSample,
                               int blockOffset, float gain, float gainStep) noexcept AETHER_NONBLOCKING
{
    // (`gain` is that of the first sample, and goes up or down by `gainStep` with each, between 0 and 1.)
    auto* left = track.state->input.getWritePointer (0);
    auto* right = track.state->input.getWritePointer (1);

    for (const auto& clip : track.clips)
    {
        if (clip.start >= toSample)
            break;   // sorted by start: the rest begin later

        const auto clipEnd = clip.start + clip.duration;
        if (clipEnd <= fromSample || clip.audio == nullptr)
            continue;

        const auto& samples = clip.audio->samples;
        const auto audioLength = (std::int64_t) samples.getNumSamples();
        const auto sourceChannels = samples.getNumChannels();
        const auto first = std::max (fromSample, clip.start);
        const auto last = std::min (toSample, clipEnd);

        for (auto s = first; s < last; ++s)
        {
            const auto pos = s - clip.start;   // how far into the clip

            const auto source = clip.loop ? clip.offset + (clip.phase + pos) % clip.contentLength
                                          : clip.offset + pos;
            if (source >= audioLength)
            {
                if (clip.loop)
                    continue;   // silent until it repeats

                break;
            }

            auto level = clip.gain;

            if (pos < clip.fadeIn)
                level *= fadeShape (clip.fadeInCurve, (double) pos / (double) clip.fadeIn);

            if (clip.duration - pos <= clip.fadeOut)
                level *= fadeShape (clip.fadeOutCurve, (double) (clip.duration - pos - 1) / (double) clip.fadeOut);

            if (gainStep != 0.0f)
                level *= std::clamp (gain + gainStep * (float) (s - fromSample), 0.0f, 1.0f);

            // Mono files play on both sides; stereo files left to left, right to right.
            const auto index = blockOffset + (int) (s - fromSample);
            left[index] += samples.getSample (0, (int) source) * level;
            right[index] += samples.getSample (std::min (1, sourceChannels - 1), (int) source) * level;
        }
    }
}

void AudioEngine::playClips (const TimelineSnapshot& timeline, const TrackPlayback& track, const Part& part) noexcept AETHER_NONBLOCKING
{
    auto& played = track.state->played;
    findSegments (part.ahead, part.offset, part.count, timeline.contentEnd);

    if (played.fadeLeft <= 0)
    {
        for (int i = 0; i < numSegments; ++i)
        {
            const auto& segment = segments[(size_t) i];
            renderClips (track, segment.from, segment.to, segment.offset, 1.0f, 0.0f);
        }

        return;
    }

    // It has just skipped ahead (an effect that listens ahead was added while it's playing): from
    // the old place into the new one in a few milliseconds, so that it doesn't click.
    const auto step = 1.0f / (float) skipFadeLength();
    const auto done = 1.0f - (float) played.fadeLeft * step;

    for (int i = 0; i < numSegments; ++i)
    {
        const auto& segment = segments[(size_t) i];
        renderClips (track, segment.from, segment.to, segment.offset, done + step * (float) (segment.offset - part.offset), step);
    }

    const auto fading = std::min (part.count, played.fadeLeft);
    findSegments (part.ahead - played.skipped, part.offset, fading, timeline.contentEnd);

    for (int i = 0; i < numSegments; ++i)
    {
        const auto& segment = segments[(size_t) i];
        renderClips (track, segment.from, segment.to, segment.offset, 1.0f - done - step * (float) (segment.offset - part.offset), -step);
    }

    played.fadeLeft -= fading;
}

namespace
{
    /** Multiplies a signal by a smoothly changing gain. */
    void applyGain (GainRamp& ramp, float target, int rampLength, float* data, int numSamples) noexcept AETHER_NONBLOCKING
    {
        ramp.setTarget (target, rampLength);

        if (ramp.isSteady())
        {
            const auto gain = ramp.getCurrent();

            if (gain != 1.0f)
                for (int i = 0; i < numSamples; ++i)
                    data[i] *= gain;

            return;
        }

        for (int i = 0; i < numSamples; ++i)
            data[i] *= ramp.next();
    }

    /** Adds a stereo signal into another, through a smoothly changing gain. */
    void addWithGain (GainRamp& ramp, float target, int rampLength, const float* fromLeft, const float* fromRight,
                      float* toLeft, float* toRight, int numSamples) noexcept AETHER_NONBLOCKING
    {
        ramp.setTarget (target, rampLength);

        if (ramp.isSteady())
        {
            const auto gain = ramp.getCurrent();

            if (gain == 0.0f)
                return;

            for (int i = 0; i < numSamples; ++i)
            {
                toLeft[i] += fromLeft[i] * gain;
                toRight[i] += fromRight[i] * gain;
            }

            return;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const auto gain = ramp.next();
            toLeft[i] += fromLeft[i] * gain;
            toRight[i] += fromRight[i] * gain;
        }
    }
}

void AudioEngine::runInsert (const InsertPlayback& insert, const dsp::EffectParameterValues& parameters, bool bypassed,
                             float* left, float* right, int numSamples, const dsp::EffectContext& context) noexcept AETHER_NONBLOCKING
{
    if (insert.effect == nullptr || numSamples <= 0)
        return;

    auto& state = *insert.state;
    const auto target = bypassed ? 0.0f : 1.0f;
    const auto count = std::min (numSamples, mixChunkSize);
    const auto listensAhead = insert.latency > 0 && insert.dry != nullptr;

    dsp::silenceBrokenSamples (left, count);
    dsp::silenceBrokenSamples (right, count);

    if (state.amount == target && target == 1.0f && ! listensAhead)
    {
        insert.effect->process (left, right, count, parameters, context);
        return;
    }

    // Off, or fading: the effect still hears the sound (into the scratch buffers), so its echoes
    // and its compressor are up to date when it's switched on again, without a click.
    auto* wetLeft = state.scratchLeft.data();
    auto* wetRight = state.scratchRight.data();
    std::copy (left, left + count, wetLeft);
    std::copy (right, right + count, wetRight);

    // An effect that listens ahead comes out later, so the dry sound is held back as much: it can
    // be switched on and off without anything moving in time.
    if (listensAhead)
    {
        const auto softness = InsertState::softStartLength (context.sampleRate);

        for (int i = 0; i < count && state.softStart > 0; ++i, --state.softStart)
        {
            const auto gain = 1.0f - (float) state.softStart / (float) softness;
            wetLeft[i] *= gain;
            wetRight[i] *= gain;
        }

        insert.dry->process (left, right, count, insert.latency);
    }

    insert.effect->process (wetLeft, wetRight, count, parameters, context);

    if (state.amount == target)
    {
        if (target == 1.0f)
        {
            std::copy (wetLeft, wetLeft + count, left);
            std::copy (wetRight, wetRight + count, right);
        }

        return;   // off: the dry sound goes on unchanged
    }

    const auto step = (float) (1.0 / std::max (1.0, 0.02 * context.sampleRate));

    for (int i = 0; i < count; ++i)
    {
        state.amount = target > state.amount ? std::min (target, state.amount + step) : std::max (target, state.amount - step);
        left[i] += state.amount * (wetLeft[i] - left[i]);
        right[i] += state.amount * (wetRight[i] - right[i]);
    }
}

void AudioEngine::processChannel (const TimelineSnapshot& timeline, const TrackPlayback& channel, int index,
                                  const dsp::EffectContext& context, int numSamples) noexcept AETHER_NONBLOCKING
{
    auto& state = *channel.state;
    auto* left = state.input.getWritePointer (0);
    auto* right = state.input.getWritePointer (1);
    const auto numTracks = (int) timeline.tracks.size();

    // Where this channel's sound can go: only to channels later in the list (so nothing is ever
    // mixed into a channel that has already been processed in this chunk).
    auto inputOf = [&] (int destination) -> ChannelState*
    {
        if (destination > index && destination < numTracks)
            return timeline.tracks[(size_t) destination].state.get();

        return nullptr;
    };

    // 0. Automation: where the lanes are at the moment of the song that comes out of the effects
    // now (the changes are smoothed below, like any other change, so a jump doesn't click).
    const auto automationSample = way.momentFor (channel.mixLead);
    auto muteGain = channel.muteGain, leftGain = channel.leftGain, rightGain = channel.rightGain;

    if (! channel.automation.empty())
    {
        auto volumeDb = channel.volumeDb, pan = channel.pan;
        bool gainsChanged = false;

        for (const auto& lane : channel.automation)
        {
            switch (lane.kind)
            {
                case AutomationPlayback::Kind::volume: volumeDb = lane.valueAt (automationSample); gainsChanged = true; break;
                case AutomationPlayback::Kind::pan:    pan = lane.valueAt (automationSample); gainsChanged = true; break;
                case AutomationPlayback::Kind::mute:
                    if (! channel.muteFixed)
                        muteGain = lane.valueAt (automationSample) >= 0.5f ? 0.0f : 1.0f;
                    break;
                case AutomationPlayback::Kind::send:
                case AutomationPlayback::Kind::effect:
                case AutomationPlayback::Kind::effectOn:
                case AutomationPlayback::Kind::instrument:
                    break;
            }
        }

        if (gainsChanged)
        {
            const auto volume = mixer::dbToGain ((double) volumeDb);
            const auto [l, r] = panGains ((double) pan);
            leftGain = volume * l;
            rightGain = volume * r;
        }
    }

    // 1. Effects (with their automated settings, each at the moment that goes into it now).
    auto lead = channel.lead;

    for (size_t i = 0; i < channel.inserts.size(); ++i)
    {
        const auto& insert = channel.inserts[i];
        const auto moment = way.momentFor (lead);
        lead -= insert.latency;
        bool automated = false;

        for (const auto& lane : channel.automation)
            automated = automated || ((lane.kind == AutomationPlayback::Kind::effect || lane.kind == AutomationPlayback::Kind::effectOn)
                                      && lane.index == (int) i);

        if (! automated)
        {
            runInsert (insert, insert.parameters, insert.bypassed, left, right, numSamples, context);
            continue;
        }

        auto parameters = insert.parameters;
        auto bypassed = insert.bypassed;

        for (const auto& lane : channel.automation)
        {
            if (lane.index != (int) i)
                continue;

            if (lane.kind == AutomationPlayback::Kind::effect && lane.parameter >= 0 && lane.parameter < dsp::maxEffectParameters)
                parameters[(size_t) lane.parameter] = lane.valueAt (moment);
            else if (lane.kind == AutomationPlayback::Kind::effectOn)
                bypassed = lane.valueAt (moment) < 0.5f;
        }

        runInsert (insert, parameters, bypassed, left, right, numSamples, context);
    }

    // 2. Mute (after the effects, so a muted channel's echoes stop too).
    state.mute.setTarget (muteGain, rampSamples);
    if (! state.mute.isSteady() || state.mute.getCurrent() != 1.0f)
    {
        auto copy = state.mute;   // the same fade for both sides
        applyGain (state.mute, muteGain, rampSamples, left, numSamples);
        applyGain (copy, muteGain, rampSamples, right, numSamples);
    }

    // Into another channel, held back if that has less of a lead than this one's other connections.
    auto goOn = [&] (GainRamp& ramp, float gain, SteadyDelay* line, int delay, ChannelState& target)
    {
        auto* toLeft = target.input.getWritePointer (0);
        auto* toRight = target.input.getWritePointer (1);

        if (line == nullptr)
        {
            addWithGain (ramp, gain, rampSamples, left, right, toLeft, toRight, numSamples);
            return;
        }

        std::fill_n (delayedLeft.data(), numSamples, 0.0f);
        std::fill_n (delayedRight.data(), numSamples, 0.0f);
        addWithGain (ramp, gain, rampSamples, left, right, delayedLeft.data(), delayedRight.data(), numSamples);
        line->process (delayedLeft.data(), delayedRight.data(), numSamples, delay);

        for (int i = 0; i < numSamples; ++i)
        {
            toLeft[i] += delayedLeft[(size_t) i];
            toRight[i] += delayedRight[(size_t) i];
        }
    };

    // 3. Sends taken before the fader.
    auto doSends = [&] (bool preFader)
    {
        for (size_t s = 0; s < channel.sends.size(); ++s)
        {
            const auto& send = channel.sends[s];

            if (send.preFader != preFader)
                continue;

            auto gain = send.gain;
            for (const auto& lane : channel.automation)
                if (lane.kind == AutomationPlayback::Kind::send && lane.index == (int) s)
                    gain = send.audible ? mixer::dbToGain ((double) lane.valueAt (automationSample)) : 0.0f;

            if (auto* target = inputOf (send.destination))
                goOn (send.state->gain, gain, send.line.get(), send.delay, *target);
        }
    };

    doSends (true);

    // 4. Volume and pan.
    applyGain (state.left, leftGain, rampSamples, left, numSamples);
    applyGain (state.right, rightGain, rampSamples, right, numSamples);

    // 5. Sends after the fader, the meters, and on to the bus or the master.
    doSends (false);

    updatePeak (state.peaks[0], blockPeak (left, numSamples));
    updatePeak (state.peaks[1], blockPeak (right, numSamples));

    auto* destination = channel.destination >= 0 ? inputOf (channel.destination) : timeline.master.state.get();

    if (destination != nullptr && destination != &state)
        goOn (state.output, channel.outputGain, channel.outputLine.get(), channel.outputDelay, *destination);
}

void AudioEngine::mixChannels (const TimelineSnapshot& timeline, float* const* outputs, int numOutputs, int numSamples) noexcept AETHER_NONBLOCKING
{
    dsp::EffectContext context;
    context.sampleRate = sampleRate;
    context.bpm = timeline.tempo.tempoAt (sampleToTick (timeline.tempo, positionSamples));
    context.songKey = timeline.songKey;
    context.songScale = timeline.songScale;

    for (size_t i = 0; i < timeline.tracks.size(); ++i)
        processChannel (timeline, timeline.tracks[i], (int) i, context, numSamples);

    // The master: its effects and volume, then out to the sound card.
    auto& master = *timeline.master.state;
    auto* left = master.input.getWritePointer (0);
    auto* right = master.input.getWritePointer (1);

    for (const auto& insert : timeline.master.inserts)
        runInsert (insert, insert.parameters, insert.bypassed, left, right, numSamples, context);

    applyGain (master.left, timeline.master.leftGain, rampSamples, left, numSamples);
    applyGain (master.right, timeline.master.rightGain, rampSamples, right, numSamples);
    dsp::silenceBrokenSamples (left, numSamples);
    dsp::silenceBrokenSamples (right, numSamples);
    updatePeak (master.peaks[0], blockPeak (left, numSamples));
    updatePeak (master.peaks[1], blockPeak (right, numSamples));

    if (numOutputs >= 2)
    {
        for (int ch = 0; ch < 2; ++ch)
            if (auto* out = outputs[ch])
                for (int i = 0; i < numSamples; ++i)
                    out[i] += (ch == 0 ? left : right)[i];
    }
    else if (numOutputs == 1 && outputs[0] != nullptr)
    {
        // A mono output: both sides, averaged.
        for (int i = 0; i < numSamples; ++i)
            outputs[0][i] += (left[i] + right[i]) * 0.5f;
    }
}

void AudioEngine::findSegments (std::int64_t ahead, int blockOffset, int numSamples, std::int64_t contentEnd) noexcept AETHER_NONBLOCKING
{
    // The pieces of the timeline along the way, `ahead` samples of playing from the start of the
    // chunk: more than one if the loop's end is among them. The content's end counts as a jump, to
    // nowhere: an empty piece, so that the notes stop there.
    numSegments = 0;

    while (numSamples > 0 && numSegments < maxSegments)
    {
        const auto position = way.positionAt (ahead);
        auto length = numSamples;

        if (way.looping && way.from < way.loopEnd)
            length = (int) std::min<std::int64_t> (length, way.loopEnd - position);

        const auto jumped = ahead > 0 ? way.positionAt (ahead - 1) + 1 != position : way.jumped;
        const auto end = std::min (position + length, contentEnd);

        if (position < contentEnd)
            segments[(size_t) numSegments++] = { position, end, blockOffset, jumped, way.index + ahead };

        if (position <= contentEnd && position + length > contentEnd && numSegments < maxSegments)
            segments[(size_t) numSegments++] = { end, end, blockOffset + (int) (end - position), true, way.index + ahead + end - position };

        ahead += length;
        blockOffset += length;
        numSamples -= length;
    }
}

void AudioEngine::runPlayback (const TimelineSnapshot& timeline, int blockOffset, int numSamples) noexcept AETHER_NONBLOCKING
{
    const auto clicking = metronomeEnabled.load (std::memory_order_relaxed);

    // The playhead's own way (the metronome isn't behind any effect), and where it gets to.
    if (clicking)
    {
        findSegments (0, blockOffset, numSamples, std::numeric_limits<std::int64_t>::max());

        for (int i = 0; i < numSegments; ++i)
            clickBeats (timeline.tempo, segments[(size_t) i].from, segments[(size_t) i].to, segments[(size_t) i].offset);
    }

    positionSamples = way.positionAt (numSamples);
    jumpedAtEnd = positionSamples != way.positionAt (numSamples - 1) + 1;
    playedSoFar += numSamples;
}

void AudioEngine::stopRecording() noexcept AETHER_NONBLOCKING
{
    recordPending = false;

    if (recordingInto == nullptr)
        return;

    recordingInto = nullptr;
    reportRecordedFrames.store (recordedFrames, std::memory_order_relaxed);
    reportRecording.store (false, std::memory_order_relaxed);
    reportRecordingsCompleted.fetch_add (1, std::memory_order_release);
}

void AudioEngine::monitorInputs (const TimelineSnapshot& timeline, const float* const* inputs, int numInputs,
                                 int numSamples) noexcept AETHER_NONBLOCKING
{
    if (inputs == nullptr)
        return;

    for (const auto& track : timeline.tracks)
    {
        // An armed track that isn't monitoring still shows its input level on its meter.
        if (track.monitorChannel < 0 && track.armedChannel >= 0 && track.armedChannel < numInputs
            && inputs[track.armedChannel] != nullptr)
        {
            const auto other = track.armedStereo && track.armedChannel + 1 < numInputs && inputs[track.armedChannel + 1] != nullptr
                             ? track.armedChannel + 1 : track.armedChannel;
            updatePeak (track.state->peaks[0], blockPeak (inputs[track.armedChannel], numSamples));
            updatePeak (track.state->peaks[1], blockPeak (inputs[other], numSamples));
        }

        const auto first = track.monitorChannel;

        if (first < 0 || first >= numInputs || inputs[first] == nullptr)
            continue;

        const auto second = track.monitorStereo && first + 1 < numInputs && inputs[first + 1] != nullptr ? first + 1 : first;
        auto* left = track.state->input.getWritePointer (0);
        auto* right = track.state->input.getWritePointer (1);

        for (int i = 0; i < numSamples; ++i)
        {
            left[i] += inputs[first][i];
            right[i] += inputs[second][i];
        }
    }
}

void AudioEngine::collectLiveMidi (int numSamples) noexcept AETHER_NONBLOCKING
{
    // Messages from MIDI devices are placed in the block by when they arrived (as if the block
    // covered the last `numSamples` of time), so fast playing keeps its timing; the on-screen
    // keyboard's go at the start.
    numLiveEvents = numLiveRemembered = 0;
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto blockStartMs = now - 1000.0 * numSamples / sampleRate;
    LiveMidiMessage m;

    auto add = [this, numSamples] (const LiveMidiMessage& message, int offset)
    {
        dsp::NoteEvent e;
        if (numLiveEvents < maxLiveEvents && toNoteEvent (message, e))
            liveEvents[(size_t) numLiveEvents++] = { std::clamp (offset, 0, numSamples - 1), e, message };
    };

    while (deviceMidi.tryPop (m))
        add (m, (int) std::lround ((m.timeMs - blockStartMs) * sampleRate / 1000.0));

    while (uiMidi.tryPop (m))
        add (m, 0);

    numPreviewNotes = 0;
    for (PreviewNote p; numPreviewNotes < maxPreviewNotes && previewQueue.tryPop (p);)
        previewNotes[(size_t) numPreviewNotes++] = p;

    // In time order (insertion sort: a handful of messages, no allocation).
    for (int i = 1; i < numLiveEvents; ++i)
        for (int j = i; j > 0 && liveEvents[(size_t) j].offset < liveEvents[(size_t) j - 1].offset; --j)
            std::swap (liveEvents[(size_t) j], liveEvents[(size_t) j - 1]);
}

namespace
{
    /** Whether a track's instrument hears something played live: if the track is played live now,
        or if this lets go of what was held on it when that ended (another track was selected, or
        it was disarmed), so that no note, pedal or pitch bend is left hanging. */
    bool hearsLive (const TrackPlayback& track, const dsp::NoteEvent& e) noexcept AETHER_NONBLOCKING
    {
        using Type = dsp::NoteEvent::Type;
        auto& held = track.state->held;
        auto hears = track.liveInput;

        switch (e.type)
        {
            case Type::noteOn:
                held.keys[e.pitch] = held.keys[e.pitch] || hears;
                break;

            case Type::noteOff:
                hears = hears || held.keys[e.pitch];
                held.keys[e.pitch] = false;
                break;

            case Type::sustain:
                hears = hears || held.pedal;
                held.pedal = hears && e.value >= 0.5f;
                break;

            case Type::pitchBend:
                hears = hears || held.bend;
                held.bend = hears && std::abs (e.value) > 0.01f;   // (not every wheel rests exactly in the middle)
                break;

            case Type::allNotesOff:
            case Type::keysUp:
                hears = hears || std::any_of (held.keys.begin(), held.keys.end(), [] (bool down) { return down; })
                              || (held.pedal && e.type == Type::allNotesOff);
                held.keys = {};
                held.pedal = held.pedal && e.type == Type::keysUp;
                break;

            case Type::modWheel:
            case Type::stopClipNotes:
                break;
        }

        return hears;
    }
}

void AudioEngine::playTracks (const TimelineSnapshot& timeline, int chunkStart, int numSamples) noexcept AETHER_NONBLOCKING
{
    for (const auto& track : timeline.tracks)
    {
        // As far ahead of the playhead as its sound takes to get through the effects.
        Part part;
        part.offset = std::max (0, way.wait - track.lead);
        part.count = way.going ? std::max (0, numSamples - part.offset) : 0;
        part.ahead = (std::int64_t) part.offset - way.wait + track.lead;

        auto& played = track.state->played;
        const auto index = way.index + part.ahead;

        if (part.count > 0)
        {
            if (played.run != run)
            {
                played = {};
                played.run = run;
                played.notesUntil = index;
            }
            else if (index > played.until)
            {
                // Its lead has grown: an effect that listens ahead has just been added.
                played.skipped = index - played.until;
                played.fadeLeft = skipFadeLength();
            }
            else if (index < played.until)
            {
                played.fadeLeft = 0;   // (removed: it goes on where it's heard)
            }
        }

        if (track.instrument != nullptr)
            playInstrument (timeline, track, part, chunkStart, numSamples);
        else if (! track.clips.empty())
            playClips (timeline, track, part);

        if (part.count > 0)
        {
            played.until = index + part.count;
            played.notesUntil = std::max (played.notesUntil, played.until);
        }
    }

    stopClipNotes = false;
    releaseNotes = false;
}

void AudioEngine::playInstrument (const TimelineSnapshot& timeline, const TrackPlayback& track, const Part& part,
                                  int chunkStart, int numSamples) noexcept AETHER_NONBLOCKING
{
    const auto notesUntil = track.state->played.notesUntil;   // up to there, notes have been started already
    int count = 0;
    bool playedLive = false;

    auto add = [this, &count] (const dsp::NoteEvent& e)
    {
        if (count < maxNoteEvents)
            noteEvents[(size_t) count++] = e;
    };

    if (stopClipNotes)
    {
        dsp::NoteEvent e;
        e.type = dsp::NoteEvent::Type::stopClipNotes;
        add (e);
    }

    if (releaseNotes)
    {
        dsp::NoteEvent e;
        e.type = dsp::NoteEvent::Type::allNotesOff;
        add (e);
        e.type = dsp::NoteEvent::Type::pitchBend;   // (back to the middle)
        add (e);
        track.state->held = {};
    }

    // Notes from clips that start in the pieces it plays (`late`: all of them now).
    auto addNotes = [&] (bool late)
    {
        for (int s = 0; s < numSegments; ++s)
        {
            const auto& segment = segments[(size_t) s];

            if (segment.afterJump && segment.index >= notesUntil)
            {
                dsp::NoteEvent e;
                e.type = dsp::NoteEvent::Type::stopClipNotes;
                e.offset = late ? part.offset : segment.offset;
                add (e);
            }

            const auto from = segment.from + std::max<std::int64_t> (0, notesUntil - segment.index);
            auto it = std::lower_bound (track.notes.begin(), track.notes.end(), from,
                                        [] (const NotePlayback& n, std::int64_t position) { return n.start < position; });

            for (; it != track.notes.end() && it->start < segment.to; ++it)
            {
                dsp::NoteEvent e;
                e.type = dsp::NoteEvent::Type::noteOn;
                e.offset = late ? part.offset : segment.offset + (int) (it->start - segment.from);
                e.pitch = it->pitch;
                e.velocity = it->velocity;
                e.fromClip = true;
                e.length = it->length;
                add (e);
            }
        }
    };

    // Notes it passes over, when its lead has just grown, are played a moment late.
    if (const auto missed = way.index + part.ahead - notesUntil; part.count > 0 && missed > 0 && missed <= track.lead)
    {
        findSegments (part.ahead - missed, part.offset, (int) missed, timeline.contentEnd);
        addNotes (true);
    }

    findSegments (part.ahead, part.offset, part.count, timeline.contentEnd);
    addNotes (false);

    // Notes previewed on this track (at the start of the block).
    if (chunkStart == 0)
        for (int i = 0; i < numPreviewNotes; ++i)
        {
            const auto& p = previewNotes[(size_t) i];

            if (p.track == track.idHash)
            {
                dsp::NoteEvent e;
                e.type = p.on ? dsp::NoteEvent::Type::noteOn : dsp::NoteEvent::Type::noteOff;
                e.pitch = p.pitch;
                e.velocity = p.velocity;
                add (e);
            }
        }

    // What's being played live.
    for (int i = 0; i < numLiveEvents; ++i)
    {
        const auto offset = liveEvents[(size_t) i].offset - chunkStart;

        if (offset >= 0 && offset < numSamples && hearsLive (track, liveEvents[(size_t) i].event))
        {
            auto e = liveEvents[(size_t) i].event;
            e.offset = offset;
            add (e);
            playedLive = playedLive || e.type == dsp::NoteEvent::Type::noteOn;
        }
    }

    // In time order (stable, so "stop clip notes" stays before the notes at the same moment).
    for (int i = 1; i < count; ++i)
        for (int j = i; j > 0 && noteEvents[(size_t) j].offset < noteEvents[(size_t) j - 1].offset; --j)
            std::swap (noteEvents[(size_t) j], noteEvents[(size_t) j - 1]);

    // The instrument's settings, with any automation.
    const auto moment = way.momentFor (track.lead);
    const auto* parameters = &track.instrumentParameters;
    bool automated = false;
    for (const auto& lane : track.automation)
    {
        if (lane.kind != AutomationPlayback::Kind::instrument || lane.parameter < 0 || lane.parameter >= dsp::maxEffectParameters)
            continue;

        if (! automated)
        {
            automatedInstrumentParameters = track.instrumentParameters;
            parameters = &automatedInstrumentParameters;
            automated = true;
        }

        automatedInstrumentParameters[(size_t) lane.parameter] = lane.valueAt (moment);
    }

    track.instrument->process (track.state->input.getWritePointer (0), track.state->input.getWritePointer (1),
                               numSamples, *parameters, noteEvents.data(), count, &track.sounds);

    if (! track.midiFades.empty())
        applyMidiFades (track, numSamples, playedLive);
}

void AudioEngine::applyMidiFades (const TrackPlayback& track, int numSamples, bool playedLive) noexcept AETHER_NONBLOCKING
{
    // The level the clips' fades call for, worked out every 16 samples where the transport is,
    // and followed smoothly (about 2 ms). Where the transport isn't playing, full level.
    constexpr int step = 16;
    auto& state = *track.state;
    auto* left = state.input.getWritePointer (0);
    auto* right = state.input.getWritePointer (1);
    const auto smoothing = (float) (1.0 - std::exp (-1.0 / (0.002 * sampleRate)));

    for (int i = 0; i < numSamples; i += step)
    {
        auto target = 1.0f;

        for (int s = 0; s < numSegments; ++s)
        {
            const auto& segment = segments[(size_t) s];

            if (i < segment.offset || i >= segment.offset + (int) (segment.to - segment.from))
                continue;

            const auto level = midiFadeLevel (track.midiFades, segment.from + (i - segment.offset));
            target = level.gain;

            // In the silence after a fade-out: playing live ends it.
            if (level.quietUntil >= 0)
            {
                if (playedLive)
                    state.quietBrokenUntil = level.quietUntil;

                if (state.quietBrokenUntil == level.quietUntil)
                    target = 1.0f;
            }

            break;
        }

        auto gain = state.midiFadeGain;
        for (int j = i; j < std::min (numSamples, i + step); ++j)
        {
            gain += (target - gain) * smoothing;
            left[j] *= gain;
            right[j] *= gain;
        }

        state.midiFadeGain = gain;
    }
}

void AudioEngine::recordMidi (int chunkStart, int recordFrom, int numSamples, std::int64_t recordBase) noexcept AETHER_NONBLOCKING
{
    // Everything played live from the moment recording started, numbered like samples in a recording.
    for (int i = 0; i < numLiveEvents; ++i)
    {
        const auto& live = liveEvents[(size_t) i];
        const auto offset = live.offset - chunkStart;

        if (offset < recordFrom || offset >= numSamples)
            continue;

        RecordedMidiMessage m;
        m.index = recordBase + (offset - recordFrom);
        m.size = live.raw.size;
        std::memcpy (m.data, live.raw.data, sizeof (m.data));
        recordedMidi.tryPush (m);
    }
}

void AudioEngine::rememberLiveMidi (int untilOffset) noexcept AETHER_NONBLOCKING
{
    using Type = dsp::NoteEvent::Type;
    using State = LiveKey::State;

    for (; numLiveRemembered < numLiveEvents && liveEvents[(size_t) numLiveRemembered].offset < untilOffset; ++numLiveRemembered)
    {
        const auto& live = liveEvents[(size_t) numLiveRemembered];
        const auto at = liveClock + live.offset;
        auto& key = liveKeys[live.event.pitch & 127];

        auto change = [at] (LiveKey& k, State from, State to)
        {
            if (k.state == from)
            {
                k.state = to;
                k.endedAt = at;
            }
        };

        auto changeAll = [&] (State from, State to)
        {
            for (auto& k : liveKeys)
                change (k, from, to);
        };

        switch (live.event.type)
        {
            case Type::noteOn:
                key = { State::down, live.event.velocity, at, at };
                break;

            case Type::noteOff:
                change (key, State::down, livePedal ? State::pedalled : State::ended);
                break;

            case Type::sustain:
                livePedal = live.event.value >= 0.5f;
                if (! livePedal)
                    changeAll (State::pedalled, State::ended);
                break;

            case Type::keysUp:
                changeAll (State::down, livePedal ? State::pedalled : State::ended);
                break;

            case Type::allNotesOff:
                livePedal = false;
                changeAll (State::down, State::ended);
                changeAll (State::pedalled, State::ended);
                break;

            case Type::pitchBend:
            case Type::modWheel:
            case Type::stopClipNotes:
                break;
        }
    }
}

void AudioEngine::recordHeldMidi (int startOffset) noexcept AETHER_NONBLOCKING
{
    // A recording starts here. The pedal and the keys that are down, and keys played a moment ago,
    // are recorded with the time they were pressed (before the start): recording::placeMidi then
    // keeps what belongs to it. Otherwise a first note played a little early would be lost.
    rememberLiveMidi (startOffset);
    const auto start = liveClock + startOffset;
    const auto early = (std::int64_t) std::llround (sampleRate * recording::earlySeconds);

    auto push = [this] (std::int64_t index, int status, int data1, int data2)
    {
        recordedMidi.tryPush ({ index, { (std::uint8_t) status, (std::uint8_t) data1, (std::uint8_t) data2 }, 3 });
    };

    auto pushKeys = [&] (LiveKey::State state)
    {
        const auto down = state == LiveKey::State::down;

        for (int pitch = 0; pitch < (int) liveKeys.size(); ++pitch)
        {
            const auto& key = liveKeys[(size_t) pitch];

            if (key.velocity == 0 || key.state != state || (! down && start - key.pressedAt > early))
                continue;

            push (key.pressedAt - start, 0x90, pitch, key.velocity);

            if (! down)
                push (key.endedAt - start, 0x80, pitch, 0);
        }
    };

    pushKeys (LiveKey::State::ended);   // (before the pedal, which would hold them)

    if (livePedal)
        push (-1, 0xb0, 64, 127);

    pushKeys (LiveKey::State::pedalled);
    pushKeys (LiveKey::State::down);
}

void AudioEngine::processChunk (const TimelineSnapshot& timeline, const float* const* inputs, int numInputs,
                                float* const* outputs, int numOutputs, int numSamples, int chunkStart) noexcept AETHER_NONBLOCKING
{
    // Start with the test tone, or silence.
    if (testTone.isSounding())
    {
        testTone.render (outputs, numOutputs, numSamples);
    }
    else
    {
        for (int ch = 0; ch < numOutputs; ++ch)
            if (outputs[ch] != nullptr)
                std::memset (outputs[ch], 0, sizeof (float) * (size_t) numSamples);
    }

    // Only ever write into a record ring the current snapshot holds (and so keeps alive).
    if (recordingInto != nullptr && recordingInto != timeline.recordRing.get())
        stopRecording();

    // A snapshot made for another sample rate (the device has just changed) stays silent until
    // the UI thread sends a matching one.
    const auto mixing = timeline.sampleRate <= 0.0 || timeline.sampleRate == sampleRate;

    if (mixing)
    {
        for (const auto& track : timeline.tracks)
            track.state->input.clear (0, numSamples);

        timeline.master.state->input.clear (0, numSamples);
        monitorInputs (timeline, inputs, numInputs, numSamples);
    }

    // The way the playhead takes from here on. Before it moves, there may be a wait (for the effects
    // that listen ahead) and the count-in.
    way.from = positionSamples;
    way.index = playedSoFar;
    way.going = playing || countingIn;
    way.wait = startWait + (countingIn ? (int) (countInLength() - countInElapsed) : 0);
    way.jumped = jumpedAtEnd;
    way.loopStart = tickToSample (timeline.tempo, timeline.loopStart);
    way.loopEnd = tickToSample (timeline.tempo, timeline.loopEnd);
    way.looping = timeline.loopEnabled && way.loopEnd > way.loopStart;

    auto done = std::min (startWait, numSamples);
    startWait -= done;

    if (countingIn && done < numSamples)
        done += runCountIn (done, numSamples - done);

    if (playing && done < numSamples)
    {
        // Recording starts with playback (after any count-in), at this exact sample.
        if (recordPending && timeline.recordRing != nullptr)
        {
            recordPending = false;
            recordingInto = timeline.recordRing.get();
            recordedFrames = 0;
            reportRecordStart.store (positionSamples, std::memory_order_relaxed);
            reportRecordedFrames.store (0, std::memory_order_relaxed);
            reportRecording.store (true, std::memory_order_release);
            recordHeldMidi (chunkStart + done);
        }

        // Record continuously (also across loop jumps: the file is one long take).
        if (recordingInto != nullptr)
        {
            recordMidi (chunkStart, done, numSamples, recordedFrames);

            std::array<const float*, maxInputChannels> from {};
            const auto count = std::min (numInputs, maxInputChannels);

            for (int ch = 0; ch < count; ++ch)
                from[(size_t) ch] = inputs != nullptr && inputs[ch] != nullptr ? inputs[ch] + done : nullptr;

            recordingInto->push (from.data(), count, numSamples - done);
            recordedFrames += numSamples - done;
            reportRecordedFrames.store (recordedFrames, std::memory_order_relaxed);
        }

        runPlayback (timeline, done, numSamples - done);
    }

    if (mixing)
    {
        playTracks (timeline, chunkStart, numSamples);
        mixChannels (timeline, outputs, numOutputs, numSamples);
    }
    else
    {
        ++run;   // (the tracks start afresh then)
    }

    // The metronome goes straight to the speakers (not through the master's effects).
    if (metronome.isSounding())
        metronome.render (outputs, numOutputs, numSamples, metronomeGain.load (std::memory_order_relaxed));
}

void AudioEngine::process (const float* const* inputs, int numInputs,
                           float* const* outputs, int numOutputs,
                           int numSamples) noexcept AETHER_NONBLOCKING
{
    const juce::ScopedNoDenormals noDenormals;   // very quiet echo tails would otherwise be slow to process

    const auto& timeline = timelineExchange.acquire();
    handleCommands (timeline);
    collectLiveMidi (numSamples);

    // Measure the inputs (e.g. the microphone) so the UI can show they are working.
    for (int ch = 0; ch < std::min (numInputs, numMeteredChannels); ++ch)
        if (inputs != nullptr && inputs[ch] != nullptr)
            updatePeak (inputPeaks[(size_t) ch], blockPeak (inputs[ch], numSamples));

    testTone.setActive (testToneRequested.load (std::memory_order_relaxed));

    // Outputs beyond the ones Aether uses are kept silent.
    const auto usedOutputs = std::min (numOutputs, maxOutputChannels);

    for (int ch = usedOutputs; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            std::memset (outputs[ch], 0, sizeof (float) * (size_t) numSamples);

    // Work through the block in pieces the mixer's buffers can hold.
    std::array<float*, maxOutputChannels> chunkOutputs {};
    std::array<const float*, maxInputChannels> chunkInputs {};
    const auto usedInputs = inputs != nullptr ? std::min (numInputs, maxInputChannels) : 0;

    for (int start = 0; start < numSamples; start += mixChunkSize)
    {
        const auto length = std::min (mixChunkSize, numSamples - start);

        for (int ch = 0; ch < usedOutputs; ++ch)
            chunkOutputs[(size_t) ch] = outputs[ch] != nullptr ? outputs[ch] + start : nullptr;

        for (int ch = 0; ch < usedInputs; ++ch)
            chunkInputs[(size_t) ch] = inputs[ch] != nullptr ? inputs[ch] + start : nullptr;

        processChunk (timeline, chunkInputs.data(), usedInputs, chunkOutputs.data(), usedOutputs, length, start);
    }

    rememberLiveMidi (numSamples);
    liveClock += numSamples;

    // A latency measurement replaces the output while it runs.
    const auto& probe = probeExchange.acquire();
    if (probe.capture != nullptr && ! probe.capture->finished.load (std::memory_order_relaxed))
        probe.capture->process (inputs, numInputs, outputs, numOutputs, numSamples);

    reportPlaying.store (playing, std::memory_order_relaxed);
    reportCountingIn.store (countingIn, std::memory_order_relaxed);
    reportTick.store (sampleToTick (timeline.tempo, positionSamples), std::memory_order_relaxed);

    // Measure the outputs.
    for (int ch = 0; ch < std::min (numOutputs, numMeteredChannels); ++ch)
        if (outputs[ch] != nullptr)
            updatePeak (outputPeaks[(size_t) ch], blockPeak (outputs[ch], numSamples));
}

void AudioEngine::updatePeak (std::atomic<float>& meter, float value) noexcept AETHER_NONBLOCKING
{
    // Keep the highest value until the UI collects it. Lock-free compare-and-swap loop.
    auto previous = meter.load (std::memory_order_relaxed);

    while (value > previous && ! meter.compare_exchange_weak (previous, value, std::memory_order_relaxed))
    {
    }
}

float AudioEngine::takePeak (std::array<std::atomic<float>, numMeteredChannels>& meters, int channel) noexcept
{
    if (channel < 0 || channel >= numMeteredChannels)
        return 0.0f;

    return meters[(size_t) channel].exchange (0.0f, std::memory_order_relaxed);
}

float AudioEngine::takeOutputPeak (int channel) noexcept   { return takePeak (outputPeaks, channel); }
float AudioEngine::takeInputPeak (int channel) noexcept    { return takePeak (inputPeaks, channel); }

//==============================================================================
void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    deviceStopped.store (false, std::memory_order_relaxed);

    if (device != nullptr)
        prepare (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
}

void AudioEngine::audioDeviceStopped()
{
    // JUCE makes sure that process() isn't running now, nor until a device starts again.
    deviceStopped.store (true, std::memory_order_relaxed);

    if (recordingInto == nullptr && ! recordPending)
        return;

    // A recording can't go on: from here there's a gap, and what comes next may be another
    // microphone, or run at another speed. It ends here, and what it has is kept (see Recorder).
    reportInterruptions.fetch_add (1, std::memory_order_relaxed);
    stopRecording();
    stopClipNotes = stopClipNotes || playing;
    playing = false;
    countingIn = false;
    startWait = 0;
    reportPlaying.store (false, std::memory_order_relaxed);
    reportCountingIn.store (false, std::memory_order_relaxed);
}

void AudioEngine::audioDeviceIOCallbackWithContext (const float* const* inputChannelData, int numInputs,
                                                    float* const* outputChannelData, int numOutputs,
                                                    int numSamples,
                                                    const juce::AudioIODeviceCallbackContext&)
{
    process (inputChannelData, numInputs, outputChannelData, numOutputs, numSamples);
}

} // namespace aether
