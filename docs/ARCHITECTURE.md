# Aether architecture

This document explains how Aether is put together and the rules every part of the code follows.
It describes the design for the whole project; [STATUS.md](STATUS.md) says which parts exist yet.

## Non-negotiable rules

1. **The audio thread never allocates memory, takes locks, waits, or touches the UI or the disk.**
   Threads communicate through lock-free queues and atomic values.
2. **Every edit is undoable** (full undo/redo history).
3. **Autosave and crash recovery.**
4. **Plug-ins are scanned safely**: one that crashes during scanning is blacklisted instead of
   crashing Aether.
5. **Sample-accurate timing** for MIDI and automation.
6. **User-selectable sample rate and buffer size**, with latency shown. Recorded audio is
   latency-compensated automatically.
7. **Old projects always open**: the project format is versioned and upgraded step by step.
8. **Honesty**: anything that is a stub or unfinished is labelled as such in STATUS.md.

## Threads and how they talk

```
UI thread                               Audio thread (real-time)
─────────                               ────────────────────────
Views ──edit command──▶ Project model   Transport + tempo map
                        + undo history        │
                            │ compile          ▼
                            ▼           Tracks → inserts → sends/buses → master
                     Engine snapshot ══atomic swap══▶ (reads only the snapshot)
       old snapshots freed ◀──┘                │
       on the UI thread                        ├──▶ meters/playhead queue ──▶ UI
                                               └──▶ recording queue ──▶ disk-writer thread
MIDI input thread ──▶ MIDI queue ──▶ audio thread
Background workers: file decoding, waveform data, autosave, export rendering
Separate process:   plug-in scanner
```

### Project model (UI thread)
- Stored in JUCE `ValueTree`s with a `juce::UndoManager`. Typed C++ wrapper classes sit on top so
  the rest of the code never deals with raw property names.
- Every change goes through a named edit command ("Move 3 clips"); one command is one undo step.
  Continuous gestures (dragging a fader) are merged into a single step.
- Recordings are never deleted by undo; a separate "Clean up unused audio" command does that.

### Engine snapshot
- The audio thread never reads the project model. After each edit, the UI thread compiles a flat,
  immutable, pre-allocated *snapshot* of everything playback needs (clips sorted by time, MIDI
  events, automation curves, routing order, delay compensation).
- The snapshot is handed to the audio thread with one atomic pointer swap. The previous snapshot
  is returned through a lock-free queue and freed on the UI thread, so the audio thread never
  frees memory either.
- Faders, mute, solo and effect settings also arrive through a rebuilt snapshot (building one is
  cheap: no audio is copied). The audio thread fades every volume, pan, mute and send change
  over 10 ms, so nothing clicks.
- The mixer's working state (fades, meters, effect tails) lives in objects kept from one snapshot
  to the next by `engine/MixerResources`, so an edit never cuts off a reverb tail. Objects that
  are no longer needed are only freed together with the last snapshot that used them, on the UI
  thread.

### Enforcing the audio-thread rule
- Code that runs on the audio thread is marked `AETHER_NONBLOCKING`
  (`source/engine/rt/RealtimeAnnotations.h`).
- The Linux CI job builds the tests with Clang 20's **RealtimeSanitizer**, which aborts with a
  report if marked code allocates, locks or makes a blocking system call. A deliberately broken
  "canary" program proves the sanitizer is active.
- A separate allocation alarm for Windows debug builds was planned for M8 but isn't needed: the
  engine code is the same on both systems, and the sanitizer checks every change in CI. (It may
  come back with plug-in hosting in M19, where third-party code runs on the audio thread.)

### Performance budget
- `tests/unit/PerformanceTests.cpp` builds a 50-track project and measures the engine (one
  256-sample buffer at 48 kHz), rebuilding the engine's snapshot after an edit, and drawing the
  timeline, track list and mixer. Limits (checked in Release builds only, as Debug is many times
  slower): the engine under 50% of the buffer's time, a snapshot rebuild under 15 ms, a redraw
  under 25 ms. Results at 0.9.0 (one core of a cloud machine): about 17%, 0.6 ms and 1 to 4 ms.
