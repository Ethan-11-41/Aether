# Milestone 17: what to test

**Everything here is also in the [M18 checklist](M18-checklist.md), together with what's new in
0.19.0: use that one.**

About an hour. Install **Aether-Setup-0.18.1.exe** (0.18.0 with a round of fixes; you don't need
0.18.0 first) from the newest green run on the
[Actions page](https://github.com/Ethan-11-41/aether/actions) (under **Artifacts**). As before,
if Windows blocks the download, check Windows Security > Protection history (see 0.12.0).

If you haven't tried 0.17.1 yet (keyboard touch, Legato fix, timing put-back, swapping sound
effects), it's sections 4 and 5 of the M16 checklist, and it's in this installer too.

You'll need a song with a recording in it: anything with clear hits is best (drums, guitar,
piano, claps; your voice counting "one, two, three, four" works too). A drum loop file whose name
has its tempo in it (e.g. "Drums 90 BPM.wav"; free loop sites name them like this) is good for
section 2.

## 1. A recording that follows the tempo

1. Record a few bars of something **with the metronome on** (or use one you have: right-click it >
   **Follow the song's tempo**).
2. **You should see** "in time" on the clip's title.
3. Change the song's tempo with the tempo box at the top (the BPM: drag it, or double-click it and
   type, e.g. 100).
   **You should see** the clip keep its place in the bars (it gets longer), and for a moment
   "stretching..." on it. **You should hear** it slower, in time with the metronome, at the same
   pitch.
4. Ctrl+Z puts the tempo back, and the clip with it.
5. Untick **Follow the song's tempo**: it plays at its own speed again (out of time if the tempo
   changed). Ctrl+Z.
6. Change the song's tempo again (so the clip is stretched), then cut the clip in two in the middle
   of a ringing sound: put the playhead there and press **S**. Play across the cut.
   **You should hear** no click and no gap, as if it weren't cut.

## 2. A loop at another tempo

1. Drag in a loop whose name says its tempo (e.g. "Drums 90 BPM.wav") into a song at 120 BPM.
   **You should see** "in time" on it, and it fills exactly its bars (a 2-bar loop: 2 bars).
2. Play it with the metronome: **in time**. Right-click > **Loop this clip**, then drag its right
   edge to repeat it: still in time.
3. If a loop doesn't say its tempo in its name: right-click > Follow the song's tempo, then
   **Its own tempo > Type its tempo** (if you know it), or use Fix timing (section 4).

## 3. Warp markers

1. On a clip that follows the tempo, **double-click the waveform** near a hit (e.g. a snare).
   **You should see** a small triangle at the top of the clip, with a line down through it, exactly
   where the hit starts (hold Alt while double-clicking to put it exactly under the mouse instead).
