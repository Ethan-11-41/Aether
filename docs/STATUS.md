# Feature status

An honest list of what works. Updated at the end of every milestone.

**Legend:** ✅ Working · 🟡 Partial · 🧪 Stub/placeholder · ⬜ Not started

Current version: **0.19.0** (Milestone 18: pitch correction)

## Milestone 0: skeleton and build pipeline

| Feature | Status | Notes |
|---|---|---|
| App window, dark theme, tooltips | ✅ | Tooltips only appeared in the Audio settings window until 0.7.0 (fixed). |
| Audio device choice (Windows Audio shared/exclusive/low-latency, ASIO) | ✅ | Aether's own panel since 0.9.0 (see M8). ASIO compiles but hasn't been tested with a real ASIO interface yet. |
| Sample rate and buffer size choice, remembered between runs | ✅ | |
| Latency display (buffer, input, output, round trip) | ✅ | Driver figures, plus the measured round trip (since 0.6.0). |
| Going back to the last working setting when a device fails to open | ✅ | Added in 0.1.1. Since 0.9.0 only Aether's own explanation appears (JUCE's error pop-up was part of its standard panel). |
| Microphones, headphones and sound cards that are unplugged and come back (0.18.1) | 🟡 | Aether carries on with what's left, goes back to them by itself, and ends (and keeps) a recording if its microphone goes. A sound card that hangs while recording is restarted, and the take kept. Tested with pretend devices that behave like Windows' real ones; checked by hand with a real one (see the M18 checklist). ASIO drivers don't say when a device comes back: choose it again in the Audio settings. |
| Exclusive Mode with a built-in microphone | 🟡 | Fails on the first test PC. Since 0.2.2 the message shows the exact Windows error, to find out why. Use "Windows Audio" meanwhile. |
| Log file (Help > Open log folder) | ✅ | Added in 0.2.2. |
| Aether's own beginner-friendly device settings panel | ✅ | Since 0.9.0 (M8). |
| Test tone | ✅ | |
| Output and input level meters, audio CPU meter | ✅ | |
| Setup.exe installer | ✅ | Unsigned, so Windows SmartScreen shows a warning. |
| Automated Windows + Linux builds on GitHub | ✅ | |
| Real-time safety checks (RealtimeSanitizer) | ✅ | Linux only (the sanitizer doesn't exist for Windows' compiler). |
| MIDI device settings | ✅ | MIDI inputs listed in Audio settings, switched on automatically (0.7.0). |

## Milestone 1: projects, tracks, undo, autosave, crash recovery

| Feature | Status | Notes |
|---|---|---|
| Start screen: new project, recent projects | ✅ | Templates come in M26. |
| Renaming a song (its folder and file too) | ✅ | Since 0.16.2: File > Rename song, or the start screen's right-click menu. |
| Project files: versioned JSON, upgrade system, safe saving, backups | ✅ | Format version 1. See docs/FILE_FORMAT.md. |
| Tracks: add (audio/MIDI), rename, colour, reorder (drag or keys), delete | ✅ | |
| Undo/redo for every edit, with named steps | ✅ | Selection and scrolling are deliberately not undo steps. |
| Unsaved-changes prompts, title `*`, status bar | ✅ | |
| Autosave (every 60 s, background) and crash recovery | ✅ | The status bar says so if an autosave can't be written (0.18.1). |
| A full disk (0.18.1) | ✅ | Recordings end by themselves and keep what fitted; saves, exports and copies are whole, or Aether says so. Tested with really full (small) disks on Linux; Windows runs the same code. |
| Crash reports (minidumps) | 🟡 | Windows only; written, but nothing reads them yet (send them to the developer). |
| Menus and keyboard shortcuts | ✅ | Shortcut editor comes in M27. |
| Open `.aether` files by double-clicking | ✅ | Registered by the installer. |
| Selecting several tracks at once | ✅ | Added in 0.5.0 (Ctrl+click, Shift+click). |
| Track mute/solo/volume/pan, record arm | ✅ | Added in 0.5.0 / 0.6.0. |
| Timeline | ✅ | Since M2 and M3. |

