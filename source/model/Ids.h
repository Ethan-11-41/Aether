// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <juce_data_structures/juce_data_structures.h>

/** Names of the nodes and properties in Aether's project tree.

    These names are written into project files, so they must NEVER be renamed: doing so would
    break every saved project. To change the structure, add a new name and write a format
    upgrade step (see docs/FILE_FORMAT.md).
*/
namespace aether::ids
{
    // Node types
    inline const juce::Identifier Project        { "Project" };
    inline const juce::Identifier Tracks         { "Tracks" };
    inline const juce::Identifier Track          { "Track" };
    inline const juce::Identifier Tempo          { "Tempo" };            // list of TempoPoint
    inline const juce::Identifier TempoPoint     { "TempoPoint" };
    inline const juce::Identifier TimeSignatures { "TimeSignatures" };   // list of TimeSignature
    inline const juce::Identifier TimeSignature  { "TimeSignature" };
    inline const juce::Identifier Clips          { "Clips" };            // list of Clip, inside a Track
    inline const juce::Identifier Clip           { "Clip" };
    inline const juce::Identifier Master         { "Master" };           // the master channel (volume, effects)
    inline const juce::Identifier Sends          { "Sends" };            // list of Send, inside a Track
    inline const juce::Identifier Send           { "Send" };
    inline const juce::Identifier Inserts        { "Inserts" };          // list of Insert (effects), inside a Track or Master
    inline const juce::Identifier Insert         { "Insert" };
    inline const juce::Identifier Note           { "Note" };             // inside a MIDI Clip
    inline const juce::Identifier WarpMarker     { "WarpMarker" };       // inside an audio Clip that follows the tempo: a moment of the file pinned to a beat
    inline const juce::Identifier PlayedTiming   { "PlayedTiming" };     // inside a Clip whose timing was fixed: how it was played
    inline const juce::Identifier Instrument     { "Instrument" };       // inside a MIDI Track: what plays its notes
    inline const juce::Identifier Automation     { "Automation" };       // list of AutomationLane, inside a Track
    inline const juce::Identifier AutomationLane { "AutomationLane" };   // list of AutomationPoint
    inline const juce::Identifier AutomationPoint { "AutomationPoint" };

    // Properties
    inline const juce::Identifier id      { "id" };       // unique id (UUID text) of a track, clip, etc.
    inline const juce::Identifier name    { "name" };
    inline const juce::Identifier kind    { "kind" };     // track kind: "audio" or "midi"
    inline const juce::Identifier colour  { "colour" };   // "#RRGGBB"

    // Timeline (positions are ticks: 960000 per quarter note)
    inline const juce::Identifier tick        { "tick" };
    inline const juce::Identifier origin      { "origin" };       // PlayedTiming: where the clip's notes are counted from (tick)
    inline const juce::Identifier timeMap     { "timeMap" };      // PlayedTiming: "tick:seconds ..." when each moment was played
    inline const juce::Identifier tempoBefore { "tempoBefore" };  // PlayedTiming: the song's tempo before the fix ("tick:bpm:curve ...")
    inline const juce::Identifier tempoAfter  { "tempoAfter" };   // PlayedTiming: the song's tempo the fix left
    inline const juce::Identifier fixedStart  { "fixedStart" };   // PlayedTiming (audio): where the fix put the clip (moved since: ignored)
    inline const juce::Identifier fixedOffset { "fixedOffset" };  // PlayedTiming (audio): ...and which sample of its file starts there
    inline const juce::Identifier warpMarkers { "warpMarkers" };  // PlayedTiming (audio): its warp markers before, "sample:tick ..."
    inline const juce::Identifier bpm         { "bpm" };
    inline const juce::Identifier curve       { "curve" };        // "jump" or "ramp"
    inline const juce::Identifier bar         { "bar" };          // counting from 0
    inline const juce::Identifier numerator   { "numerator" };
    inline const juce::Identifier denominator { "denominator" };
    inline const juce::Identifier loopStart   { "loopStart" };
    inline const juce::Identifier loopEnd     { "loopEnd" };
    inline const juce::Identifier loopEnabled { "loopEnabled" };
    inline const juce::Identifier songKey     { "songKey" };      // 0 = C ... 11 = B (for scale highlighting)
    inline const juce::Identifier scale       { "scale" };        // e.g. "major", "minor"; "off" or missing: none

