// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "TimelineSync.h"

#include <algorithm>
#include <cmath>

#include "DrumSoundCache.h"
#include "dsp/Sampler.h"
#include "SamplerLibrary.h"
#include "MixerRouting.h"
#include "dsp/DrumKit.h"
#include "io/AudioImport.h"
#include "model/ClipEdits.h"
#include "model/MidiClips.h"
#include "model/Automation.h"
#include "model/Mixer.h"
#include "model/Scales.h"
#include "model/TimelineEdits.h"
#include "model/Warp.h"

namespace aether
{

namespace
{

    void addInserts (TrackPlayback& channel, const Project& project, const juce::String& channelId,
                     double sampleRate, MixerResources& resources, juce::StringArray* insertIds = nullptr)
    {
        for (const auto& insert : mixer::insertsOf (project, channelId))
        {
            const auto typeId = insert[ids::type].toString();
            const auto* type = dsp::findEffectType (typeId);

            if (type == nullptr)
                continue;   // an effect this version doesn't know: skipped (and kept in the file)

            const auto insertId = insert[ids::id].toString();
            InsertPlayback playback;
            playback.effect = resources.effect (insertId, typeId, sampleRate);
            playback.bypassed = (bool) insert[ids::bypass];
            playback.state = resources.insertState (insertId, ! playback.bypassed, sampleRate);

            for (size_t i = 0; i < type->parameters.size() && i < playback.parameters.size(); ++i)
                playback.parameters[i] = mixer::getInsertParameter (insert, type->parameters[i].id);

            if (playback.effect != nullptr)
            {
                playback.latency = playback.effect->getLatencySamples();

                if (playback.latency > 0)
                    playback.dry = resources.delay ("insert:" + insertId, playback.latency, sampleRate);

                channel.lead += playback.latency;
                channel.inserts.push_back (std::move (playback));
                if (insertIds != nullptr)
                    insertIds->add (insert[ids::id].toString());
            }
        }
    }

    /** The track's lanes with points, pointed at its sends, effects and instrument. */
    void addAutomation (TrackPlayback& channel, const Project& project, const TimelineSnapshot& snapshot, const Track& track,
                        double sampleRate, const juce::StringArray& sendIds, const juce::StringArray& insertIds)
    {
        using Kind = automation::Target::Kind;
        const auto trackId = track.getId();

        for (const auto& lane : automation::lanesOf (project, trackId))
        {
            const auto target = automation::Target::fromString (lane[ids::setting].toString());
            const auto range = automation::rangeOf (project, trackId, target);
            const auto points = automation::pointsOf (lane);

            if (! range || points.empty())
                continue;

            AutomationPlayback playback;
            playback.range = *range;

            switch (target.kind)
            {
                case Kind::volume:   playback.kind = AutomationPlayback::Kind::volume; break;
                case Kind::pan:      playback.kind = AutomationPlayback::Kind::pan; break;
                case Kind::mute:     playback.kind = AutomationPlayback::Kind::mute; break;
                case Kind::send:     playback.kind = AutomationPlayback::Kind::send; playback.index = sendIds.indexOf (target.objectId); break;
                case Kind::effectOn: playback.kind = AutomationPlayback::Kind::effectOn; playback.index = insertIds.indexOf (target.objectId); break;

                case Kind::effect:
                {
                    playback.kind = AutomationPlayback::Kind::effect;
                    playback.index = insertIds.indexOf (target.objectId);
                    const auto* type = dsp::findEffectType (mixer::findInsert (project, target.objectId)[ids::type].toString());
                    for (size_t i = 0; type != nullptr && i < type->parameters.size(); ++i)
                        if (type->parameters[i].id.toString() == target.parameterId)
                            playback.parameter = (int) i;
                    break;
                }

                case Kind::instrument:
                {
                    playback.kind = AutomationPlayback::Kind::instrument;
                    playback.index = 0;
                    const auto* type = dsp::findEffectType (midi::instrumentOf (project, trackId)[ids::type].toString());
                    for (size_t i = 0; type != nullptr && i < type->parameters.size(); ++i)
                        if (type->parameters[i].id.toString() == target.parameterId)
                            playback.parameter = (int) i;
                    break;
                }

                case Kind::none:
                    continue;
            }

            // A send or effect that isn't playing (e.g. a send to a bus that would make a loop).
            if (playback.index < 0 && target.kind != Kind::volume && target.kind != Kind::pan && target.kind != Kind::mute)
                continue;

            if ((target.kind == Kind::effect || target.kind == Kind::instrument) && playback.parameter < 0)
                continue;

            playback.points.reserve (points.size());
            for (const auto& p : points)
                playback.points.push_back ({ (std::int64_t) std::llround (snapshot.tempo.ticksToSeconds (p.tick) * sampleRate),
                                             range->toPosition (p.value), p.bend });

            channel.automation.push_back (std::move (playback));
        }
    }