## Milestone 2: time and transport

| Feature | Status | Notes |
|---|---|---|
| Play / pause / stop / go to start, playhead position display | ✅ | |
| Tempo (BPM) and tempo changes: jumps and gradual ramps | ✅ | Edited in the tempo lane or the transport's tempo field. |
| Time signatures and signature changes | ✅ | Changes always start at the beginning of a bar. |
| Loop region | ✅ | Sample-accurate. |
| Metronome with accent, volume, count-in | ✅ | The count-in applies to playback and recording. |
| Ruler, tempo and signature lanes, track lanes, zoom, scroll, follow playback | ✅ | |
| Clicking positions snap to the nearest beat (hold Alt for exact) | ✅ | Clips have a choice of grid (M3). |
| Typing a position into the transport | ⬜ | Later. |
| Undo/redo of tempo, signature and loop edits | ✅ | |
| Mouse interaction in the timeline | 🟡 | Drawing and the underlying edits are tested automatically; mouse handling is checked by hand (see the M2 checklist). |

## Milestone 3: arrangement and audio clips

| Feature | Status | Notes |
|---|---|---|
| Import audio by drag and drop or Ctrl+I | ✅ | WAV, AIFF, FLAC, MP3, Ogg Vorbis. Copied into the project's Audio folder. Since 0.9.0 files can be dropped anywhere in the window (see M8). |
| Waveforms | ✅ | |
| Clip playback, sample-accurate, through loops and tempo changes | ✅ | Audio is held in memory (about 23 MB per stereo minute). Streaming from disk for very long files: M31. |
| Files at other sample rates | ✅ | Converted when loaded. After changing the sound card's sample rate, clips are silent for a moment while they're converted again. |
| Move (incl. to other tracks), trim, split, duplicate, delete | ✅ | |
| Fades (4 shapes), clip loop, clip volume, rename | ✅ | Volume via the right-click menu; a volume handle on the clip may come later. MIDI clips have fades too since 0.16.2. |
| Reverse (play backwards) | ✅ | Since 0.16.2: plays a reversed copy of the recording (made once, in the Audio folder). |
| Snap grid (bar/beat/1/8/1/16/triplets/off), nudge by grid or 10 ms | ✅ | The 10 ms nudge amount can't be changed yet. |
| Selecting several clips | 🟡 | Ctrl+click and Ctrl+A. Dragging a selection rectangle isn't there yet. |
| Copy / cut / paste | ✅ | Since 0.9.0: Ctrl+C / Ctrl+X / Ctrl+V, pasted at the playhead on the selected track. Within Aether only (not between two running copies of Aether). |
| Overlapping clips on one track | 🟡 | Both play (mixed). Crossfades and take comping come in M23. |
| Clips on MIDI tracks | ✅ | Since 0.7.0. |
| Mouse editing of clips | 🟡 | The edits and commands are tested automatically; dragging is checked by hand (see the M3 checklist). |

## Milestone 4: mixer

| Feature | Status | Notes |
|---|---|---|
| Mixer panel (F9): a strip per track and bus, and the master | ✅ | |
| Volume, pan, mute, solo, on the strips and on the track headers | ✅ | Pan is a balance control: the centre leaves the sound unchanged. |
| Stereo level meters per channel | ✅ | Peak meters, -60 to +6 dB. No loudness (LUFS) meter yet. |
| Buses, buses into buses, refusing loops | ✅ | |
| Sends, before or after the fader | ✅ | The mixer shows up to three sends per track. |
| Solo "in place" | ✅ | See the M4 checklist for how it behaves with buses. |
| Effects slots | ✅ | Up to eight per channel since 0.14.0, with the effects of M13 and M18. |
| Selecting several tracks; group volume/pan moves by the same amount | ✅ | |
| Smooth (click-free) volume, pan and mute changes | ✅ | |
| Delay compensation | ✅ | Since 0.19.0: effects that have to listen ahead (pitch correction, the limiter) don't make their track late. Plug-ins get the same in M19. |
| Mixer automation | ✅ | Since 0.15.0 (M14). |
| MIDI tracks' strips | ✅ | Their instrument plays through them (0.7.0). |
| Mouse handling of the mixer | 🟡 | The settings, sound and group edits are tested automatically; the mouse itself is checked by hand (see the M4 checklist). |