- Almost all of the engine's time in that test goes to the synth voices (10 tracks of dense
  chords with long releases); 40 audio tracks with effects cost about 2%. With the Synth (0.11)
  the test takes about 25% of the time available; a big unison pad with 8 notes held costs about
  2% of one core, and pitch correction (0.19.0) about 1.5% for each voice.

### Timing
- Timeline positions are integers: **960,000 ticks per quarter note**, which is exact for
  triplets and every grid Aether offers.
- A tempo map (tempo jumps and ramps, time-signature changes) converts ticks ↔ seconds ↔ samples.
- MIDI events are placed at the exact sample inside each audio block. Automation (M14) is read
  once per mixing chunk (at most 512 samples, about 10 ms at 48 kHz), where the playhead is at the
  chunk's start; volume, pan, mute and sends are smoothed over 10 ms and the effects smooth their
  own settings, so a lane moving quickly doesn't click. (Splitting chunks further for
  sample-accurate automation can come later if it's ever needed.)
- Third-party VST3 plug-ins only receive parameter changes once per block (a JUCE limitation), so
  Aether splits blocks to give them automation at a resolution of at most 32 samples
  (about 0.7 ms at 48 kHz). CLAP plug-ins get true sample accuracy.
- Audio clips start at a musical position (so they move with bars when the tempo changes) and
  keep their real-time length unless they are warped (Phase 3).

### Audio data
- Phase 1: decoded audio is held in memory, loaded by a background thread
  (`engine/AudioFileCache`), so the audio thread never touches the disk. Files at another sample
  rate are converted on load with Aether's own windowed-sinc resampler (`engine/Resampler`), which
  has no delay, so clips stay sample-aligned. Waveform peaks (min/max per 256 samples) are worked
  out at the same time for drawing.
- The engine's timeline snapshot lists every clip with all positions in samples at the engine's
  rate, plus shared pointers that keep its audio alive; snapshots are freed on the UI thread.
- Streaming from disk for very large projects is planned for M31.
- Recording (`engine/Recorder`, `engine/RecordingRing`): the audio thread copies the chosen
  inputs into a lock-free ring (`RecordingRing`, part of the engine snapshot so it can't be freed
  while in use); a writer thread saves one 24-bit WAV per armed track in the project's `Audio/`
  folder, updating the header every second so a crash loses at most a second. If something can't be
  written (the disk is full), the recording ends, and the header is corrected to what the file
  holds (0.18.1). Each recording is one continuous file, even through loop jumps.
- When recording stops, `recording::place` (`model/Recording`) works out where the clip goes:
  latency compensation, punch range, and loop takes (each pass is a take: the clip's offset
  moves by whole loop lengths to choose one). The clips are added in one undo step, replacing
  what was under them.
- With punch in/out, what was played outside the region stays in the clip, out of sight: audio in
  its file, MIDI as notes before `contentStart` or past the clip's end (0.18.1). If nothing is inside
  the region, `Recorder::askToKeep` asks what to do with the recording, which stays whole until
  there's an answer; when the song is closing, it's kept. A recording is never deleted without
  asking.
- Latency compensation: recorded clips read their file `latency` samples in, where latency is the
  round trip measured by `engine/LatencyProbe` (chirps out, matched against the input by
  cross-correlation), or the driver's figure until measured. Measurements are kept per device
  setting.

### Export
- `engine/Exporter`: the song is rendered by a private `AudioEngine` on a background thread,
  faster than real time, from a copy of the project (so the person can keep working). It uses the
  same code as playback, so an export is exactly what you hear. Audio files are loaded at the
  export's sample rate by a private `AudioFileCache`.
- Stems are renders of the project copy with one track soloed (solo-in-place keeps its buses,
  sends and the master), so they add up to the mix. Since 0.18.1 each render's copy leaves out
  what isn't heard in it (a stem's other tracks, tracks muted all along, recordings outside the
  range), and the renders share a `RenderCache`: files are read once, and the clips that need
  stretching are stretched once, on several cores, before the first render that needs them.
- WAV and FLAC are written by JUCE; MP3 by LAME (`io/Mp3Encoder`), a separate LGPL library loaded
  at run time (built by `cmake/AetherLame.cmake`).