    /** One clip of a track, while how to play it is worked out. */
    struct ClipPiece
    {
        Clip clip;
        std::shared_ptr<const AudioData> audio;
        std::int64_t start = 0;            // on the timeline, in engine samples
        std::optional<StretchJob> job;     // if it must be stretched
        std::int64_t length = 0;           // how long it plays (if stretched)
    };

    /** A clip that plays its recording as it is. */
    ClipPlayback playbackOf (const ClipPiece& piece, double sampleRate)
    {
        // Everything in samples at the engine's rate.
        const auto& clip = piece.clip;
        const auto ratio = sampleRate / clip.getSourceRate();
        auto toEngine = [ratio] (juce::int64 sourceSamples) { return (std::int64_t) std::llround ((double) sourceSamples * ratio); };

        ClipPlayback c;
        c.audio = piece.audio.get();
        c.start = piece.start;
        c.duration = std::max<std::int64_t> (1, toEngine (clip.getDuration()));
        c.offset = std::clamp<std::int64_t> (toEngine (clip.getOffset()), 0, piece.audio->samples.getNumSamples() - 1);
        c.contentLength = std::max<std::int64_t> (1, toEngine (clip.getContentLength()));
        c.phase = toEngine (clip.getPhase()) % c.contentLength;
        c.loop = clip.isLooping();
        c.gain = std::pow (10.0f, (float) clip.getGainDb() / 20.0f);
        c.fadeIn = toEngine (clip.getFadeIn());
        c.fadeOut = toEngine (clip.getFadeOut());
        c.fadeInCurve = clip.getFadeInCurve();
        c.fadeOutCurve = clip.getFadeOutCurve();
        return c;
    }

    /** A clip that plays part of a stretched copy: from `from` in it, for `length` samples. */
    ClipPlayback playbackOf (const ClipPiece& piece, const AudioData& stretched, std::int64_t from, std::int64_t length,
                             const TempoMap& tempo, double sampleRate)
    {
        const auto& clip = piece.clip;
        const warp::ClipTiming timing (clip);
        const auto startSeconds = clip.getStartSeconds (tempo);
        const auto outputAt = [&] (double played)
        {
            return (std::int64_t) std::llround ((tempo.ticksToSeconds ((Tick) std::llround (timing.tickAt (tempo, played))) - startSeconds) * sampleRate);
        };

        ClipPlayback c;
        c.audio = &stretched;
        c.start = piece.start;
        c.duration = std::clamp<std::int64_t> (length, 1, std::max<std::int64_t> (1, stretched.samples.getNumSamples() - from));
        c.offset = from;
        c.contentLength = c.duration;
        c.gain = std::pow (10.0f, (float) clip.getGainDb() / 20.0f);
        c.fadeIn = std::clamp<std::int64_t> (outputAt ((double) clip.getFadeIn()), 0, c.duration);
        c.fadeOut = std::clamp<std::int64_t> (c.duration - outputAt ((double) (clip.getDuration() - clip.getFadeOut())), 0, c.duration);
        c.fadeInCurve = clip.getFadeInCurve();
        c.fadeOutCurve = clip.getFadeOutCurve();
        return c;
    }