## Milestone 5: recording

| Feature | Status | Notes |
|---|---|---|
| Record armed audio tracks, several at once, each from its own input | ✅ | |
| 24-bit WAV files in the project's Audio folder, saved every second while recording | ✅ | Always at the sound card's sample rate. |
| Count-in before recording; recording from the middle of playback | ✅ | Audio is recorded from the exact start on: if you strum a little early after the count-in, the very beginning of that strum is missing. (MIDI keeps an early note, since 0.18.1.) |
| Automatic latency compensation | ✅ | Uses the measured round trip if measured, otherwise the driver's figure. |
| Latency measurement (Audio settings) | ✅ | Tested against a simulated cable, to the sample. With laptop speakers and a microphone, the distance between them adds about 1 ms per 34 cm. |
| Input monitoring (I) | ✅ | Through the track's effects and fader. Adds the round-trip delay you'd expect; there's no "direct monitoring" switch for interfaces that have it. |
| Punch in/out (on the loop region) | ✅ | The region is red while it's on. What was played outside it stays in the clip, out of sight (drag its edge). If nothing was played inside it, Aether asks whether to keep the recording (0.18.1). |
| Loop recording into takes, choosing takes, splitting to combine takes | 🟡 | Simple version. Proper take lanes and comping come in M23. A pass you stopped in less than a quarter of the way through isn't offered as a take. |
| New recordings replace what was under them | ✅ | Undo brings the old clips back. |
| Recording MIDI | ✅ | Since 0.7.0. |
| Mixer strips: record arm | ⬜ | Arm tracks on their headers for now. |
| Closing a project while recording | ✅ | The recording is finished first, and its clip is there when Aether asks whether to save (since 0.9.0). |
| Recording with a real sound card | 🟡 | The whole path is tested automatically with a simulated sound card; real devices are checked by hand (see the M5 checklist). |

## Milestone 6: MIDI tracks

| Feature | Status | Notes |
|---|---|---|
| Starter synth with six presets and its own settings | ✅ | Kept for projects made before 0.11 (the Synth replaces it for new tracks). |
| MIDI keyboards over USB, switched on automatically (also when plugged in later) | ✅ | Bluetooth MIDI isn't supported yet (Windows needs a different system for it): use USB. |
| A keyboard that's turned off and on again, or unplugged, reconnects by itself (0.18.1) | 🟡 | Tested with pretend keyboards that behave like the real ones; with a real one it's checked by hand (see the M18 checklist). If one ever stays silent, untick it and tick it again in the Audio settings. |
| Playing through the selected / armed / "play through" MIDI track | ✅ | |
| Sustain pedal and pitch bend | ✅ | The mod wheel works in the Synth (0.11.0). Other controllers (expression) are ignored for now. |
| On-screen keyboard, computer-keyboard playing | ✅ | |
| MIDI light in the toolbar | ✅ | |
| Recording MIDI (count-in, punch, loop overdub, latency correction) | ✅ | The sustain pedal is recorded as longer notes, not as pedal movements. A first note played up to 0.1 s early is kept, at the start (0.18.1). If no notes came in, Aether says so (0.18.1). |
| MIDI clips: shown with notes; move, trim, split, duplicate, delete, rename | ✅ | Notes that start before a clip's left edge don't play (as in most DAWs). Trimmed-off notes stay in the clip, out of sight; editing the others doesn't bring them back (0.18.1). |
| MIDI file import (.mid) | 🟡 | Notes only (with the sustain pedal as note lengths). A new project takes the file's tempo; otherwise Aether asks (0.8.0). Tempo changes, time signatures and other controllers in the file are ignored. MIDI export is M22. |
| Choosing which MIDI keyboard plays which track | ⬜ | Every keyboard plays the selected/armed tracks. Per-track MIDI inputs come later. |
| Mouse playing on the on-screen keyboard, real keyboards | 🟡 | Automatic tests use simulated keyboards; real ones are checked by hand (see the M6 checklist). |

