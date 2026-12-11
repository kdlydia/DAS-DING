# vtl_voiced

Voiced with two operations backed by VocalTractLab: an overtone ladder, and Nonsense, speech through a wandering mouth played live.

`OvertoneLadder` is a Yantra transformer registered with Voiced. Give it a sung vowel and it answers with JD3, VTL's model voice, singing at the singer's pitch. First the matched vowel moves to its overtone (the harmonic nearest the singer's F2). Then comes a ladder that lifts each harmonic in turn, from 450 to 2900 Hz.

It is a C++ port of the picker in `vtl-kit/overtone`:
1. Find the held note, its pitch and F1–F3 (Burg LPC, as Praat does it).
2. Match the vowel to a shape in the library.
3. Measure the glottal source at this pitch.
4. Predict the best shapes for each harmonic, render them and keep what really lifts.

## Using it

- **Record:** "+" opens the capture window. Record, stop, "add here".
- **Apply:** "operations" → "add operation" → Transformer → OvertoneLadder, then "apply". It runs on the selection, or on the whole active stream when nothing is selected. The answer is a new stream.
- **Settings:** the config panel holds them (range, steps, hold and move times, glottis, with or without the vowel at the start). What it found and measured is in the results tree.
- **At start:** the trainer's takes (`../vtl-kit/overtone/takes`) are added. With `k_ladders_at_start` on, the operation runs on each of them, about 10–15 s per take, and the terminal prints each result next to what the Python trainer found for the same take.

## Nonsense

`Nonsense` (in "add operation" → Transformer) sings a take's melody and loudness through a mouth that wanders between random shapes. It follows pitch and loudness every 2.5 ms, holds the last pitch where nothing is pitched, and turns loudness into lung pressure. The targets come from the trainer's library of 5689 open JD3 shapes, so the mouth never closes and fast rates don't clip. Settings:

- `rate`: targets per second. 0 follows the take, about two per syllable heard, so the answer keeps your rhythm too.
- `rate_end`: higher than `rate` makes an accelerando.
- `jump`: 0 drifts between neighbouring shapes, 1 jumps anywhere.
- `hold`, `vowels_only` (JD3's 15 vowels only), `pitch_ratio`, `glottis` (modal, pressed, breathy, hoarse), `pressure`, `seed`.

The results tree spells each answer as the nearest JD3 vowel to each shape, in SAMPA.

**Live:** say or sing a phrase into the mic and stop. About 1–2 s later it answers in nonsense with your melody, and both go into Voiced as "phrase N · you" and "phrase N · character". Each phrase gets the next of three characters:

- babble: your speed, any shape;
- drift: 2.5 shapes a second between neighbours, pressed voice;
- rush: an accelerando from 3 to 60 shapes a second, hoarse voice.

It doesn't listen while it answers, and a phrase less than 30% pitched (a noise, a cough, the room) gets no answer. Still, use headphones. A phrase starts 15 dB above the room's noise and ends after 0.3 s of quiet, or at 8 s.

**At start** it answers the karaoke take (`vtl-kit/audio/karaoke2.wav`) in all three characters. OvertoneLadder no longer runs on the six takes at start; set `k_ladders_at_start` in `src/user_project.hpp` to bring that back.

## OSC

The rings, the cube, a phone or anything else can set Nonsense's settings over the character's. It listens on UDP port 9000, from this laptop or any other on the same network (`mayaflux.json` turns UDP on).

| Address | Value |
|---|---|
| `/nonsense/rate` | shapes per second (0 follows your speed) |
| `/nonsense/rate_end` | shapes per second at the end (accelerando) |
| `/nonsense/jump` | 0 neighbours … 1 anywhere |
| `/nonsense/hold` | 0 … 0.95 |
| `/nonsense/pitch` | semitones, −36 … 36 |
| `/nonsense/pressure` | lung pressure, default 12000 |
| `/nonsense/glottis` | 0 pressed, 1 modal, 2 breathy, 3 whisper, 4 hoarse, 5 hoarse2, or the name |
| `/nonsense/release` | all settings back to the character's, or only the one named |

A setting holds from the first value until released. An answer takes the values as they are when your phrase ends. The printout after each answer shows what OSC set.

Other addresses are routed in `data/osc.json`. Each route maps one argument from `in_lo..in_hi` to `out_lo..out_hi`, clamped:

```json
{
  "port": 9000,
  "routes": [
    { "address": "/ring/1/accel", "arg": 2, "setting": "jump", "in_lo": -1, "in_hi": 1, "out_lo": 0, "out_hi": 1 }
  ]
}
```

The file is read again within a second of saving it. Removing a route releases its setting. The port is read only at start.

Every 5 s, the console prints each address heard, how many per second and the last arguments, so a new sender's addresses can be read off and routed. Arguments can be floats, ints or strings (not doubles). Bundles are fine.

To try it without hardware:

```sh
python3 tools/osc_send.py /nonsense/jump 0.1
python3 tools/osc_send.py /nonsense/glottis breathy
python3 tools/osc_send.py --to 192.168.1.20:9000 /ring/1/accel 0.1 -0.4 0.9
```

## Buzz

An electrolarynx-like buzz for a bone conduction speaker held under the jaw or on the throat. Mouth words over it, without voicing, and your mouth shapes them out of the buzz. It's a glottal pulse train (Rosenberg's glottal flow, differentiated) on both outputs, silent until a level arrives:

| Address | Value |
|---|---|
| `/buzz/pitch` | Hz, 50 … 500 (160 until set) |
| `/buzz/level` | 0 silent … 1 |
| `/buzz/glide` | seconds pitch takes to follow (0.05 until set): raise it for data that arrives in chunks |

Routes in `data/osc.json` can drive `buzz_pitch`, `buzz_level` and `buzz_glide` from the rings or the cube. While the buzz sounds, the mic isn't listened to, so Nonsense doesn't answer it. Level 1 is 0.5 of full scale: start with the system volume low, since the speaker is against skin. Change the channels in `k_buzz_channels` (`src/user_project.hpp`).

```sh
python3 tools/osc_send.py /buzz/pitch 150
python3 tools/osc_send.py /buzz/level 0.4
python3 tools/osc_send.py /buzz/level 0
```

## Binaural answers

Answers play binaurally for headphones (AirPods included), placed around your head. Each one is convolved with the left and right ear responses of the KEMAR dummy head for its direction (710 measured directions, `data/hrtf`, resampled to 48 kHz).

| Address | Value |
|---|---|
| `/space/azimuth` | degrees: 0 ahead, 90 right, −90 left, 180 behind |
| `/space/elevation` | degrees: −40 below … 90 above |
| `/space/replay` | play the last answer again (at start: the karaoke take's babble answer) |

It follows a new direction over about 0.1 s and goes the shorter way round the head. Routes in `data/osc.json` can drive `space_azimuth` and `space_elevation` from the rings or the cube, for example the ring's tilt to azimuth. Straight ahead is as loud as plain playback, and the near ear at the side is up to 1.85× louder. Answers go round the head while `space_azimuth` has a value (from a route, as `ding-4-space` sets, or `/space/azimuth`). Otherwise each plays through a tap on its own Voiced lane, read where it lies: loop it, turn it round or give it a time map in Voiced, and a replay keeps that. Set `k_binaural_answers` in `src/user_project.hpp` to true to place every answer.

With AirPods: make them the default output before starting (MayaFlux takes the default output when it starts). Bluetooth adds roughly 0.2 s, fine for answers but too slow for the buzz. `mayaflux.json` keeps the laptop mic as input, so the AirPods stay in their good stereo mode. There's no head tracking on Linux.

```sh
python3 tools/osc_send.py /space/azimuth -90
python3 tools/osc_send.py /space/replay
```

KEMAR data: W. G. Gardner and K. D. Martin, "HRTF measurements of a KEMAR", *J. Acoust. Soc. Am.* 97(6), 1995; MIT Media Lab, https://sound.media.mit.edu/resources/KEMAR.html

## Tendencies

The hand's habits steer the answers, not its position. The hand is the pen on a tablet (the first one, when it's near) or `/hand/x` and `/hand/y` over OSC (0 … 1, y up), which routes can feed from a ring's tilt or the cube. Its place falls in a 4 × 4 grid that remembers, and over about 2 minutes forgets, where the hand stayed and how often it came back:

- **surprise**: entering a cell the hand hasn't been in lately. The next answer jumps anywhere in the shape library. It fades over 10 s.
- **settled**: staying in one cell. The mouth moves between neighbouring shapes and holds them longer.
- **spread**: wandering through many cells. Answers speed up towards their end.
- **drift**: holding the hand high or low pushes slowly. After about 30 s held high, the answers have moved round to the right of your head (binaural), and they take minutes to come back. Held right or left, the voice turns breathy or pressed the same slow way.

These nudge the character's settings. Anything sent outright (`/nonsense/jump`, `/space/azimuth`, …) still wins. Every 5 s the console draws the grid (darker where the hand stayed, the current cell in brackets) with the four values, and each answer prints how it was nudged.

## Painting glyphs

Each pen stroke on the tablet snaps to one of seven calligraphy strokes, the Eight Principles of Yong with the two left-falling strokes as one, and is sung as one syllable through VocalTractLab. The stroke's kind is the melody:

| Stroke | Melody |
|---|---|
| 丶 dot | short, a little fall |
| 一 horizontal | level |
| 丨 vertical | falls |
| ㇀ rising | rises |
| 亅 hook (a sharp turn at the end) | level, then up like a question |
| 丿 left-falling | falls |
| ㇏ right-falling | up, then down |

Where you paint is the vowel: the tablet is a vowel chart, front to back from left to right, close at the top (i, y, u), open at the bottom (a, O), and the vowel glides as the stroke crosses it. A longer stroke is a longer syllable (0.25 to 1.3 s), and pressure is loudness. Glyphs are sung around 210 Hz (`k_glyph_f0`). The console prints each glyph and the vowels it sang. Without a tablet, anything can paint over OSC: `/glyph/pen x y pressure` (0 … 1, y down), with pressure 0 lifting the pen. That's how a ring's tilt path could paint glyphs too.

## Painting with grains

While the pen touches (tablet or `/glyph/pen`), it sprays grains of your own voice: the last phrase you sang, at start the karaoke take. Each grain is placed round your head binaurally.

- **x** scrubs through the phrase and carries the grains from your left to your right.
- **height** lifts their pitch (up to 7 semitones either way) and moves them up or down.
- **pressure** makes them denser (8 to 30 a second) and louder.
- **tendencies**: a settled hand gives long grains, close to a freeze; surprise scatters where in the phrase they come from; spread scatters them wider round the head.

When you lift the pen, the stroke's glyph still sings its syllable. `/grains/level 0` turns the spray off and `/grains/level 1` turns it back on. While grains sound, the mic isn't listened to. Each new phrase you sing becomes the new material. This is a small stand-in written for this project, until MayaFlux's own Granular reaches a nightly.

## Painting with a ring

Routes in `data/osc.json` can feed an air pen: `pen_x`, `pen_y` (0 … 1, y down, like the tablet) and, if you have something for it, `pen_pressure`. It paints glyphs and grains the way the tablet's pen does. The file routes ring 1's tilt from `/ring/1/acc x y z` (±0.7 g) to the air pen and to `hand_x`/`hand_y` for the tendencies, and its touch from `/ring/1/touch 1|0` to `pen_pressure`. If the sender uses another address or scale, change those lines and save.

The ring's OSC comes from either sender, one at a time (a ring takes one connection):

- `ring_direct` (next to this folder): MayaFlux reads the ring over Bluetooth LE through mf_blelink and sends the OSC itself.
- `tools/ring_bridge.py`: the same in Python, with a CSV log of every reading.

A short touch, under 0.35 s, is a tap: it plays the last answer again and draws nothing. A shake, a reading more than 0.6 g away from gravity, raises the tendencies' surprise, so the next answer jumps more and grains scatter wider. A glyph is sung higher the higher it sits on the page, one octave from bottom to top around 210 Hz.

### ding

`tools/ding` is a small text menu. it starts and stops the programs (das-ding, the ring, the grain space and the rest in `data/ding/programs`) and switches between the modes. keys: 1-8 for a try, up/down and enter, a letter for a program, q to quit, which stops what ding started.

the tries, at the top, are for people trying it: eight lines in `data/ding/show`, each with the programs it needs, its mode and one line saying what to do. picking one stops what it doesn't need, starts what it does and switches the mode. with no ring around, y plays a recording of the ring instead (`tools/ring_replay.py`).

the modes are route files in `data/ding`, one line each in `data/ding/modes`. switching copies one over `data/osc.json`, which das-ding reads again within a second.

| mode | tilt | touch |
|---|---|---|
| `ding-1-paint` | moves the pen | pen down: grains while you move, a glyph when you let go |
| `ding-2-larynx` | the buzz's pitch, 110 to 330 Hz | voices the buzz |
| `ding-3-paint-larynx` | both of the above | both |
| `ding-4-space` | pen, and where the answers sound round the head | pen down |
| `ding-5-character` | how fast and how jumpy the next answer is | breathy |
| `ding-6-register` | the next answer's pitch (±12 semitones) and loudness | whisper |
| `ding-7-tract` | the mouth: x tongue front/back, y open/closed, z lips round | voices the tract |
| `ding-8-throat-to-lips` | x where the mouth narrows, throat to lips; y how narrow | voices the tract; a tap closes it shortly, like b d g |
| `ding-9-singtune` | bends the note a little | held: plays the note; a tap: the next note |

a new mode is a new `ding-N-name.json` and a line in `data/ding/modes`. a new program is a line in `data/ding/programs`.

### Tract

a live mouth, pink trombone style: a glottal pulse train through a tube of 44 short sections (16 cm, kelly-lochbaum), from the mf_follow module. it plays as long as `tract_level` is above 0, and it is live, unlike the vocaltractlab voice, which renders each answer first. the first tract setting opens a window, "mouth · das-ding", that draws the tube from throat to lips as it moves.

the tune (`/tune/...`, ding-9) plays a line on the buzz, G3 A3 B3 D4 B3 A3 G3 E3, to sing against with the speaker on the throat. it is `SingTune::k_line` in `src/user_project.hpp`.

| address | value |
|---|---|
| `/tract/tongue` | 0 back … 1 front |
| `/tract/open` | 0 closed … 1 open |
| `/tract/lips` | 0 spread … 1 round |
| `/tract/level` | 0 silent … 1 |
| `/tract/pitch` | hz, 180 to begin with |
| `/tract/place` | where a narrowing sits, 0 throat … 1 lips |
| `/tract/narrow` | 0 open … 1 closed; nearly closed hisses |
| `/tune/touch` | 1 down, 0 up: held plays the note, a tap moves on |
| `/tune/bend` | semitones, -1 … 1 |

the tube moves to a new shape over 30 ms and the pitch glides, so a ring's 11 readings a second don't click. an open vowel at level 0.8 peaks near 0.3, a rounded one about 4 times quieter, and the output never goes past 0.5. tested headless: /a/ came out at 600, 1350, 3000 hz and /i/ at 300, 1800, 3450 hz, where the model says 619, 1397, 3028 and 241, 1745, 3416; /u/ has its energy below 1 khz.

```sh
python3 tools/osc_send.py /tract/tongue 0.9
python3 tools/osc_send.py /tract/open 0.1
python3 tools/osc_send.py /tract/level 0.6
```

## Sources

- MayaFlux: https://github.com/MayaFlux/MayaFlux, projects made with Weave: https://github.com/MayaFlux/Weave
- VocalTractLab and its JD3 speaker: https://github.com/TUD-STKS/VocalTractLab-dev
- the random-target idea Nonsense plays live: https://github.com/hogobogobogo/NKOAPP
- SwiftF0, the pitch lane's network: https://github.com/lars76/swift-f0
- Praat, which the formant reading follows (Burg LPC): https://github.com/praat/praat.github.io
- LibRing, the ring's firmware and its Bluetooth data: https://github.com/mitmedialab/LibRing
- mf_blelink, Bluetooth LE devices in MayaFlux (used by `ring_direct`): https://github.com/kdlydia/mf_blelink
- bleak, Bluetooth LE in Python (used by `tools/ring_bridge.py`): https://github.com/hbldh/bleak
- mf_follow, the glottal source and the vocal tract (`src/Tract.hpp`): https://github.com/kdlydia/mf_follow
- Pink Trombone by Neil Thapen, which the tract follows: https://dood.al/pinktrombone/
- KEMAR head-related responses (binaural answers): see the citation under "Binaural answers"

## Needs

- `../vtl-kit/vtl-build/libVocalTractLabApi.so` and `../vtl-kit/VocalTractLab-dev` (VocalTractLab's backend built by hand). Set `-DVTL_ROOT=...` if the folder lives elsewhere.
- `data/vtl/`: the trainer's shape library (`params.npy`, `tf.npy` and `df.npy`, taken out of `vtl-kit/overtone/shape_library.npz`).
- `data/tensors/`: model weights fetched by `Weave new --fetch-assets` (SwiftF0 for the pitch lane).
- `community/mf_follow`: the mf_follow module, fetched with `Weave manage . mf_follow` (it is in the MayaFlux community registry) and listed in `community.cmake`.
- `mayaflux.json`: mic input, one channel, named by device. MayaFlux otherwise takes the source with the highest PipeWire priority, which on this laptop is the empty headset jack.

## Building

```sh
cmake --preset release
cmake --build --preset release --parallel
./build/vtl_voiced
```

## Files

- `src/OvertoneLadder.hpp`: the operation, its config and its record.
- `src/Nonsense.hpp`: the wandering-mouth operation.
- `src/Binaural.hpp`, `data/hrtf/`: the binaural panner. One engine renders both ears once per cycle (channel 0 is processed before channel 1 in every cycle), and one buffer per ear takes its ear; answers are handed over in preallocated slots.
- `src/Tendencies.hpp`: the grid and its four values, updated on the frame; answers and the binaural engine read them as atomics.
- `src/Glyphs.hpp`: strokes in, the seven glyphs, and their syllables (VTL, two cores of their own).
- `src/Grains.hpp`: the grain spray; the material goes to the audio thread through a MayaFlux SnapshotCell, and grains are convolved block by block in preallocated slots.
- `src/Buzz.hpp`: the buzz, the default processor of one output buffer per channel; it marks its buffer empty while silent, so MayaFlux's channel mix (which averages its sources) doesn't count it.
- `src/OscControl.hpp`, `data/osc.json`, `tools/osc_send.py`: OSC control of Nonsense. The handler runs on the network thread and only stores numbers; the worker reads them when it begins an answer.
- `src/user_project.hpp`: Voiced, the karaoke answers, and live answering (`listen`, `Answerer`). Results made on other threads are posted and added on the frame: adding them from another thread crashed in the 7 Dec nightly (`ShaderFoundry::release_command`). Phrases are cut by `PhraseCatcher`, a processor on the mic buffer, not by Earshot: in the 7 Dec nightly (and develop up to 9 Dec), Earshot's audio side and frame side touch `BufferPipeline::m_operation_data` with no lock, which crashed after about 15 minutes.
- `src/Sketch.hpp`: the sketch window, the pens' ink as points.
- `src/Tract.hpp`: the live tract. One engine renders a block per cycle and both output channels take it, as the binaural engine does.
- `src/Mouth.hpp`: the mouth window, read from the tube's diameters, which the audio thread leaves in atomics.
- `tools/ding`, `data/ding/`: the text menu, the tries, the modes and the programs it starts.
- `tools/ring_replay.py`: plays a ring recording (`recordings/ring-*.csv`) as OSC, for trying things without the ring.
- `tools/ring_bridge.py`: a LibRing ring to OSC and a CSV log, in Python.
- `src/ShapePicker.hpp`: the picker.
- `src/Formants.hpp`: held note, pitch and formants.
- `src/Vtl.hpp`, `src/vtl_voice.cpp`: VTL's own classes, one voice per core. The `.cpp` builds without MayaFlux's precompiled header, because VTL's headers open namespace std. Each voice makes its own tube, since `Synthesizer::add` keeps one in a static that voices running side by side would share.
- `src/Npy.hpp`, `src/Takes.hpp`: the library files and the trainer's `result.json`.
- `src/user_project.hpp`: opens Voiced with the operation registered, adds the takes and runs the operation on them.