    void addClips (TrackPlayback& playback, TimelineSnapshot& snapshot, const Track& track, double sampleRate,
                   const AudioResolver& resolver, const StretchResolver& stretcher)
    {
        const auto& tempo = snapshot.tempo;
        std::vector<ClipPiece> pieces;

        for (const auto& clip : clips::clipsOnTrack (track.getState()))
        {
            ClipPiece piece { clip, resolver (clip.getFile()), 0, std::nullopt, 0 };

            if (piece.audio == nullptr || piece.audio->sampleRate != sampleRate || piece.audio->samples.getNumSamples() == 0)
                continue;   // not loaded yet (or missing): silent for now

            piece.start = (std::int64_t) std::llround (clip.getStartSeconds (tempo) * sampleRate);

            // Following the tempo (or transposed): it plays a stretched copy.
            if (stretcher && warp::needsStretching (clip, tempo))
            {
                piece.job = StretchJob::make (clip, tempo, piece.audio);
                piece.length = piece.job->outputLength;
            }

            pieces.push_back (std::move (piece));
        }

        std::stable_sort (pieces.begin(), pieces.end(), [] (const auto& a, const auto& b) { return a.start < b.start; });

        // Stretched clips that carry on where the one before stops (a recording cut in two) are
        // stretched together, so the cut can't be heard. Up to about a minute at a time: a longer
        // one would take a while to make again after each change.
        std::vector<int> runOf (pieces.size(), -1);   // which stretched copy each clip plays (-1: none)
        int runs = 0;

        for (size_t i = 0; i < pieces.size();)
        {
            if (! pieces[i].job)
            {
                playback.clips.push_back (playbackOf (pieces[i], sampleRate));
                snapshot.keepAlive.push_back (pieces[i].audio);
                ++i;
                continue;
            }

            auto job = *pieces[i].job;
            auto end = i + 1;

            while (end < pieces.size() && pieces[end].job && job.outputLength < (std::int64_t) (60.0 * sampleRate)
                   && job.append (*pieces[end].job, pieces[end].start - pieces[i].start))
            {
                pieces[end - 1].length = pieces[end].start - pieces[end - 1].start;   // no gap from rounding
                ++end;
            }

            const auto stretched = stretcher (job);
            const auto usable = stretched.audio != nullptr && stretched.audio->sampleRate == sampleRate;

            for (auto k = i; k < end; ++k)
            {
                auto& piece = pieces[k];
                auto from = stretched.offset + piece.start - pieces[i].start, length = piece.length;

                if (stretched.earlier != nullptr)
                {
                    // An earlier copy, while the right one is made: from where it plays the same
                    // moment of the recording.
                    const auto& map = stretched.earlier->map;
                    const auto at = (std::int64_t) std::llround (dsp::timestretch::outputAt (map, piece.job->map.front().input));
                    from = stretched.offset + at;
                    length = at < 0 ? 0 : std::min (length, stretched.earlier->outputLength - at);
                }

                if (usable && length > 0 && from >= 0 && from < stretched.audio->samples.getNumSamples())
                {
                    runOf[k] = runs;
                    playback.clips.push_back (playbackOf (piece, *stretched.audio, from, length, tempo, sampleRate));
                    snapshot.keepAlive.push_back (stretched.audio);
                }
                else
                {
                    playback.clips.push_back (playbackOf (piece, sampleRate));
                }

                snapshot.keepAlive.push_back (piece.audio);
            }

            ++runs;
            i = end;
        }

        // Where a recording carries on from one clip into the next, but not in the same copy (one
        // is stretched and the other isn't, or differently): a very short crossfade, no click.
        const auto shortFade = (std::int64_t) (0.005 * sampleRate);

        for (size_t i = 0; i < pieces.size(); ++i)
        {
            auto& left = playback.clips[i];

            if (left.fadeOut > 0 || left.duration < 4 * shortFade)
                continue;

            if (i + 1 < pieces.size())
            {
                if (runOf[i] == runOf[i + 1] && std::abs (left.start + left.duration - playback.clips[i + 1].start) <= 1)
                    continue;   // the same copy carries on

                auto& right = playback.clips[i + 1];
                const auto jobOf = [&] (const ClipPiece& p) { return p.job ? *p.job : StretchJob::make (p.clip, tempo, p.audio); };

                if ((runOf[i] >= 0 || runOf[i + 1] >= 0) && right.fadeIn == 0 && right.duration >= 4 * shortFade
                    && std::abs (left.start + left.duration - right.start) <= 1
                    && (left.loop || left.offset + left.duration + shortFade <= left.audio->samples.getNumSamples())
                    && jobOf (pieces[i]).continuesInto (jobOf (pieces[i + 1]), pieces[i + 1].start - pieces[i].start))
                {
                    left.duration += shortFade;
                    left.fadeOut = right.fadeIn = shortFade;
                    left.fadeOutCurve = right.fadeInCurve = FadeCurve::linear;
                    continue;
                }
            }

            // Stretching spreads each sound a little: without a fade, a drum hit just after a
            // stretched clip's end would be heard as a tick there.
            if (runOf[i] >= 0)
            {
                left.fadeOut = shortFade;
                left.fadeOutCurve = FadeCurve::linear;
            }
        }
    }
}

namespace
{
    void addMidi (TrackPlayback& channel, const Project& project, const TimelineSnapshot& snapshot, const Track& track,
                  double sampleRate, MixerResources& resources, const juce::String& focusedTrackId, const AudioResolver& resolver,
                  const juce::File& projectFolder)
    {
        // The instrument, with its settings.
        const auto instrument = midi::instrumentOf (project, track.getId());
        const auto typeId = instrument[ids::type].toString();

        if (const auto* type = dsp::findEffectType (typeId))
        {
            channel.instrument = resources.instrument (instrument[ids::id].toString(), typeId, sampleRate);

            for (size_t i = 0; i < type->parameters.size() && i < channel.instrumentParameters.size(); ++i)
                channel.instrumentParameters[i] = mixer::getInsertParameter (instrument, type->parameters[i].id);
        }

        // A drum kit's sounds: built in (rendered at the engine's rate), or files in the project
        // (decoded by the audio file cache; until they're ready, those pads are silent).
        if (typeId == dsp::drumkit::typeId)
        {
            for (int pad = 0; pad < dsp::drums::numPads; ++pad)
            {
                const auto reference = instrument[dsp::drumkit::soundProperty (pad)].toString();
                std::shared_ptr<const AudioData> data;

                if (dsp::drumkit::isBuiltIn (reference))
                    data = builtInDrumSound (dsp::drumkit::builtInId (reference), sampleRate);
                else if (reference.isNotEmpty() && resolver)
                    data = resolver (reference);

                if (data != nullptr && data->samples.getNumSamples() > 1)
                {
                    channel.soundData[(size_t) pad] = data;
                    channel.sounds.sounds[(size_t) pad] = &data->samples;
                }
            }
        }

        // A sampler's recordings: built-in drum sounds rendered at the engine's rate, files from the
        // audio file cache (zones whose audio isn't loaded yet are left out until it is).
        if (typeId == dsp::sampler::typeId)
        {
            const auto sound = samplersound::of (project, track.getId());
            const auto regions = samplerlibrary::regionsOf (sound, samplersound::rootKeyOf (project, track.getId()), projectFolder);

            for (const auto& r : regions)
            {
                std::shared_ptr<const AudioData> data;

                if (r.sample.startsWith ("drum:"))
                    data = builtInDrumSound (r.sample.substring (5), sampleRate);
                else if (resolver)
                    data = resolver (r.sample);

                channel.sampleAudio.push_back (data);
            }

            channel.sampleMap = resources.sampleMap (instrument[ids::id].toString(), samplerlibrary::buildMap (regions, channel.sampleAudio));
            channel.sounds.map = channel.sampleMap.get();
        }

        // Every note, in samples (worked out through the tempo map, so notes follow tempo changes).
        auto toSample = [&snapshot, sampleRate] (Tick tick) { return (std::int64_t) std::llround (snapshot.tempo.ticksToSeconds (tick) * sampleRate); };

        for (const auto& clip : clips::clipsOnTrack (track.getState()))
        {
            if (! clip.isMidi())
                continue;

            for (const auto& n : midi::audibleNotes (clip))
            {
                const auto start = clip.getStart() + n.start;
                const auto from = toSample (start);
                channel.notes.push_back ({ from, std::max<std::int64_t> (1, toSample (start + n.length) - from),
                                           (std::uint8_t) n.pitch, (std::uint8_t) n.velocity });
            }
        }

        std::sort (channel.notes.begin(), channel.notes.end(),
                   [] (const NotePlayback& a, const NotePlayback& b) { return a.start < b.start; });

        // The clips' fades (only if one of them has any), and how long it stays silent after each
        // fade-out: until the next clip starts, at most a few seconds.
        {
            std::vector<MidiFadePlayback> fades;
            bool anyFade = false;

            for (const auto& clip : clips::clipsOnTrack (track.getState()))
            {
                if (! clip.isMidi())
                    continue;

                const auto length = clip.getLengthTicks();
                const auto fadeIn = std::clamp<Tick> ((Tick) clip.getFadeIn(), 0, length);
                const auto fadeOut = std::clamp<Tick> ((Tick) clip.getFadeOut(), 0, length - fadeIn);
                const auto end = clip.getStart() + length;

                MidiFadePlayback f;
                f.start = toSample (clip.getStart());
                f.end = toSample (end);
                f.fadeIn = fadeIn > 0 ? std::max<std::int64_t> (1, toSample (clip.getStart() + fadeIn) - f.start) : 0;
                f.fadeOut = fadeOut > 0 ? std::max<std::int64_t> (1, f.end - toSample (end - fadeOut)) : 0;
                f.fadeInCurve = clip.getFadeInCurve();
                f.fadeOutCurve = clip.getFadeOutCurve();
                fades.push_back (f);
                anyFade = anyFade || fadeIn > 0 || fadeOut > 0;
            }

            if (anyFade)
            {
                std::sort (fades.begin(), fades.end(), [] (const auto& a, const auto& b) { return a.start < b.start; });
                const auto longest = (std::int64_t) (MidiFadePlayback::quietSeconds * sampleRate);

                for (auto& f : fades)
                {
                    f.quietUntil = f.end + longest;
                    for (const auto& other : fades)
                        if (other.start >= f.end)
                            f.quietUntil = std::min (f.quietUntil, other.start);
                }

                channel.midiFades = std::move (fades);
            }
        }

        // What's played on a MIDI keyboard goes to armed or monitoring MIDI tracks, and to the
        // selected one (so you can just select a track and play).
        channel.liveInput = track.isArmed() || track.isMonitoring() || track.getId() == focusedTrackId;
        channel.idHash = AudioEngine::hashTrackId (track.getId());
    }
}

namespace
{
    /** The ids of a channel in the snapshot and of its sends (in the snapshot's order). */
    struct ChannelIds
    {
        juce::String channel;
        juce::StringArray sends;
    };