## Milestone 7: export

| Feature | Status | Notes |
|---|---|---|
| Export the mix: WAV (16/24/32-bit float), FLAC (16/24-bit), MP3 (128-320 kbps) | ✅ | 44.1 to 96 kHz (MP3 up to 48 kHz). MP3 is constant bit rate, without tags (title, artist) for now. |
| Stems (one file per track, soloed through its effects, sends and the master) | ✅ | Buses don't get stems of their own (their sound is in the stems of the tracks that play into them). Muted and empty tracks are skipped. |
| Whole song or loop region; effect tails; normalize; dither for 16-bit | ✅ | |
| Background export with progress and cancel; never overwrites | ✅ | The Export window blocked the main window until 0.8.1 (fixed). |
| Clipping warning | ✅ | |
| Export runs faster than real time | ✅ | It depends on the number of tracks and effects. A real-time "bounce" option isn't needed: Aether's own instruments and effects work offline. |
| Plug-ins in exports | ⬜ | Plug-ins arrive in M19; some need real-time export, which will come then. |

## Milestone 8: Phase 1 hardening

| Feature | Status | Notes |
|---|---|---|
| Aether's own audio settings: driver, devices, sample rate, buffer size (with ms), inputs, output pair | ✅ | Tested automatically with a simulated sound card; real devices are checked by hand (see the M8 checklist). The ASIO "Open the driver's settings" button is untested without an ASIO interface. |
| MIDI keyboards in the settings, with an activity light | ✅ | Works with your Kawai. Says so when a keyboard can't be connected to, e.g. because another program is using it (0.18.1). |
| Copy / cut / paste clips, box selection, Esc to deselect | ✅ | |
| Drag and drop: onto a track header, anywhere for new tracks, on the start screen for a new project, `.aether` files to open | ✅ | |
| Help > Keyboard shortcuts (F1), with search | ✅ | Changing shortcuts comes with the shortcut editor (M27). |
| Tooltips on every control | ✅ | Checked by an automatic sweep of every window; plain text labels don't have them. |
| 50-track performance tests | ✅ | Engine about 17% of the available time per buffer, edits 0.6 ms, drawing 1 to 4 ms (optimised build). Checked automatically in the Windows build. Projects with hundreds of tracks or long recordings stored on disk (rather than in memory) are M31. |
| Closing or quitting while recording keeps the take | ✅ | Fixed in 0.9.0. |
| Exclusive Mode with a microphone that can't use it | ✅ | 0.9.1: opens without the microphone (or at another sample rate) and says so, instead of going back. |
| Delete project (start screen) | ✅ | 0.9.1. Moves it to the Recycle Bin. |
| Add an effect to several selected tracks | ✅ | 0.9.1. |
| Interface font (Inter) | ✅ | 0.9.1. Themes (dark/light) and interface scaling are M27. |

## Milestone 9: piano roll

| Feature | Status | Notes |
|---|---|---|
| Piano roll window: add (click), move, resize, delete (right-click), select (Ctrl+click, Ctrl+drag) | ✅ | Tested with a simulated mouse; real use is in the M9 checklist. One piano roll window at a time (it switches to the clip you double-click). |
| Hearing notes while editing; clicking the keys | ✅ | Plays on the clip's track only, never recorded. |
| Velocity lane | ✅ | |
| Quantize (strength, swing, note ends), humanize | ✅ | Quantize uses the piano roll's snap grid (1/16 if snapping is off). Groove templates are M24. |
| Scale highlighting (key and scale, saved with the project) | ✅ | Marks on the keys and tinted rows since 0.10.1. Since 0.19.0 the key menu can find the song's key, and pitch correction follows it. "Snap notes to the scale" could come later if wanted. |
| Copy / paste / duplicate notes, transpose, nudge | ✅ | Notes copied in one clip can be pasted into another (within Aether). |
| Editing several clips at once, drum view, MIDI controllers (mod wheel, sustain) in the piano roll | ⬜ | Drums: M11 (step sequencer). Controllers and automation: M14. |
| Double-click an empty MIDI lane to make a clip | ✅ | One bar long, at that bar. |

