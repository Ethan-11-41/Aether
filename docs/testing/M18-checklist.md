# Milestone 18: what to test (and everything since 0.17.1)

This is the only checklist you need. It has the new pitch correction, and everything from the
0.17.1, 0.18.0 and 0.18.1 checklists that you hadn't tried yet.

Install **Aether-Setup-0.19.0.exe** from the newest green run on the
[Actions page](https://github.com/Ethan-11-41/aether/actions) (under **Artifacts**); you don't need
the versions in between. GitHub keeps the file there until about 24 March 2027; if it's gone, ask
me for a new one. As before, if Windows blocks the download, check Windows Security > Protection
history (see 0.12.0).

| Part | What it's about | What you need | About |
|---|---|---|---|
| **A** (sections 1 to 6) | Pitch correction (new) | A recording of one voice, headphones | 40 minutes |
| **B** (sections 7 to 11) | Playing and recording on your Kawai, unplugging things | The Kawai | 30 minutes |
| **C** (sections 12 to 16) | Recordings that follow the tempo, fixing their timing | A recording with clear hits, a drum loop | 50 minutes |
| **D** (section 17) | Changing sound effects | A song with a chorus or drop | 10 minutes |

It doesn't have to be done in one go, or in this order. **If you only have half an hour**, do
sections 1, 2, 7, 9 and 10.

---

# Part A: pitch correction

Record yourself singing a few lines of one of your songs, or use a vocal you already have. Wear
headphones while you record, so the microphone hears only your voice. It doesn't have to be good:
a little out of tune is ideal, and long notes show it best.

## 1. A gentle touch-up

1. Open the mixer (**F9**). On the vocal's strip, click **+ Effect > Pitch correction**.
   **You should see** its window: a small piano keyboard on the left, and a picture next to it.
   In the strip, it sits above any effects that were already there.
2. Click **Find the key**. **You should see**, after a second or two, which key the song is in, and
   that key's notes light up on the keyboard. If it isn't sure, it says so and shows a second
   button, for example **Use E minor**: click it to switch between the two while the song plays,
   and keep the one that sounds right. If you know the key, you can choose it under **Key** and
   **Scale** instead.
3. Play the song. **You should see** two lines: orange is what you sang, blue is where it's moved
   to. Above them it says how far off you are ("A4, 25 cents flat"; 100 cents is one key on the
   piano). **You should hear** your voice more in tune, and still like you.
4. Click **On** (top right) to switch it off and on while it plays: compare. The voice should stay
   exactly in time either way.
5. Turn **Speed** up: the notes get straighter. Turn **Humanize** up: long notes keep more of their
   own movement. Turn **Amount** down: it only goes part of the way.

## 2. The robotic sound

1. Choose the preset **Robotic (the auto-tune sound)**. **You should see** the blue line become flat
   steps, and hear the well-known effect.
2. Try **Tight pop vocal** and **Light touch** too.
3. **If many notes jump to the wrong place, the key is probably wrong**: try the other key it
   offered, or choose it yourself. The key matters far more than how good the recording is.
4. Listen for clicks, a rough or underwater sound, or a single note that goes wrong. If you hear
   one, note where in the song and which preset.

## 3. Choosing the notes yourself

1. If a note keeps going to the wrong place, click that note on the window's keyboard: it goes dark,
   and the voice is never moved there. Click it again to allow it. (**Scale** then says **My own
   notes**.) Ctrl+Z takes it back.
2. Open a MIDI clip in the piano roll. The **Key** menu at the top has **Find the key** at the
   bottom, and the key you set there is the one pitch correction follows.

## 4. Harmonies, and another voice

1. Choose **A third above** (under "Add a harmony"). **You should hear** a second, quieter voice
   singing along above yours, and it should fit the song's key. Try **An octave below** as well.
2. Under "Change the voice", try **Deeper voice**, **Lighter voice**, **Giant** and **Chipmunk**.
3. Remove the effect (right-click it in the mixer > **Remove**), and add **+ Effect > Vocals >
   Vocal: in tune, clear and up front** instead: five effects at once, with pitch correction first.
   One Ctrl+Z takes them all away.

## 5. Everything stays in time

1. Put pitch correction on a track with a clear beat to it (a vocal with sharp consonants, or even
   a clap), and play it with the metronome or your drums. **You should hear** no difference in
   timing with the effect there, switched off, or removed.
2. Export the song (**File > Export audio...**) and listen to the file: the same as in Aether.

## 6. Singing into it

1. On the vocal's track, click **I** (hear yourself) with your headphones on, and sing.
   **You should hear** yourself corrected as you sing, a little late: it has to listen a moment
   ahead (18 ms, on top of your sound card's own delay). Its window says so too.
2. Record a line like that. Then switch the effect off and play it: the recording is what you
   really sang. The effect only changes how it's played, so you can change your mind later.
3. If hearing yourself late is annoying, switch the effect off while you record, and on again
   afterwards.

---

# Part B: playing and recording on your Kawai

## 7. Keyboard touch, and its name (0.17.1)

1. **Settings > Audio settings**, under **MIDI keyboards**: set **Touch** to **Light** (or Very
   light) and play softly. **You should hear** it come out louder than before, with the loudest
   notes as loud as ever. Record a few notes: they play back as you heard them. (For a whole track,
   its volume in the mixer goes up to +6 dB too.)
2. In the same place, the Kawai should now show as **"Kawai keyboard (MIDI device)"** (or similar).
   If it still says only "MIDI device", send me the log (**Help > Open log folder**, the file
   Aether.log): it now notes what Windows calls it.

## 8. Notes that stop when you let go (0.17.1 and 0.18.1)

1. Pick a horn or a solo instrument, set its **Voices** to **Legato**, play a few notes and let go:
   they stop. Hold a key, switch Voices to **Poly** (or Mono) while holding it, then let go: **it
   should stop** (before, it kept playing in the background).
2. Select a MIDI track with a sound that lasts (an organ or a pad). Hold a key, click another MIDI
   track, then let go of the key: **the note should stop**. Try it with the pedal held too.
3. On a Synth track, hold a chord while you change **Voices** (in the Synth's window), then let go:
   **every note should stop**.
4. If a note ever keeps sounding, press **Stop** (twice if the song is playing) to end it, and tell
   me what you did just before.

## 9. Recordings that keep what you played (0.18.1)

1. Arm a MIDI track (**R** on the track), set the count-in to 1 bar (the box next to the
   metronome), press **R** on the computer keyboard and play a chord right on beat one, as you
   normally would (don't try to be late).
   **You should see** that first chord in the clip, at its very start.
2. The same with the loop on, for two or three passes: the first chord of every pass should be
   there.
3. Turn the loop off, drag over bars 5 and 6 in the strip at the top of the ruler, and press **P**
   (Punch in/out: only record inside that region). The region turns red and says "Records only
   here". Record a few notes from bar 1, and stop before the playhead reaches bar 5.
   **You should see** a question: keep the recording, or delete it. Press P again to turn it off.

## 10. Unplugging things and plugging them in again (0.18.1)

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

## 11. Fixing the timing again and again (0.17.1)

1. On a MIDI clip you played freely, **Fix timing**, make it steady at 90, Apply. Open **Fix timing**
   again: **you should see** your playing as you played it (going between tempos), and a note saying
   so. Choose **Make the song's tempo follow your playing**, Apply: the tempo lane shows your real
   tempo going up and down, not 90 everywhere.
2. Open it once more and click **Put it back as I played it**: the notes and the song's tempo are
   back as they were before any fix (also in the clip's right-click menu).

---

# Part C: recordings that follow the tempo (0.18.0 and 0.18.1)

You'll need a song with a recording in it: anything with clear hits is best (drums, guitar, piano,
claps; your voice counting "one, two, three, four" works too). A drum loop file whose name has its
tempo in it (e.g. "Drums 90 BPM.wav"; free loop sites name them like this) is good for section 13.

## 12. A recording that follows the tempo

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

## 13. A loop at another tempo

1. Drag in a loop whose name says its tempo (e.g. "Drums 90 BPM.wav") into a song at 120 BPM.
   **You should see** "in time" on it, and it fills exactly its bars (a 2-bar loop: 2 bars).
2. Play it with the metronome: **in time**. Right-click > **Loop this clip**, then drag its right
   edge to repeat it: still in time.
3. If a loop doesn't say its tempo in its name: right-click > Follow the song's tempo, then
   **Its own tempo > Type its tempo** (if you know it), or use Fix timing (section 15).

## 14. Warp markers

1. On a clip that follows the tempo, **double-click the waveform** near a hit (e.g. a snare).
   **You should see** a small triangle at the top of the clip, with a line down through it, exactly
   where the hit starts (hold Alt while double-clicking to put it exactly under the mouse instead).
2. Drag the triangle left or right: that hit moves, and the audio before and after it stretches
   to fit (the clip's start stays put). Let go on a beat line: **you should hear** the hit there.
   Just clicking the triangle, without dragging, should change nothing.
3. Right-click the triangle > **Remove this warp marker**. Right-click the clip > **Remove the
   warp markers** removes all of them.

## 15. Fixing the timing of a recording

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

## 16. Quantize and pitch

1. Select a recording that's a little loose (played with the metronome), press **Q**, choose
   1/8 or 1/16 and 100% > Apply: its hits move onto the grid, the first and last ones too. (With a
   MIDI clip selected as well, both are quantized, and one Ctrl+Z undoes both.)
2. Right-click any audio clip > **Pitch > Up a semitone**: **you should hear** it higher, same
   speed, and see "pitch +1" on it. **Back to the original pitch** undoes it.
3. Export the song (**File > Export audio...**) with **Stems** ticked too: the stretched and
   transposed clips sound in the files as they do in Aether. While it says "stretching clips",
   **Cancel** should stop it at once.

---

# Part D: sound effects

## 17. Changing a sound effect in place (0.17.1)

1. Right-click an empty part of an audio track's lane just before the bar where your chorus or drop
   starts: **Add a sound effect here > Riser (noise) > 4 bars**. It ends exactly on that bar.
2. Right-click the riser: **Swap for another sound effect > Reverse swell (4 bars)**. **You should
   see** the same clip become a reverse swell, still ending on the bar.
3. **Length > 2 bars**: it gets shorter from the front and still ends on the bar.
4. **Swap for another sound effect > Impact**: the impact sits right **on** the bar the riser was
   rising into. Swap back to **Riser (noise)**: it rises into that bar again.
5. Turn it down (**Volume > Quieter**) and swap again: the volume stays.
6. Change the song's tempo (e.g. 120 to 90): the riser stretches and still ends on its bar.
   Right-click it > **Make it again at the song's tempo** makes a fresh one, unstretched. Each of
   these is one Ctrl+Z.

---

## Not there yet (so don't worry about these)

- Pitch correction follows **one voice at a time**. On chords, a choir or a whole song it mostly
  does nothing, and pulls at a note now and then: it isn't meant for those.
- Moving single notes of a recorded vocal by hand (as in Melodyne) comes later.
- "Find the key" only knows major and minor keys, and it can be wrong, above all with only a short
  or badly out-of-tune recording to go by. Trust your ears.
- Recordings stretched much more than 1.5 times faster or slower smear drum hits a little.
- The tempo of a loop is only read from its name, not guessed from its sound.
- Warp markers only on clips that don't loop.
- Recorded **audio** starts exactly at the end of the count-in, so if you strum a little early, the
  very beginning of that strum is missing. (MIDI keeps it, see section 9.)
- Slow sounds (pads, held vocals) have few clear hits, so Fix timing may not find their beat.
- Plug-ins (VST3) are the next milestone, M19.

## Reporting back

The most useful things to tell me:

- **Pitch correction**: does your voice still sound like you with **Natural**? Did it find the right
  key (and what is the right one)? Any clicks, rough spots or wrong notes: where, and with which
  preset?
- **The Kawai**: does the touch setting feel right, does it come back after being unplugged, and does
  any note ever hang?
- **Recordings**: do they stay in time when you change the tempo, and sound natural? Did Fix timing
  find the beat (and if not, what was played, and what tempo did it say)?
- Anything that surprised you or that you had to look for.