    /** Works out how far ahead each channel plays, so that everything is heard at its own time
        whatever effects it goes through (docs/ARCHITECTURE.md, "Staying in time"). So far each
        channel's `lead` is that of its own effects. */
    void keepInTime (TimelineSnapshot& snapshot, const std::vector<ChannelIds>& ids, MixerResources& resources)
    {
        const auto leadOf = [&snapshot] (int destination)
        {
            return destination >= 0 ? snapshot.tracks[(size_t) destination].lead : snapshot.master.lead;
        };

        snapshot.longestLead = snapshot.master.lead;

        // Backwards: what a channel plays into comes after it in the list.
        for (auto i = snapshot.tracks.size(); i-- > 0;)
        {
            auto& channel = snapshot.tracks[i];
            channel.mixLead = leadOf (channel.destination);

            for (const auto& send : channel.sends)
                channel.mixLead = std::max (channel.mixLead, leadOf (send.destination));

            channel.lead += channel.mixLead;
            snapshot.longestLead = std::max (snapshot.longestLead, channel.lead);

            // Where it plays into something with less of a lead than the rest, it's held back.
            channel.outputDelay = channel.mixLead - leadOf (channel.destination);

            if (channel.outputDelay > 0)
                channel.outputLine = resources.delay ("output:" + ids[i].channel, channel.outputDelay, snapshot.sampleRate);

            for (size_t s = 0; s < channel.sends.size(); ++s)
            {
                auto& send = channel.sends[s];
                send.delay = channel.mixLead - leadOf (send.destination);

                if (send.delay > 0)
                    send.line = resources.delay ("send:" + ids[i].sends[(int) s], send.delay, snapshot.sampleRate);
            }
        }
    }
}

std::unique_ptr<TimelineSnapshot> buildTimelineSnapshot (const Project& project, double sampleRate, const AudioResolver& resolver,
                                                         MixerResources* resources, const juce::String& focusedTrackId,
                                                         const PartLoop& partLoop, const juce::File& projectFolder,
                                                         const StretchResolver& stretcher)
{
    auto snapshot = std::make_unique<TimelineSnapshot>();
    snapshot->tempo = timeline::buildTempoMap (project);

    const auto loop = timeline::getLoop (project);
    const auto looping = partLoop.isActive() && project.findTrack (partLoop.trackId).isValid();
    snapshot->loopEnabled = looping || loop.enabled;
    snapshot->loopStart = looping ? partLoop.start : loop.start;
    snapshot->loopEnd = looping ? partLoop.end : loop.end;
    snapshot->sampleRate = sampleRate;
    snapshot->songKey = juce::jlimit (0, 11, (int) project.getState()[ids::songKey]);
    snapshot->songScale = scales::find (project.getState()[ids::scale].toString()).notes;

    // Playing one part on its own: that track is heard as if it were the only one soloed, the
    // others not. (The part being played is heard even if its track is muted.)
    const auto alone = looping && partLoop.onlyThisTrack;

    if (sampleRate <= 0.0)
        return snapshot;

    MixerResources temporary;
    auto& res = resources != nullptr ? *resources : temporary;
    res.beginBuild();

    // The mixer's connections: each track's output, then its sends. The master is number n.
    const auto n = project.getNumTracks();
    std::vector<routing::Connection> connections;
    std::vector<size_t> outputConnection ((size_t) n);
    std::vector<bool> soloed ((size_t) n);

    struct SendInfo { int track; juce::ValueTree node; size_t connection; };
    std::vector<SendInfo> sends;

    auto busIndex = [&project] (const juce::String& id, int self)
    {
        const auto index = project.indexOfTrack (id);
        return index >= 0 && index != self && project.getTrack (index).isBus() ? index : -1;
    };

    for (int t = 0; t < n; ++t)
    {
        const auto track = project.getTrack (t);
        soloed[(size_t) t] = alone ? track.getId() == partLoop.trackId : track.isSoloed();

        const auto output = busIndex (track.getOutput(), t);
        outputConnection[(size_t) t] = connections.size();
        connections.push_back ({ t, output >= 0 ? output : n });

        for (const auto& send : mixer::sendsOf (project, track.getId()))
        {
            const auto target = busIndex (send[ids::target].toString(), t);

            if (target >= 0)
            {
                sends.push_back ({ t, send, connections.size() });
                connections.push_back ({ t, target });
            }
        }
    }

    const auto routes = routing::compute (n, connections, soloed);

    std::vector<int> position ((size_t) n, -1);
    for (size_t i = 0; i < routes.order.size(); ++i)
        position[(size_t) routes.order[i]] = (int) i;

    snapshot->tracks.reserve ((size_t) n);
    std::vector<ChannelIds> channelIds;

    for (const auto t : routes.order)
    {
        const auto track = project.getTrack (t);
        TrackPlayback channel (res.channel (track.getId()));

        const auto volume = mixer::dbToGain (track.getVolumeDb());
        const auto [left, right] = panGains (track.getPan());
        channel.leftGain = volume * left;
        channel.rightGain = volume * right;
        channel.volumeDb = (float) track.getVolumeDb();
        channel.pan = (float) track.getPan();
        channel.muteFixed = looping && track.getId() == partLoop.trackId;
        channel.muteGain = track.isMuted() && ! channel.muteFixed ? 0.0f : 1.0f;

        const auto out = outputConnection[(size_t) t];
        const auto to = connections[out].to;
        channel.destination = routes.kept[out] && to != n ? position[(size_t) to] : -1;
        channel.outputGain = routes.audible[out] ? 1.0f : 0.0f;

        juce::StringArray sendIds, insertIds;

        for (const auto& send : sends)
        {
            if (send.track != t || ! routes.kept[send.connection])
                continue;

            SendPlayback playback;
            playback.destination = position[(size_t) connections[send.connection].to];
            playback.audible = routes.audible[send.connection];
            playback.gain = playback.audible ? mixer::dbToGain ((double) send.node[ids::level]) : 0.0f;
            sendIds.add (send.node[ids::id].toString());
            playback.preFader = (bool) send.node[ids::preFader];
            playback.state = res.send (send.node[ids::id].toString());
            channel.sends.push_back (std::move (playback));
        }

        addInserts (channel, project, track.getId(), sampleRate, res, &insertIds);

        if (track.getKind() == TrackKind::audio && track.isMonitoring() && track.getInputChannel() >= 0)
        {
            channel.monitorChannel = track.getInputChannel();
            channel.monitorStereo = track.isInputStereo();
        }

        if (track.getKind() == TrackKind::audio && track.isArmed() && track.getInputChannel() >= 0)
        {
            channel.armedChannel = track.getInputChannel();
            channel.armedStereo = track.isInputStereo();
        }

        if (track.getKind() == TrackKind::audio && resolver)
            addClips (channel, *snapshot, track, sampleRate, resolver, stretcher);

        if (track.getKind() == TrackKind::midi)
            addMidi (channel, project, *snapshot, track, sampleRate, res, focusedTrackId, resolver, projectFolder);

        addAutomation (channel, project, *snapshot, track, sampleRate, sendIds, insertIds);

        snapshot->tracks.push_back (std::move (channel));
        channelIds.push_back ({ track.getId(), sendIds });
    }

    snapshot->master = TrackPlayback (res.channel (mixer::masterId));
    const auto masterVolume = mixer::dbToGain (mixer::getVolumeDb (project, mixer::masterId));
    snapshot->master.leftGain = snapshot->master.rightGain = masterVolume;
    addInserts (snapshot->master, project, mixer::masterId, sampleRate, res);

    keepInTime (*snapshot, channelIds, res);

    res.endBuild();
    return snapshot;
}

//==============================================================================
TimelineSync::TimelineSync (Project& projectToFollow, AudioEngine& engineToUpdate, AudioFileCache& audioCache,
                            std::function<ProjectLocation()> projectLocation)
    : project (projectToFollow), engine (engineToUpdate), cache (audioCache),
      location (std::move (projectLocation)), state (projectToFollow.getState())
{
    state.addListener (this);
    cache.addChangeListener (this);
    stretchCache.addChangeListener (this);

    if (engine.getCurrentSampleRate() > 0.0)
        cache.setTargetSampleRate (engine.getCurrentSampleRate());

    update();
    engine.locate (0);
    startTimerHz (10);
}

TimelineSync::~TimelineSync()
{
    stopTimer();
    stretchCache.removeChangeListener (this);
    cache.removeChangeListener (this);
    state.removeListener (this);
    engine.stop();
    engine.setTimeline (std::make_unique<TimelineSnapshot>());
}

void TimelineSync::timerCallback()
{
    // If the sound card's sample rate changed, the audio needs converting again.
    const auto rate = engine.getCurrentSampleRate();

    if (rate > 0.0 && rate != cache.getTargetSampleRate())
    {
        cache.setTargetSampleRate (rate);
        update();
    }

    engine.collectGarbage();

    if (++timerTicks % 50 == 0)   // every 5 seconds
        releaseUnusedAudio (juce::Time::getMillisecondCounterHiRes() * 0.001);
}

void TimelineSync::update()
{
    cancelPendingUpdate();   // this is it

    // Rebuilding is cheap (small lists, no audio is copied), so it's done after every edit:
    // dragging a clip or a tempo point updates the sound immediately.
    const auto where = location();
    std::set<juce::String> requested;
    AudioResolver resolver = [this, where, &requested] (const juce::String& relativePath)
    {
        const auto file = resolveClipFile (where, relativePath);
        requested.insert (file.getFullPathName());
        return cache.getAudio (file);
    };

    std::set<juce::String> stretches;
    StretchResolver stretcher = [this, &stretches] (const StretchJob& job)
    {
        stretches.insert (job.key);
        auto stretched = stretchCache.get (job);
        if (stretched.earlier != nullptr)
            stretches.insert (stretched.earlier->key);   // (still playing: don't forget it yet)
        return stretched;
    };

    auto snapshot = buildTimelineSnapshot (project, cache.getTargetSampleRate(), resolver, &mixerResources, focusedTrack, partLoop,
                                           where.getFolder(), stretcher);
    snapshot->recordRing = recordRing;
    engine.setTimeline (std::move (snapshot));

    const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    for (const auto& path : requested)
        filesLastUsed[path] = now;
    filesInUse = std::move (requested);

    for (const auto& key : stretches)
        stretchesLastUsed[key] = now;
    stretchesInUse = std::move (stretches);
}

void TimelineSync::releaseUnusedAudio (double now, double graceSeconds)
{
    // Kept: what the engine uses now, and what it used a moment ago (so going back and forth
    // between two instruments doesn't load them again each time).
    std::set<juce::String> keep = filesInUse;

    for (auto it = filesLastUsed.begin(); it != filesLastUsed.end();)
    {
        if (now - it->second < graceSeconds)
        {
            keep.insert (it->first);
            ++it;
        }
        else
        {
            it = filesLastUsed.erase (it);
        }
    }

    cache.keepOnly (keep);

    // The same for stretched clips (a moment ago: e.g. before an undo).
    std::set<juce::String> keepStretches = stretchesInUse;

    for (auto it = stretchesLastUsed.begin(); it != stretchesLastUsed.end();)
    {
        if (now - it->second < graceSeconds)
        {
            keepStretches.insert (it->first);
            ++it;
        }
        else
        {
            it = stretchesLastUsed.erase (it);
        }
    }

    stretchCache.keepOnly (keepStretches);
}

} // namespace aether