## Milestone 10: the Synth

| Feature | Status | Notes |
|---|---|---|
| The Synth: 2 oscillators, unison, sub, noise, filter (4 types), 2 envelopes, 2 LFOs, mod wheel, glide, mono/legato, chorus, reverb | ✅ | 24 notes at once. Tested on its sound automatically; how it sounds to you is in the M10 checklist. |
| 23 presets (pads, strings, keys, organ first) | ✅ | Saving your own presets comes with the sound library (M21). |
| Its own window: Simple and Advanced pages, live pictures, tooltips | ✅ | One Synth window at a time (it switches to the track you open). |
| Switching a track between the Synth and the starter synth | ✅ | Track menu > Instrument. |
| Mod wheel | ✅ | Live only: recording the mod wheel into clips comes with automation (M14). |
| Aftertouch, MPE, wavetables, FM | ⬜ | Not planned for now; tell me if you want any. |

## Milestone 11: drums

| Feature | Status | Notes |
|---|---|---|
| Drum tracks ("+ Drums", Ctrl+Shift+D) with a 16-pad drum kit | ✅ | Any MIDI track can switch to the drum kit (track menu > Instrument). |
| 62 drum sounds and 6 kits (Tight kit, 808, Electronic, Lo-fi, Cinematic, Deep) | ✅ | Made by Aether's own code, so they're free to share. Recorded (sampled) acoustic kits come with the sampler and sound library (M12, M21). The Lo-fi kit was rebuilt in 0.16.1 (warm instead of crunchy), with lo-fi versions of all its sounds. |
| Your own sounds on pads (drop a file on a pad, or Choose sound > From an audio file) | ✅ | Copied into the project's Audio folder. |
| Per-pad tune, volume, pan, attack, length, choke groups; kit volume | ✅ | |
| Drum editor window: step sequencer (1/8, 1/16, 1/32 steps; 1 to 8 bars), accents, velocity lane, swing | ✅ | One drum editor window at a time. Space plays just the pattern (0.12.1), or with the song. |
| Playing a drum sound at different pitches (e.g. an 808 bass line) | ✅ | Since 0.13.0: a pad's "Play it as notes..." makes a sampler track with Slide (see M12). |
| Repeating patterns: drag a pattern's right edge to repeat it | ✅ | Works for any MIDI clip (clip menu > Repeat pattern). |
| Saving your own kits | ⬜ | Comes with the sound library (M21). Meanwhile a kit you change is saved in its project. |
| Per-pad outputs to separate mixer channels | ⬜ | Not planned yet; tell me if you want it. |
| Fixed: playing notes while the Synth window is open | ✅ | The Synth window has its own keyboard (from 0.11.0 testing). |

## Milestone 12: the sampler and recorded instruments