### MIDI
- MIDI clips store notes in ticks (`model/MidiClips`); the engine snapshot lists each MIDI
  track's notes in samples (worked out through the tempo map) and its instrument
  (`dsp::Instrument`, kept from one snapshot to the next like effects).
- The transport records the continuous pieces it played in each chunk; instruments then get
  note-ons at exact sample offsets. Notes from clips end by themselves after their length, and
  are released when playback stops or jumps (loop, locate), so nothing hangs.
- Live MIDI: JUCE calls `AudioEngine::handleIncomingMidiMessage` on a MIDI thread (one device at a
  time); messages go through a lock-free queue (the on-screen keyboard has its own, from the UI
  thread) and are placed in the next block by their arrival time. While recording they are also
  passed, numbered like samples of the recording, to the Recorder, which turns them into notes.
  Keys and the pedal already down when a recording starts, and keys played in the 0.1 s before,
  come first, with times before the start; `recording::placeMidi` puts such an early note at the
  start (also at a punch-in, and at each pass of a loop) instead of dropping it (0.18.1).
- MIDI keyboards come and go (0.18.1). JUCE's device manager keeps the connection of an unplugged
  one as if it were open, and then doesn't open it when it comes back, so
  `AudioDeviceService::refreshMidiInputs` closes the ones that are gone, opens the ones that should
  be on (trying a few times), and says when one was lost (`AudioEngine::releaseLiveNotes`). The
  user's own choices are remembered only when they're made in the settings. The tests use pretend
  keyboards that behave the same way (`FakeKeyboards`).
- Audio devices come and go too (0.18.1). JUCE only reacts when the speakers go: it opens the
  default devices. A microphone that goes stays dead, also after it's plugged in again.
  `AudioDeviceService::followPluggedInDevices` has one rule: open what was chosen, or as much of it
  as is plugged in (other speakers if need be, but never another microphone), and stay ready to go
  back. What was chosen stays the saved setting meanwhile. The engine ends a recording when its
  device stops (`AudioEngine::audioDeviceStopped`), and `Recorder` keeps the take and explains it.
  A device that hangs never says so: if a stop isn't confirmed within two seconds, `Recorder` has it
  restarted (`AudioDeviceService::restartDevice`), which ends the recording in the same way.
  The tests' pretend devices die when they're unplugged, as the real ones do (`FakeSockets`).
- Each track remembers which keys, pedal and pitch bend are held on it (`HeldLive`), so it still
  hears them let go after another track is selected (0.18.1). Stop, when nothing plays, releases
  every note (`AudioEngine::releaseAllNotes`).

- The piano roll (`ui/PianoRoll`) edits notes through `model/NoteEdits`, which refers to notes
  by their ValueTree nodes: a node stays the same object through edits, undo and redo, so the
  selection survives them. Note preview uses its own queue (`AudioEngine::sendPreviewNote`),
  matched on the audio thread by a hash of the track id in the snapshot, so a previewed note only
  reaches that track's instrument and is never recorded.

- The Synth (`dsp/Synth.cpp`) renders in slices: pitch, filter coefficients and LFOs are updated
  every 16 samples, oscillators and envelopes every sample, in fixed-size buffers (no allocation
  after `prepare()`). Its pictures (`ui/SynthEditor`) use the same wave and filter maths as the
  sound (`dsp/Synth.h`), so they show what you hear.

- Drums (M11): the drum kit (`dsp/DrumKit`) is an instrument with 16 pads that play sounds
  handed to it by the engine (`dsp::InstrumentSounds`: one buffer pointer per pad). Aether's own
  drum sounds are generated by code (`dsp/DrumSounds`, deterministic) the first time a kit needs
  them at a sample rate, on the UI thread, and kept in `engine/DrumSoundCache`; sounds from files
  come from the same audio file cache as clips. The snapshot holds `shared_ptr`s to them, so a
  sound replaced while it plays stays alive until the old snapshot is collected; a voice whose
  pad's sound pointer changes stops. Choke groups cut voices with a 5 ms fade.