    // Audio clips. Lengths and offsets are in samples of the clip's audio file.
    inline const juce::Identifier file          { "file" };           // path relative to the project folder
    inline const juce::Identifier start         { "start" };          // timeline position (ticks)
    inline const juce::Identifier sourceRate    { "sourceRate" };     // the file's sample rate
    inline const juce::Identifier sourceLength  { "sourceLength" };   // the file's length
    inline const juce::Identifier offset        { "offset" };         // where in the file the clip's audio begins
    inline const juce::Identifier contentLength { "contentLength" };  // the part of the file that is used (repeated when looping)
    inline const juce::Identifier duration      { "duration" };       // how long the clip is on the timeline
    inline const juce::Identifier phase         { "phase" };          // looping clips: how far into the content it starts
    inline const juce::Identifier loop          { "loop" };           // true: the content repeats to fill the clip
    inline const juce::Identifier patternLength { "patternLength" };  // MIDI clips that loop: ticks of notes that repeat
    inline const juce::Identifier stepLength    { "stepLength" };     // drum patterns: the step sequencer's step (ticks)
    inline const juce::Identifier swing         { "swing" };          // drum patterns: 0 (straight) to 1 (triplet shuffle)
    inline const juce::Identifier gain          { "gain" };           // clip volume in dB
    inline const juce::Identifier fadeIn        { "fadeIn" };
    inline const juce::Identifier fadeOut       { "fadeOut" };
    inline const juce::Identifier fadeInCurve   { "fadeInCurve" };    // "linear", "smooth", "fast" or "slow"
    inline const juce::Identifier fadeOutCurve  { "fadeOutCurve" };
    // Audio clips that follow the song's tempo (Milestone 17)
    inline const juce::Identifier followTempo   { "followTempo" };    // true: stays in the bars when the tempo changes (stretched)
    inline const juce::Identifier warpBpm       { "warpBpm" };        // the recording's own tempo, where no warp marker says otherwise
    inline const juce::Identifier transpose     { "transpose" };      // pitch shift in semitones (fractions are cents); 0 or missing: none
    inline const juce::Identifier sample        { "sample" };         // WarpMarker: a position in the clip's file (samples)
    inline const juce::Identifier soundEffect   { "soundEffect" };    // audio clips made by Aether: which sound effect (e.g. "riser-noise")
    inline const juce::Identifier effectBars    { "effectBars" };     // ...and how many bars long it was made
    inline const juce::Identifier effectBar     { "effectBar" };      // ...and ticks from its start to the bar line it belongs to

    // Mixer
    inline const juce::Identifier volume   { "volume" };     // dB; -100 or less means silent
    inline const juce::Identifier pan      { "pan" };        // -1 (left) to +1 (right)
    inline const juce::Identifier mute     { "mute" };
    inline const juce::Identifier solo     { "solo" };
    inline const juce::Identifier output   { "output" };     // id of the bus a track plays into; empty = master
    inline const juce::Identifier target   { "target" };     // a send's bus
    inline const juce::Identifier level    { "level" };      // a send's level in dB
    inline const juce::Identifier preFader { "preFader" };   // a send taken before the volume fader
    inline const juce::Identifier type     { "type" };       // an insert's effect type, e.g. "reverb"
    inline const juce::Identifier bypass   { "bypass" };     // an insert that is switched off
    // Automation (a lane's `id`, its points' `tick`)
    inline const juce::Identifier setting  { "setting" };    // what a lane changes: see model/Automation.h
    inline const juce::Identifier shown    { "shown" };      // a lane shown under its track
    inline const juce::Identifier value    { "value" };      // a point's value (in the setting's own units)
    inline const juce::Identifier bend     { "bend" };       // how a point's line to the next one curves: -1..1, 0 straight

    inline const juce::Identifier chain    { "chain" };      // an insert added with a ready-made chain: the chain's name
    inline const juce::Identifier chainGroup { "chainGroup" }; // ...and an id shared by that chain's effects on that channel
    // An insert's settings are stored as properties named after the effect's parameters
    // (see dsp/EffectTypes.cpp), e.g. "mix" or "feedback".

    // Recording
    inline const juce::Identifier armed       { "armed" };        // a track ready to record
    inline const juce::Identifier monitor     { "monitor" };      // hear the track's input through it
    inline const juce::Identifier input       { "input" };        // first input channel (0 = input 1); -1 = none
    inline const juce::Identifier inputStereo { "inputStereo" };  // true: this channel and the next, as a stereo pair
    inline const juce::Identifier punch       { "punch" };        // project: record only inside the loop region
    inline const juce::Identifier takes       { "takes" };        // clip: how many takes its file holds (loop recording)
    inline const juce::Identifier takeLength  { "takeLength" };   // clip: samples from one take to the next in the file
    inline const juce::Identifier take        { "take" };         // clip: which take is playing (0 = the first)

    // MIDI (positions and lengths in ticks)
    // A MIDI clip has kind = "midi" (audio clips have no kind).
    inline const juce::Identifier length       { "length" };        // a MIDI clip's or a note's length
    inline const juce::Identifier contentStart { "contentStart" };  // MIDI clip: where in its notes it starts playing
    inline const juce::Identifier pitch        { "pitch" };         // note: 0-127 (60 = middle C)
    inline const juce::Identifier velocity     { "velocity" };      // note: 1-127 (how hard it was played)
    inline const juce::Identifier preset       { "preset" };        // instrument: the preset it was set to last
}