| Feature | Status | Notes |
|---|---|---|
| Sampler: key zones, velocity layers, round robin, loops, envelope, tone, tuning, Poly/Mono/Slide/Legato, glide | ✅ | 64 notes at once. Legato since 0.16.1 (the solo instruments start in it). Since 0.16.1, notes more than 3 semitones above a recording are filtered so they don't get a harsh edge. |
| 28 recorded instruments in the installer (pianos, strings, woodwinds, brass, mallets, harp, organ) | ✅ | Public-domain (CC0) recordings by Versilian Studios. Since 0.16.1 all at the same safe level (until then most brass and winds were so loud that chords went over the maximum and distorted). A grand or upright piano takes about 130-145 MB of memory while a track uses it; most others 10-80 MB. Not there: guitars, bass guitar, electric pianos and choirs, which aren't in the public-domain libraries Aether uses (your own recordings or SFZ instruments can fill the gap). |
| Held notes on strings, winds, brass and organ last as long as the key is held | ✅ | Loops made by the pack builder; a faint repeat may be audible on some notes every two seconds. Tell me which. |
| Your own sounds: one recording (pitch found automatically), several or a folder (laid out by note names), SFZ instruments | ✅ | SFZ: the common opcodes (keys, velocities, round robin, tuning, volume, pan, loops, envelope). Release samples, crossfades and filters in SFZ files are left out. |
| 808 bass lines from drum pads, with Slide | ✅ | Since 0.13.1 "Play it as notes..." moves the pad's hits onto the new track and opens the piano roll. |
| Recordings played higher or lower are faster or slower (and shorter or longer) | ✅ (by design) | That's how samplers (and 808s) work. Audio clips can be transposed without changing speed since M17 (the sampler's recordings still play like a sampler). |
| Recordings let go when no track uses them | ✅ | After 20 seconds. |
| Editing zones by hand (dragging key ranges) | ⬜ | Recordings are laid out by their names or the SFZ file. Tell me if you need it. |
| Streaming long recordings from disk | ⬜ | Everything is held in memory (see above). |

## Milestone 13: effects

| Feature | Status | Notes |
|---|---|---|
| EQ, compressor, limiter, gate, de-esser, saturation, filter, chorus, delay, reverb | ✅ | On tracks, buses and the master, up to eight per channel. Aether's own code. (Pitch correction: see Milestone 18.) |
| Each effect in its own window, with a picture of what it does | ✅ | The EQ's points can be dragged. The compressor, limiter, de-esser and gate show what they're doing as the song plays. |
| 77 presets for vocals, instruments and the whole song | ✅ | Saving your own presets: ⬜ (with the sound library, M21). Meanwhile, settings you change are saved in the project. |
| 18 ready-made chains (vocals, instruments, the whole song) | ✅ | One undo step each. |
| New Reverb (pre-delay, low cut) and a low cut on the Delay | ✅ | Old projects keep their reverb settings, but the reverb sounds a little different (fuller). |
| Gradual soft-to-loud on the recorded instruments | ✅ | From M12 testing. |
| The limiter's 1.5 ms look-ahead | ✅ | Since 0.19.0 a track with a limiter stays in time with the others. |
| A frequency analyser (spectrum) behind the EQ's curve | ⬜ | Not planned yet; tell me if you'd use it. |
| Sidechain (e.g. the bass ducking under the kick) | ⬜ | M24. |
| Loudness (LUFS) meter for the master | ⬜ | Not planned yet. |
| Changing effect settings over time | ✅ | Automation, since 0.15.0 (M14). |

## Milestone 14: automation

| Feature | Status | Notes |
|---|---|---|
| Lanes under each track (the A button), several per track, hide/show | ✅ | |
| Volume, pan, mute, sends, effect settings and on/off, instrument settings | ✅ | Plug-ins' settings come with plug-ins (M19). |
| Drawing: add, drag, remove points; bent lines; switches and choices jump | ✅ | On the grid, or anywhere with Alt. |
| Recording moves (Write automation) from any control, as the song plays | ✅ | Like "touch" in other DAWs: while you hold a control it writes; let go and the lane carries on. |
| Faders and knobs follow their automation | ✅ | |
| Included in exports | ✅ | |
| The master channel's automation | ⬜ | The master has no lane row yet. Automate a bus that everything plays into, or ask for it. |
| Copying a lane's points onto other tracks | ✅ | Since 0.15.1 (lane menu). Selecting several points at once inside a lane: not yet. |
| Automation moving with clips | ⬜ | Lanes belong to the track, not the clips: moving a clip leaves its automation where it was (as in most DAWs). |
| How precisely changes land | 🟡 | The engine reads the lanes every 512 samples (about 10 ms) and smooths the changes; fine for fades and sweeps, not for changing something on an exact sample. |
| Fixed from M13 testing: crackles when switching effects on, "laser" sound when changing delay or reverb presets | ✅ | |
| Removing a whole chain at once | ✅ | From M13 testing. |