2. Drag the triangle left or right: that hit moves, and the audio before and after it stretches
   to fit (the clip's start stays put). Let go on a beat line: **you should hear** the hit there.
   Just clicking the triangle, without dragging, should change nothing.
3. Right-click the triangle > **Remove this warp marker**. Right-click the clip > **Remove the
   warp markers** removes all of them.

## 4. Fixing the timing of a recording

1. Record (or import) something you played **without** the metronome: drums, strumming, piano.
2. Right-click it > **Fix timing**. **You should see** the same window as for MIDI, with your hits
   as short bars and the beats Aether found as lines.
3. **Make it steady** > Apply: the recording is stretched so every beat is on the grid. Play it
   with the metronome: in time. (You'll see warp markers on every beat.)
4. Open **Fix timing** again and choose **Make the song's tempo follow your playing**: the
   recording goes back to sounding exactly as you played it, and the tempo lane follows you.
5. Trim a bit off the clip's start or end, then fix it again the other way: **the part you trimmed
   off should stay off**.
6. Right-click it > **Put the timing back as I played it**: as it was before any fix (still
   trimmed).
7. If you recorded a guitar and a keyboard together: select both clips (Ctrl+click), then **Fix
   timing** on either. Both are fixed together and stay together.

## 5. Quantize and pitch

1. Select a recording that's a little loose (played with the metronome), press **Q**, choose
   1/8 or 1/16 and 100% > Apply: its hits move onto the grid, the first and last ones too. (With a
   MIDI clip selected as well, both are quantized, and one Ctrl+Z undoes both.)
2. Right-click any audio clip > **Pitch > Up a semitone**: **you should hear** it higher, same
   speed, and see "pitch +1" on it. **Back to the original pitch** undoes it.
3. Export the song (**File > Export audio...**) with **Stems** ticked too: the stretched and
   transposed clips sound in the files as they do in Aether. While it says "stretching clips",
   **Cancel** should stop it at once.

## 6. Notes that stop when you let go

1. Select a MIDI track with a sound that lasts (an organ or a pad). Hold a key on your keyboard,
   click another MIDI track, then let go of the key: **the note should stop**. Try it with the
   pedal held too.
2. On a Synth track, hold a chord while you change **Voices** (in the Synth's window), then let
   go: **every note should stop**.
3. If a note ever keeps sounding, press **Stop** (twice if the song is playing) to end it, and tell
   me what you did just before.

## 7. Recordings that keep what you played

1. Arm a MIDI track (**R** on the track), set the count-in to 1 bar (the box next to the
   metronome), press **R** on the computer keyboard and play a chord right on beat one, as you
   normally would (don't try to be late).
   **You should see** that first chord in the clip, at its very start.
2. The same with the loop on, for two or three passes: the first chord of every pass should be
   there.
3. Turn the loop off, drag over bars 5 and 6 in the strip at the top of the ruler, and press **P**
   (Punch in/out: only record inside that region). The region turns red and says "Records only
   here". Record a few notes from bar 1, and stop before the playhead reaches bar 5.
   **You should see** a question: keep the recording, or delete it. Until now, Aether deleted it
   without a word, so if a recording ever vanished on you, this may be why. Press P again to turn it
   off.

## 8. Unplugging things and plugging them in again

1. With Aether open and a MIDI track selected, play a few notes on your Kawai. Turn it off (or pull
   out its USB cable), wait about ten seconds, and turn it on again.
   **You should hear** it play in Aether again within a few seconds, without restarting Aether.
2. Once more, but hold a key and the pedal while pulling out the cable: the sound should end by
   itself after a moment.
3. If it stays silent, untick the keyboard in the Audio settings and tick it again, and tell me
   whether that helped (and what the yellow text there says, if there is any).
4. If you have a USB microphone or headset (skip this if not): choose it in the Audio settings,
   record something on an audio track, and pull its cable out while recording.
   **You should see** the recording end within a second or two, a message saying so, and the clip
   with what you had recorded.
5. Plug it in again, wait a few seconds, and record again: it should work, without restarting
   Aether or choosing it again.
6. The same with headphones that have their own USB cable: pull them out while a song plays. The
   sound should go on through the computer's speakers, and move back to the headphones when you
   plug them in.

## Not there yet (so don't worry about these)

- Big tempo changes (much more than 1.5 times faster or slower) smear drum hits a little.
- Voices transposed a long way sound unnatural (no formant correction yet). Pitch correction
  ("auto-tune") is the next milestone, M18.
- The tempo of a loop is only read from its name, not guessed from its sound.
- Warp markers only on clips that don't loop.
- Recorded **audio** starts exactly at the end of the count-in, so if you strum a little early, the
  very beginning of that strum is missing. (MIDI keeps it, see section 7.)
- Slow sounds (pads, held vocals) have few clear hits, so Fix timing may not find their beat.

## Reporting back

Does a recording stay in time when you change the tempo, and does it sound natural? Do the warp
markers do what you expect? Did Fix timing find the beat of your recordings (and if not, what was
played, and what tempo did it say)? Anything that sounds wrong (smeared, echoey, a click), and on
what kind of sound.