- Repeating patterns: a MIDI clip with `loop` repeats its first `patternLength` ticks of notes
  for as long as the clip lasts (`midi::audibleNotes`, used by the engine snapshot, the timeline
  and the export alike, so all three agree). The step sequencer (`ui/DrumEditor`) is a view of
  the notes that sit on its steps (`model/DrumPatterns`): pads are notes 36 to 51, swing really
  moves the notes on every second step, so the piano roll, quantize and copy/paste work on drum
  patterns unchanged.
- The sampler (M12, `dsp/Sampler`) plays a `dsp::SampleMap` (zones: a recording with its keys,
  velocities, root, round robin and loop) handed over in `InstrumentSounds`. The map is built on
  the UI thread when the snapshot is (`engine/SamplerLibrary`: SFZ files are parsed once and
  cached; recordings come from the audio file cache, at the engine's rate) and kept in
  `MixerResources` as the same object while nothing in it changes, because the sampler stops its
  notes when it's given another map. Interpolation is 4-point Hermite; pitch and glide are worked
  out every 16 samples. A voice reading its recording more than 3 semitones fast (since 0.16.1)
  first passes it through an eighth-order Butterworth low-pass at 40% of the output rate (in the
  recording's samples, following the pitch, carried on through loops), so nothing folds back.
  Legato (0.16.1) hands a sounding note over to a later one with a 40 ms crossfade; notes within
  30 ms of each other are a chord.
- Recorded instruments live in a `Sounds` folder next to the program (`library.json` lists them;
  each is an SFZ file and Ogg Vorbis recordings), built by `tools/sounds/build_pack.py` from the
  CC0 libraries at pinned commits. CI builds and caches it and Setup.exe installs it. Since 0.16.1
  the builder sets every instrument's level from its recordings (the loudest note peaks at
  -8 dBFS; softer layers are always quieter than louder ones; no note more than 4 dB above the
  typical one), because the source mappings' own volumes made several instruments clip, and
  marks solo instruments (`"solo": true`), which start in Legato.
- `TimelineSync` remembers which audio files each build asked for and, every 5 seconds, tells the
  audio file cache to forget files not used for 20 seconds (`AudioFileCache::keepOnly`).
- The drum editor's Space plays its pattern on its own without touching the project:
  `TimelineSync::setPartLoop` makes the snapshot loop that range and treat that track as the only
  soloed one (`PartLoop`), and the app puts everything back when playback stops.

- Timing for MIDI (M15): `time/TempoDetect` finds the beat of notes played freely (seconds in,
  one time per beat out). Notes starting within 35 ms are one onset, weighted by loudness,
  length and how low they are. In windows of a few seconds, a histogram of the distances
  between onsets says how well each beat length fits (it must fit at 1, 2, 3 and 4 beats, which
  separates the beat from half-beats); the windows' answers, leaning towards about 105 BPM, give
  the typical tempo, and the best smooth path through them (Viterbi) the tempo at each moment.
  Dynamic programming (Ellis 2007) then picks the chain of beats that lands on the strongest
  onsets at that tempo; it runs twice (the second time following the first chain's beats), the
  beats are moved exactly onto their onsets, and empty beats are spread evenly. Since 0.18.1 this
  is done for each tempo that could be meant (twice, half, three for two or four), and the most
  convincing chain is kept: strong onsets on its beats, bars that repeat, even beats, an ordinary
  tempo. Plain C++, on the UI thread.
- `model/MidiTiming` uses the beats: "steady" maps each note's time to a position between the
  ticks of the two beats around it (each beat on the song's beat grid, bar 1 of the playing on a
  bar line; with less strength each beat keeps part of its distance from a line fitted through
  its neighbours); "follow" writes tempo changes (per bar or per beat) so the song's beats fall
  at the beats' times, then converts every note's original time back to ticks through the new
  tempo map, so nothing moves in time. Both are one undo step; `edit::replaceTempo` replaces the
  whole tempo list. `edit::quantizeClips` quantizes notes against the song's grid, counted from
  each bar's start (the piano roll's quantize counts from the clip's start).
  Since 0.17.1 a fix leaves a `PlayedTiming` record on each clip: a map from the clip's ticks to
  the seconds they were played at (through every note's start and end, interpolated between), plus
  the song's tempo before and after. The next fix reads note times through that map (and goes
  back to the earlier tempo if nothing has changed it since), so fixes never stack; a clip whose
  origin moved ignores its record. `edit::putBackAsPlayed` places the notes at those times again.

- Stretching (M17). `model/Warp` places an audio clip's audio on the timeline: `warp::ClipTiming`
  maps "samples played into the clip" (counting loop repeats) to timeline ticks and back. A clip
  that doesn't follow the tempo goes through seconds (as before); one that does goes through
  W, the beat position of each file sample: linear between warp markers, at the clip's own tempo
  (`warpBpm`) outside them. Everything that places audio (drawing, trims, splits, fades, playback,
  recording over clips) uses ClipTiming. `warp::timeMap` gives the stretcher the clip's time map
  (exact at markers, loop repeats and tempo changes, every 16th note between); `needsStretching`
  says whether it differs from the recording's own speed (or the clip is transposed).
  `engine/StretchCache` renders such clips in the background with `dsp/TimeStretch` (Signalsmith
  Stretch, seeded so the result is always the same, at the engine's rate, following the map in
  64-sample blocks after an exact start as in its `exact()`), keyed by a fingerprint of the job.
  `buildTimelineSnapshot` asks a `StretchResolver` for each such clip: TimelineSync's gives the
  ready result, or the clip's previous one while the new one is made (or none: it then plays
  unstretched for a moment); the exporter makes them all first. The audio thread only ever plays
  finished buffers, as for any clip.
- Since 0.18.1 clips that carry on where another stops (a recording cut in two) are one
  `StretchJob` (up to about a minute), as sound waves stretched apart don't meet at a cut; joins
  between stretched and unstretched parts get a 5 ms crossfade. A job that is part of one made
  before (`StretchJob::find`: trimmed, split, moved) plays that part of it.
  `timestretch::keepHits` bends the time map so the first 50 ms of each hit keep their natural
  speed, and the gap before the next hit makes up for it.
- The snapshot, the timeline and the piano roll are rebuilt once per edit, on the next turn of
  the message loop (`juce::AsyncUpdater`), not once per changed property: an edit can change
  thousands of notes. Tests call `TimelineSync::flush()`.
- Audio timing (M17). `time/AudioOnsets` finds hits: a spectrum every 5 ms in third-octave bands,
  each on a scale relative to its own background noise, the bands' rises added up, peaks standing
  out from their surroundings, then the exact sample the sound starts, in the part of the spectrum
  that jumped (0.18.1; before, six band-pass bands). `model/MidiTiming` treats an audio clip's hits as notes
  (given by a `miditiming::AudioHits` function: the UI finds them from the loaded audio, cached per
  file) and turns its fixes into warp markers (steady: one per beat; follow: one per tempo change,
  so the recording keeps its time and follows the new tempo from then on). Its `PlayedTiming`
  record keeps where it was before the first fix, so fixes never stack; it stays valid while the
  sample the fix placed still plays where it was placed, so edges trimmed or cut since are kept.
  `quantizeAudioClips` gives each grid line the hit most likely meant for it (clear and close),
  with a warp marker moved towards the line; the clip's edges move only if a hit needs the room.
- Sound effects (M16, `dsp/SoundEffects`): risers, a reverse swell and a downlifter are made to
  any length (so they last whole bars at the song's tempo), from seeded noise through a sweeping
  state-variable filter, or polyBLEP saws (no aliasing); impacts, booms and whooshes are the
  cinematic drum sounds in stereo. `addSoundEffect` (`io/AudioImport`) works out the length from
  the tempo map, writes a WAV into the project's "Audio/Sound effects" folder once per length and
  rate, and adds an ordinary audio clip (build-ups ending on a bar line). The cinematic drum sounds
  use a small Schroeder room (four damped combs, two all-passes) for their tails.

### Mixer
- Tracks → buses → master, with pre- or post-fader sends. Feedback loops are refused when
  editing, and broken if a hand-edited file contains one (`engine/MixerRouting`).
- The snapshot lists the channels in processing order: every bus comes after everything that
  plays into it, so one pass mixes everything. The engine mixes in pieces of at most 512
  samples (a larger device block is split), so all mixer buffers are allocated in advance.
- Each channel: effects → mute → pre-fader sends → volume and pan → post-fader sends → meter →
  output. Solo is worked out when the snapshot is built, as a gain on each connection.
- Effects that listen ahead (pitch correction, the limiter) don't make their channel late: see
  "Staying in time" below.
- Automation lanes are turned into points in samples when the snapshot is built
  (`AutomationPlayback`, values stored as heights on the lane 0..1 so the engine and the drawing
  interpolate the same way). Recording automation (`AutomationRecorder`) happens on the UI
  thread: it watches the project for changes to automatable settings while playing and writes
  them into lanes, in the same undo step as the change.
- Switching an effect on or off fades between the dry and processed sound over 20 ms; a
  switched-off effect is still run (into a scratch buffer) so it's ready when it comes back.
- Effect windows read what an effect is doing (how much a compressor is turning down) through
  `dsp::Effect::getMeter()`: one atomic value the effect writes on the audio thread and the
  window reads about 30 times a second, so neither ever waits for the other. A picture that hasn't
  changed since isn't drawn again. The pictures are drawn from the same functions the sound uses
  (`eq::responseDb`, `compressor::outputDb`, `reverb::decaySeconds`...), so the picture is what you
  hear.
- An effect's settings are properties of its `Insert` node named after its parameters. The names
  `id`, `type`, `bypass`, `preset` and `name` are the node's own, so no setting may use them (a
  test checks this). A setting can be `hidden` (it has no knob and can't be automated: the window's
  picture sets it) or `keptByPresets` (it belongs to the song, like pitch correction's key).
- Broken samples (0.19.0, `dsp/BrokenSamples.h`): a file or an effect can produce "not a number" or
  an endless value, and one of those is enough to silence an effect with a memory for good, or to
  crash one that works out a position from the sound. They're replaced by silence when a file is
  loaded, before every effect, and before the sound card, so no effect has to check for them.

### Staying in time (M18)
Some effects have to hear what comes next: pitch correction 18 ms (enough for the period of a low
voice), the limiter 1.5 ms. Everything comes out of them that much later
(`dsp::Effect::getLatencySamples`), and the engine makes up for it, so that every track is heard at
its own time whatever it goes through:

- `keepInTime` (`engine/TimelineSync`) gives every channel its `lead` when the snapshot is built:
  how much later what goes into it is heard, through its own effects and those of all it plays into
  (buses, sends, the master). The song is **played that far ahead**: a track with a lead of 864
  samples plays its clips and notes 864 samples before the playhead gets to them, across loop jumps
  too (`AudioEngine::Way`). Its automation is read for the moment of the song that passes through
  each effect.
- When playback starts or jumps, the playhead waits for `longestLead`, so the first sound is whole
  (18 ms with a pitch correction somewhere; a count-in is time enough). The exporter leaves that
  first moment out of the file.
- A channel can play into two things with different leads (the master, and a bus with a limiter).
  What gets there sooner is held back by a `SteadyDelay`. So is an effect's dry sound: switching
  the effect off, or its fade when it's added, doesn't move the track.
- **What's live can't be played ahead**: a microphone that's monitored, a MIDI keyboard and
  previewed notes only pass through the effects on their way, and are late by those alone. The
  metronome is mixed in last, at the playhead.
- An effect added, removed or moved while the song plays changes leads. A clip then crossfades to
  its new place, notes it would have skipped are played a moment late, and none is played twice.
- `tests/unit/StayingInTimeTests.cpp` compares songs with and without such effects, sample by
  sample, on every route. Plug-ins (M19) will report their delay in the same way.

### Pitch correction (M18)
- `dsp/PitchTracker` hears the pitch of one voice: every 2.7 ms the sound, slowed to about 12 kHz,
  is compared with itself a little later (normalised cross-correlation, 65 to 1400 Hz). Each moment
  has several possible periods (twice the real one fits as well); the smoothest path through them
  is taken, with "no clear pitch" always one of the answers. Its answers don't depend on the size of
  the blocks.
- `dsp/PitchCorrection` moves the voice without changing its speed or its vowels, by
  pitch-synchronous overlap-add: the sound is cut at the voice's own periods (measured exactly,
  between samples) and put together again with the periods closer together or further apart. Each
  piece stays as it was sung, so the formants, which make a voice sound like that singer, stay where
  they are. "Character" reads the pieces faster or slower, which moves only the formants. Without a
  pitch (breaths, "s", silence, most chords) the sound passes through as it is.
- Which note: the nearest one allowed, but it only changes when the voice has really gone there (the
  slower the Speed, the more patient, so a wide vibrato isn't chopped up). Speed sets how long the
  way there takes, Humanize makes it slower the longer a note is held, Amount how far it goes.
  Transpose moves by the scale's notes: a third above is 3 or 4 semitones, whichever is in the key.
- The notes allowed come from the song's key and scale (`songKey`, `scale`, passed on in
  `EffectContext`), the effect's own, or twelve bits set by hand on the window's keys.
- The window (`ui/PitchPicture`) draws what was sung and where it went, 100 times a second, from a
  ring of atomics the effect writes (`Effect::getPitchMoments`).
- The effect knows one voice at a time; editing a recorded vocal note by note comes later (it can
  use the same tracker, with the whole recording to look at).

### The song's key (M18)
- `model/SongKey` finds it: how long each pitch is heard is compared with how often each note is used
  in the 24 major and minor keys (the profiles of Albrecht and Shanahan, 2013). Pitches are kept in
  tenths of a semitone, so a recording that is out of tune as a whole (up to a quarter tone either
  way) still fits. It's "sure" only if the best key is clearly ahead of the best one with other
  notes; if not, the window offers that one too.
- MIDI notes are enough if there are plenty (about six bars, five different notes). If not,
  `engine/KeySearch` listens to the recordings on a background thread (at most four minutes, ten
  seconds here and there): `dsp/NotesHeard` follows a single voice with the `PitchTracker`, and
  takes the clearest tones of the spectrum where several notes sound at once. Drum tracks, muted
  tracks and Aether's own sound effects are left out.
- Measured on 384 made-up recordings, it found the right notes for 89% of single voices (each note
  sung about a quarter of a semitone off), 85% with several notes at once, 84% with drums in the
  recording and out of tune as a whole, and 66% of badly sung ones. Where it said it was sure:
  96, 92, 89 and 78%.

### Plug-ins
- VST3 through JUCE (CLAP through our own host code, Phase 3).
- Scanning runs in a separate child process with a timeout. A plug-in that crashes or hangs is
  blacklisted; the user can retry it.
- Plug-ins run inside Aether (as in most DAWs). Before each plug-in call the engine records which
  plug-in is running; after a crash, the next launch names the plug-in, offers recovery from
  autosave and offers to disable it. Running plug-ins in a separate process is a stretch goal (M31).
- Undo limitation: changes made inside a plug-in's own window are only undoable if the plug-in
  reports them as parameter changes (most do).

### Project files
- Full details: [FILE_FORMAT.md](FILE_FORMAT.md).
- A project is a folder: `Song.aether` (JSON) plus `Audio/`, `Backups/` and `Autosave/`.
- The project tree is written generically: each node is `{ "_type": ..., properties...,
  "_children": [...] }`, so new data needs no extra save/load code, only a format version bump
  and an upgrade step when existing data changes shape.
- The JSON begins with `formatVersion`. Loading an older file runs it through a chain of upgrade
  steps (v1 → v2 → v3 …). A test file from every version is kept in `tests/fixtures/` forever.
- Files from a newer Aether version are refused with a clear message instead of being damaged.
- Saving writes a temporary file and then renames it, so a crash mid-save can't corrupt the
  project; rolling backups are kept in `Backups/`.
- Everything that writes a file of its own (saves, takes, exports, reversed copies, effects) goes
  through `io/OutputFile`, and copies through `copyWhole`: they check that the last byte is really
  there. JUCE's file stream doesn't notice everything when a disk is full, and after an error it can
  wipe the start of a WAV file. What isn't whole is deleted and explained, except takes, which keep
  what fitted.

### Autosave and crash recovery
- Autosave every 60 seconds (if something changed): the project is turned into text on the UI
  thread and written on a background thread (`io/Autosaver`). One that can't be written shows in the
  status bar and is tried again.
- While a project is open, its path is noted in the settings; a clean close removes the note.
  If the note is still there at the next start, Aether didn't close properly, and if the
  autosave is newer than the project file, recovery is offered (`io/ProjectSession`).
- Choosing "Don't save" deletes the autosave, so discarded changes are never offered back.
- A crash report (Windows minidump) is written to `%LOCALAPPDATA%\Aether\CrashReports`.

### User interface
- JUCE components with Aether's own look and feel. All colours come from a `Theme`
  (`source/ui/Theme.h`) so dark/light themes are a matter of adding themes.
- Layout: transport bar on top, browser on the left, arrangement in the centre, inspector on the
  right, and a bottom dock with Mixer and Editor tabs. Advanced panels are behind one-click
  "Advanced" toggles.
- All commands are registered in one place, which provides menus, keyboard shortcuts, tooltips
  that show the shortcut, and (M27) a shortcut editor.
- Pop-up menus are shown with `ui::showMenuFor` (`ui/SafeMenu.h`), so a choice does nothing once
  the song it belongs to is closed: JUCE carries out a choice a moment after the click (0.18.1).
- Questions (`juce::MessageBoxOptions`): the usual choice comes first (Return presses it), and the
  button that changes nothing has result 0 (Escape presses it). Letters press nothing, as they also
  play notes: `AetherLookAndFeel::createAlertWindowForOptions` (0.18.1).

## Code layout

```
source/
  app/        start-up, main window, start screen, menus, commands and shortcuts
  model/      project document, edit commands, undo                      (from M1)
  time/       tempo map, tick/second/sample maths, grid, quantize        (from M2)
  engine/     snapshot builder, transport, playback, recording, mixer graph,
              delay compensation, metronome, export rendering
  engine/rt/  real-time toolkit: lock-free queues, annotations, snapshot swap
  io/         save/load, format upgrades, autosave, recovery, audio files (from M1)
  devices/    audio/MIDI device setup, latency calibration
  plugins/    VST3/CLAP hosting, scanner process, blacklist, presets      (from M19)
  dsp/        built-in instruments and effects                            (from M4)
  library/    sound library index, tags, search                           (from M21)
  interop/    DAWproject, Reaper, LMMS, stems (MIDI file import is in io/)  (from M22)
  ui/         timeline, mixer, piano roll, step sequencer, browser, themes
tests/
  unit/       Catch2 tests for non-UI logic
  realtime/   audio-thread tests, run under RealtimeSanitizer on Linux
  fixtures/   project files from every format version, sample import files
```

Build targets:
- `aether_juce`: the JUCE modules, compiled once as a static library.
- `aether_core`: everything except the user interface: model, io, devices, engine (a library,
  so the tests can use it).
- `aether_ui`: reusable interface pieces in `source/ui/` (also testable without a window).
- `AetherApp`: the program (`Aether.exe`): `source/app/`.
- `aether_tests`: the automated tests.

## Third-party code

See [CREDITS.md](../CREDITS.md) for the full list with licences. Aether as a whole is licensed
under the AGPLv3 (or later), which is compatible with all of them.

| Library | Licence | Purpose | From |
|---|---|---|---|
| JUCE 9 | AGPLv3 | Framework | M0 |
| ASIO SDK (in JUCE) | GPLv3 | ASIO drivers | M0 |
| VST3 SDK 3.8 (in JUCE) | MIT | VST3 hosting | M19 |
| LAME 3.100 | LGPL-2.0+ (separate DLL) | MP3 export | M7 |
| r8brain-free-src | MIT | High-quality sample-rate conversion | M7 |
| Signalsmith Stretch | MIT | Time-stretching, pitch-shifting | M17 |
| CLAP SDK | MIT | CLAP hosting | M30 |
| VCSL (curated subset) | CC0 | Sampled instruments | M21 |
| Inter font, Lucide icons | OFL-1.1, ISC | Interface | M8 |
| Catch2 (tests only) | BSL-1.0 | Tests | M0 |

Considered and not chosen: Tracktion Engine (GPLv3/paid, owns the data model), Rubber Band
(GPL/paid; Signalsmith Stretch is MIT), aubio (GPLv3; we write our own tempo detector).