## Milestone 15: timing for MIDI

| Feature | Status | Notes |
|---|---|---|
| Finding the tempo of MIDI played without the metronome, following speeding up and slowing down | ✅ | Aether's own beat finder (no third-party code). Tested automatically on made-up performances: steady, speeding up, rubato, rests and held chords, pick-ups, melodies alone; real playing is in the M15 checklist. It needs at least 6 notes or chords over 2 seconds. |
| Picture of the playing with the beats and bars found; half / twice as fast; a tempo you type; moving bar 1 | ✅ | |
| Make it steady (at the tempo played or the song's), with a strength | ✅ | Within a beat, notes keep their place (Quantize tightens that too). Choosing the tempo played gives the whole song that one tempo (its tempo changes are replaced). |
| Make the song's tempo follow the playing, every bar or every beat | ✅ | The notes keep their exact timing. Before the playing, one tempo change (a "lead-in") makes bar 1 of the playing start on a bar line; that empty bar can be fast or slow (you only notice it in the tempo lane and the metronome). If you started playing within about a quarter of a second of the song's start, bar 1 starts at the song's start instead, and its first beat is that little bit longer. |
| Several clips fixed together (e.g. piano and bass) | ✅ | Other clips keep their place in the bars, as with any tempo change (audio clips too, if they follow the tempo: M17). Recordings can be fixed together with MIDI clips. |
| Music with two good answers | 🟡 | A slow ballad with fast arpeggios may be found at twice its tempo, and music in 6/8 or 12/8 at the speed of two eighth notes: use Half as fast, or type the tempo. Bar 1 is guessed from bass notes and long chords; check it in the picture. |
| Each fix starting from how it was played; "Put it back as I played it" | ✅ | Since 0.17.1. The clips remember when each note was played and the song's tempo before the fix (saved with the song). A clip moved by hand afterwards is taken as it is now; notes moved by hand keep their place among the others. |
| Offering it after recording without the metronome | ✅ | Off at first: tick the box in the window. |
| Quantize whole clips or tracks from the timeline (Q, grid, strength, swing, note ends) | ✅ | On the song's grid (bars from their start), so clips that don't start on a grid line still end up on it. |
| Repeating patterns (drum patterns) | ⬜ (by design) | They're already in time: Fix timing leaves them out (Quantize works on them). |
| Tempo and timing of recorded audio | ✅ | Since 0.18.0: see Milestone 17. |

## Milestone 16: sound effects and cinematic sounds

| Feature | Status | Notes |
|---|---|---|
| Sound effects from the timeline (right-click a lane > Add a sound effect here) | ✅ | Riser (noise), Riser (synth), Reverse swell (end on the nearest bar line, 1 to 8 bars at the song's tempo), Downlifter, Impact, Boom, Whoosh. Made by Aether's code, saved once in the song's Audio/Sound effects folder. Tested automatically on their sound (rising, falling, clean ends) and placement; how they sound to you is in the M16 checklist. |
| Cinematic drum kit and 13 cinematic drum sounds | ✅ | Taiko, big toms, big snare, stomp, impact, boom, metal hit, gong, ticker, reverse cymbal, whoosh. |
| Swapping a sound effect for another, changing its length, making it again at the song's tempo | ✅ | Since 0.17.1, from the clip's right-click menu; it stays on its bar line. |
| A riser that changes length by itself when the tempo changes | ✅ | Since 0.18.0 sound effects follow the tempo (stretched). Make it again at the song's tempo gives a fresh one, unstretched. |
| More effects (braams, hits with pitch, glitches, vinyl stops...) | ⬜ | Tell me which you'd use; recorded sounds come with the sound library (M21). |

## Milestone 17: stretching and audio timing

| Feature | Status | Notes |
|---|---|---|
| Time-stretching and pitch-shifting | ✅ | Signalsmith Stretch (MIT). Tested automatically: pitch kept when stretched, pitch shifted when transposed, every hit within 6 ms of where it should be, no click at a cut, the same result every time. Since 0.18.1 the first moment of every hit keeps its natural speed. It sounds best for modest changes (about 0.75 to 1.5 times the speed); much bigger changes smear drum hits a little. |
| Audio clips that follow the tempo (stay in their bars) | ✅ | Clip menu. Recordings made with the metronome, loops with a tempo in their name, and sound effects follow it by themselves. Made in the background, about a second per minute of recording: a long recording is made again whole after a change to its warp markers (it plays the earlier result meanwhile). Trimming, cutting, moving and copying need nothing made again (0.18.1). Held in memory, like the recordings. |
| Warp markers you can drag | ✅ | On clips that follow the tempo and don't loop. New ones go on the hit under the mouse (0.18.1). A looping clip follows the tempo through its own tempo only. |
| Transposing audio clips | ✅ | Up to 2 octaves either way. A voice shifted a long way sounds unnatural; the pitch correction's Transpose keeps its character (M18). |
| Finding the beat of a recording; Fix timing (steady or follow) for recordings | ✅ | Hits found automatically. In 0.18.1 tested on 64 made-up takes in several styles, with noise, ghost notes and drifting tempo: 96% of beats and 97% of bar starts right. Not yet tested on many real recordings. Works best on clear hits (drums, guitar, piano); slow pads and vocals have few clear hits, so the beat may not be found. |
| Quantize recordings | ✅ | The clearest hit for each grid line moves towards it; ghost notes between keep their place (0.18.1). Together with selected MIDI clips, in one undo step. |
| Exporting stretched clips | ✅ | Each is stretched once for the mix and all the stems, on several cores; can be cancelled (0.18.1). |
| The tempo of a loop without one in its name | 🟡 | Not guessed: type it (clip menu > Its own tempo), or use Fix timing. |

## Milestone 18: pitch correction

| Feature | Status | Notes |
|---|---|---|
| Pitch correction ("auto-tune") as an effect: key, scale, speed, humanize, amount | ✅ | From a gentle touch-up to the robotic sound. Follows one voice (or an instrument playing one note at a time) from 65 to 1400 Hz; use it on one voice, not on chords or a whole song (there it mostly does nothing, but pulls at a note now and then). Tested automatically and measured on real recordings (singers, speech, saxophone, cello, violin, flute...): at full speed, sung notes end up within a hundredth of a semitone, and the voice sounds as clear as before; noise, hum and echo in the recording hardly matter, but the right key does. How it sounds on **your** voice is in the M18 checklist. |
| Its window: what was sung and where it went, drawn as the song plays; keys to allow or leave out notes | ✅ | |
| Harmonies (a third, a fifth, a sixth, an octave), following the key | ✅ | One harmony per effect, mixed with the voice. |
| A deeper or lighter voice (Character) | ✅ | Changes the voice's sound without its pitch. |
| Finding the song's key, from its notes or its recordings | ✅ | In the effect's window, and in the piano roll's key menu. Major and minor keys. On made-up recordings it was right for about 85 to 90% (much less if badly sung); it says when it isn't sure, and offers the other key. |
| Effects that listen ahead stay in time | ✅ | Pitch correction needs 18 ms, the limiter 1.5 ms: their tracks are played that much earlier. Buses, sends, loops, automation and exports too. |
| Hearing yourself through pitch correction while you sing | 🟡 | With monitoring on, you hear yourself 18 ms late, on top of the sound card's own delay (it can't listen ahead to what you haven't sung yet). The recording itself isn't affected. The window says so. |
| Editing a recorded vocal note by note | ⬜ | Later. For now: Humanize, Amount, automation of any setting, or leaving notes out. |
| A damaged recording can't silence or crash an effect | ✅ | Broken samples ("not a number") are played as silence. |

## Everything else

| Area | Status | Milestone |
|---|---|---|
| VST3 / CLAP plug-ins | ⬜ | M19 / M30 |
| Sound library | ⬜ | M21, M25 |
| Import/export with other DAWs | 🟡 | MIDI file import since 0.7.0; the rest in M22, M28, M29 |
