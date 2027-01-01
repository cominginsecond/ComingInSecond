# Coming in Second

[VCV Rack 2](https://vcvrack.com) modules by **Coming in Second**, also ported to the
[4ms MetaModule](https://4mscompany.com/metamodule). The plugin contains
[QSeq 4, 8 and 16](#qseq-4-8-and-16), [VibraLFo](#vibralfo), [BLOOTH](#blooth),
[GOBETWEEN](#gobetween), [Evan's Howl](#evans-howl), [Longhand](#longhand) and
[Shorthand](#shorthand). Longhand is for VCV Rack only.

## Download

**[Download the latest release](https://github.com/cominginsecond/ComingInSecond/releases/latest)**

| File | For |
|---|---|
| `ComingInSecond-<version>-win-x64.vcvplugin` | VCV Rack 2 on Windows (64-bit) |
| `ComingInSecond-v<version>.mmplugin` | 4ms MetaModule, firmware 2.4 or later |

Only Windows builds of the VCV plugin are available for now. On macOS or Linux, build it
from source (see [Building](#building)).

## QSeq 4, 8 and 16

<img src="docs/qseq8.png" alt="QSeq 8 panel in VCV Rack" width="300">

QSeq 8 is a sequencer of eight quantizers. Each step has its own scale, set with a
column of piano keys. A clock moves from step to step, and the incoming CV is quantized
to the scale of the active step.

QSeq 4 (12HP) and QSeq 16 (38HP) are the same module with 4 or 16 steps. QSeq 4 puts
its jacks in two rows to fit the narrower panel. Everything below applies to all three.

### Controls

| Control | What it does |
|---|---|
| **Piano keys** (4, 8 or 16 columns × 12) | Each column is one step's scale, with C at the bottom. Click a key to add or remove that note. Every column starts as C major. |
| **Step lights** | The lit LED above a column marks the active step. |
| **LENGTH** | Number of steps in the sequence, from 1 up to the module's step count (4, 8 or 16). Columns past the length are faded. |
| **LENGTH CV** (jack under the knob) | Sets the length while it is patched, and the LENGTH knob becomes its attenuator: 0–10 V is split evenly from 1 step up to the knob's setting. With the knob all the way up, the CV covers every length (on QSeq 8, each 1.25 V adds a step). With the knob at 4, the same 0–10 V covers 1 to 4 steps. |

A white dot on a key marks the note currently being output.

### Setting notes from the menu

Right-click the module (on the MetaModule, open **Options** at the bottom of its parameter
list) and use **Set notes** to set a whole column of keys at once:

- **Step 1, Step 2, …**: each one shows that step's notes. Inside it, pick a root note, then a
  chord (major, minor, diminished, augmented, sus2, sus4, 7, major 7, minor 7, minor 7 flat 5)
  or a scale (major, natural minor, harmonic minor, Dorian, Mixolydian, major and minor
  pentatonic, blues). The step's keys are replaced with exactly those notes.
  The same submenu has **Copy notes**, **Paste notes**, **Copy to all steps** and **Clear**.
- **All steps**: the same chords and scales, plus **Paste notes** and **Clear**, applied to
  every step at once.

Copied notes can be pasted into any QSeq, of any size. In VCV Rack, each menu action can be
undone with Ctrl+Z.

### Inputs and output

| Jack | What it does |
|---|---|
| **CLOCK** | Each trigger advances to the next step, wrapping after the last one. |
| **RESET** | The next clock goes back to step 1. |
| **SCALE** | Selects the step directly: 0–10 V is split evenly across steps 1 to LENGTH. While it is patched, CLOCK and RESET are ignored. When you unplug it, the clock carries on from the last selected step. |
| **CV IN** | The 1 V/oct voltage to quantize. Polyphonic. |
| **S&H** | Sample & hold. When patched, the output only updates on each rising edge, and then holds. When unpatched, the output follows the input continuously. |
| **OUT** | The quantized 1 V/oct CV. It snaps to the nearest enabled note in any octave. If a step has no notes enabled, the input passes through unquantized. |

## VibraLFo

<img src="docs/vibralfo.png" alt="VibraLFo panel in VCV Rack" width="210">

VibraLFo is an LFO that only runs while a gate is high, or all the time when GATE is unpatched. It waits, fades in, and fades out
again when the gate ends, which makes it good for delayed vibrato. Five faders blend its
waveforms, and it can sync to a clock.

### Controls

| Control | What it does |
|---|---|
| **DELAY** | Time from the start of the gate until the LFO starts, 0–2.5 s. A gate shorter than this never starts the LFO. |
| **RISE** | Time for the LFO to fade in from silence to full AMPLITUDE once it starts, 0–2.5 s. |
| **RELEASE** | Time for the LFO to fade out after the gate ends, 0–5 s. At 0 it stops immediately. |
| **SPEED** | LFO rate, 0.05–20 Hz, with 5 Hz at noon. When CLOCK is patched, the knob clicks between clock ratios instead: 1/8x, 1/4x, 1/2x, 1x, 2x, 4x or 8x. That is how many LFO cycles happen per clock pulse. The ratio shows briefly in a white box at the top of the panel as you turn it. |
| **AMP** | Peak level of the LFO, 0–2.5 V. The knob is tapered so small vibrato depths are easy to set: noon is 0.22 V. |
| **OFFSET** | Voltage the LFO moves around, −5 to +5 V. This is also the output while the LFO isn't running. |
| **Mix faders** | One each for triangle, sine, square, ramp up and ramp down, shown by the drawing above each fader. They set the blend proportions. The mix is scaled so its peak never exceeds AMP, however many faders are up. Starts as sine only. |

### Inputs and output

| Jack | What it does |
|---|---|
| **GATE** | The LFO runs while this is high. Each new gate starts over: delay, then rise. With nothing patched, the LFO runs all the time. |
| **CLOCK** | Syncs the LFO. The tempo is measured from the gap between pulses, and the LFO cycle restarts on the beat. When clocked, the LFO stays locked to the beat between gates, instead of starting a fresh cycle on each one. |
| **OUT** | OFFSET plus the LFO. The LED next to it follows the LFO. |

### CV inputs

Every knob and fader has a CV jack directly under it. The CV is added to the control's
setting, and the result is limited to the control's range.

| CV jack | Scaling |
|---|---|
| **DELAY**, **RISE** | +10 V adds the full 2.5 s. |
| **RELEASE** | +10 V adds the full 5 s. |
| **SPEED** | 1 V/oct. When clocked, each volt moves one ratio step (each step doubles). |
| **AMP** | +10 V adds a full turn of the knob. |
| **OFFSET** | Added volt for volt. |
| **Mix faders** | +10 V adds the full fader travel. The fader's light shows the resulting level. |

## BLOOTH

<img src="docs/blooth.png" alt="BLOOTH panel in VCV Rack" width="150">

BLOOTH is a waveshape animator. It turns each cycle of an incoming wave into two pulses.
The first is always the same height. The second can sit apart from the first, butt up
against it to make a staircase, or overlap it, and it can be positive or negative. Moving
the controls, especially with CV, animates the shape. At audio rates it's a source of new
timbres. At LFO rates the two pulses work as a pair of triggers per cycle, with CV moving
the second one in time.

The input should be a wave that rises and falls smoothly: a saw, triangle or sine at
±5 V. A square wave only jumps between two levels, so it won't make the second pulse.

### Where the pulses go

The pulses are placed by the input's voltage rather than by time. Pulse 1 is high while
the input is near the bottom of its range, from −5 V up to a level set by WIDTH. Pulse 2
is high while the input is inside a window of the same width, higher up by an amount set
by DIST. With a rising saw, pulse 1 comes at the start of each cycle and pulse 2 follows
it. A triangle or sine passes through the same levels on the way back down, so the pulses
repeat in mirror image, for four per cycle.

### Controls

| Control | What it does |
|---|---|
| **WIDTH** | The width of both pulses. At 0 there is no output. At full, each pulse covers about half of a ±5 V input's range. |
| **DIST** | How far pulse 2 is from pulse 1. At 0, pulse 2 lands on top of pulse 1. With DIST at the same setting as WIDTH, the pulses touch, making a staircase. Above that they separate. |
| **AMP** | The height and polarity of pulse 2: about −4.4 V fully counterclockwise, nothing at noon, about +4.4 V fully clockwise. Pulse 1 is always about +5.25 V. Where the pulses overlap, the output can't rise above pulse 1's level, so only a negative pulse 2 shows there. |
| **Small knobs** (under each big knob) | How much of the CV jack below is added to that control. |
| **Lights 1 and 2** | Light while each pulse is high (on the first channel). |

### Inputs and output

| Jack | What it does |
|---|---|
| **IN** | The wave to reshape. Polyphonic. With nothing patched it reads 0 V, so the output holds steady, usually at 0 V. |
| **WIDTH**, **DIST**, **AMP** CV (bottom of each column) | Added to the control's knob, scaled by the small knob above. Polyphonic. |
| **OUT** | The double pulse. It has as many channels as the input with the most channels. |

### CV scaling

With the small knob turned all the way up:

| CV jack | Scaling |
|---|---|
| **WIDTH**, **DIST** | +5 V adds a full turn of the knob. Negative CV can push WIDTH down to no output. |
| **AMP** | About +6 V adds a full turn of the knob. A larger CV can't take pulse 2 past its maximum height. |

## GOBETWEEN

<img src="docs/gobetween.png" alt="GOBETWEEN panel in VCV Rack" width="60">

GOBETWEEN is a 4HP gain stage. Its one knob turns a signal down by as much as 24 dB or up
by as much as 24 dB. At noon the signal passes through unchanged. Use it to bring a quiet
signal up to a useful level, or to tame a hot one before it goes somewhere else.

### Controls

| Control | What it does |
|---|---|
| **GAIN** | −24 dB to +24 dB, with unity (0 dB) at noon, marked **0** on the panel. Fully counterclockwise (**−**) cuts the signal to about 1/16 of its level. Fully clockwise (**+**) boosts it about 16 times. The knob is even in dB, so halfway between noon and either end is 12 dB: about 1/4 or 4 times. |

As you turn the knob, the gain in dB shows in a white box over the title for a moment.
This works on the MetaModule too. To set an exact value in VCV Rack, right-click the knob
and type it in.

### Inputs and output

| Jack | What it does |
|---|---|
| **IN** | The signal. Audio or CV, polyphonic. |
| **OUT** | The signal with the gain applied. It has as many channels as IN. |

The output isn't limited. A ±5 V signal boosted by 24 dB swings about ±80 V, far past
the usual ±12 V, so keep the boost for quiet signals. When the module is bypassed, IN
passes straight to OUT.

## Evan's Howl

<img src="docs/evanshowl.png" alt="Evan's Howl panel in VCV Rack" width="300">

Evan's Howl is a 20HP tribute to Mutable Instruments Edges: four little chiptune
oscillators with a mixer. It follows Edges as closely as we could manage, but it isn't
promised to be an exact replica.

Channels 1 to 3 are pulse waves. Channel 4 is a triangle, a sine or one of three noises.

### Each channel

Each of the four rows works the same way.

| Control | What it does |
|---|---|
| **GATE** | Turns the channel on while the gate is high and off when it's low, with no fade. Unpatched, the channel plays all the time. If you've recorded a sequence (see below), each gate steps it forward instead. |
| **V/OCT** | Pitch, 1 V per octave. |
| **MOD** | Bends the pitch. On channels 1 to 3 in PWM mode, it changes the pulse width instead: 0 V is a square wave, and the pulse gets thinner as the voltage heads towards +5 V or −5 V. |
| **FREQ** | Tunes the channel, three octaves either side of middle C. |
| **OUT** | The channel on its own. Patching it takes the channel out of the mix. |
| **LEVEL** | How loud the channel is in the mix. |

GATE and V/OCT carry down the panel: a jack you leave empty gets whatever is patched into
the one above it. One gate and one pitch in row 1 can play all four channels.

### XMOD switches

| Switch | What it does |
|---|---|
| **SYNC 1>2** | Channel 1 syncs channel 2. |
| **RING 1>2** | Channel 1 ring-modulates channel 2. |
| **RING 1>3** | Channel 1 ring-modulates channel 3. |

### Waveform select

Press a channel's button to step through its waveforms. The display below the button shows
which one it's on.

- **Channels 1 to 3:** pulses of 50%, 66%, 75%, 87% and 95%, then PWM, where MOD sets
  the width.
- **Channel 4:** triangle, NES-style triangle, pitched noise, long NES noise, short NES
  noise, then a sine an octave up. The noises get brighter as you raise the pitch.

### Settings and sequences

Each channel has its own settings and its own sequence. Holding a channel's button picks
that channel. Its own FREQ knob sets the notes, and its own GATE steps the sequence along
(or the nearest patched GATE above it).

Hold a channel's button for a second to open its settings. The four LEDs then show:

- **Button 1:** quantize the channel to semitones, on or off.
- **Button 2:** play the recorded sequence, on or off.
- **Button 3:** record a new sequence.

Hold any button for a second to leave.

To record, set a note with FREQ (or V/OCT), then press the button after the one that's lit
to store it and move on. Press the lit button instead to store that note and finish. A
sequence can be up to 8 notes long. It plays back relative to the first note, so you can
still transpose it with FREQ and V/OCT, and each gate moves it on a step.

You can also turn quantize and the sequence on or off, or clear a sequence, by
right-clicking the module and opening that channel's submenu.

### Mix

**MIX** adds up every channel whose own OUT isn't patched, each at its LEVEL.

### On the MetaModule

The MetaModule has two versions of Evan's Howl. Pick the one that suits your setup.

- **Evan's Howl** is for MetaModules with the button expander. It works just like the VCV
  Rack version, with the four waveform buttons, settings and sequences.
- **Evan's Howl Knobs** is for MetaModules without the button expander. Each channel's
  waveform is set with a knob in place of its button, so there are no settings or
  sequences. To quantize a channel to semitones, open the module's menu.

In both versions, the XMOD switches are knobs. Turn one past halfway to switch it on.

## Longhand

<img src="docs/longhand.png" alt="Longhand panel in VCV Rack" width="850">

Longhand is a four-lane LFO that you draw by hand. Sketch a shape across its wide screen
with the mouse, or record one by turning a knob. Each lane has its own output, speed,
length and direction. Longhand is for VCV Rack only.

### Drawing

Drag on a lane to draw. Click without dragging to play from that spot, which is handy for
hearing part of what you just drew. **CLEAR** on each lane wipes it back to 0 V.

Drawing, clearing, recording, standard shapes and trigger changes can be undone with Ctrl+Z.

### Each lane

The number buttons on the left pick the lane you're working on. You can also just start
drawing on it.

| Control | What it does |
|---|---|
| **SPEED** | How fast the lane plays, from 1/16 speed to 16 times. When SYNC is on, the knob clicks through halves and doubles, and each change starts on the next beat. The lane carries on from where it is. |
| **SYNC** | Keeps the lane in time with the clock, or lets it run freely. See [With SYNC off](#with-sync-off). |
| **DIR** | Forward, backward, or back and forth. Playback turns around right where it is. |
| **LENGTH** | How long the lane is before it repeats, from 1 beat to 64 bars. The knob clicks from one length to the next: whole beats up to 4 bars, then whole bars. With SYNC off, it's a time instead, up to 5 minutes. Playback stays where it is when you change it, unless that spot is past the new end. |
| **BI/UNI** | Unipolar only goes up from 0 V, at the bottom of the lane. Bipolar swings above and below 0 V, with 0 V in the middle. Lanes start out unipolar. If you switch a bipolar lane to unipolar, anything below 0 V is cut off, and it comes back if you switch again. |
| **RANGE** | How many volts the lane covers: 1, 2, 5 or 10 V. Click to step through them. A small range gives you more room to draw small movements. It doesn't change the voltages you've drawn, but anything outside the range is cut off flat. Widen it again and it comes back. |
| **DEPTH** | The size of the whole shape, from full down to nothing. When it's turned down, the screen shows the smaller shape with your drawing faintly behind it. |
| **AMP CV** | Changes the size of the shape from where DEPTH sets it. 0 V leaves it alone, −10 V flattens it to nothing, and +10 V stretches it until its peak fills the range. The screen shows the changed shape as it moves, with your drawing faintly behind it. |
| **RESET** | Sends the lane back to its start. |
| **OUT** | The lane's voltage. |

### With SYNC off

With SYNC off there are no beats or measures, only time. The grid goes away, and LENGTH reads in
minutes, seconds and milliseconds.

- **Turn LENGTH all the way down and record**, and the lane gets as long as your recording, up to 5
  minutes. LENGTH moves there when you stop.
- **Turn LENGTH all the way down again** to make it longer. It keeps playing what you have, and if
  you're still recording at the end, it carries on past it.
- **Turn LENGTH up** to set the length yourself. Recording then goes once around it. A shorter LENGTH
  only hides the rest, so you can turn it back up.

Recording starts as soon as you press REC, with no count-in or snapping. You can't draw on a lane
while its LENGTH is all the way down. Snapping for markers is off on these lanes too.

Turning SYNC off keeps your shape, and it goes on playing at the same speed. Turning SYNC back on
clears it, so you get a warning first: press SYNC a second time within 5 seconds to go ahead, or
leave it to keep the lane. Ctrl+Z brings a cleared lane back.

### Trigger inputs

You can add your own trigger inputs, each one tied to an exact spot in a lane. When a
trigger arrives, the lane jumps to that spot and carries on playing from there.

Pick a lane, then right-click the bar above the screen where you want the jump to go:

- **Add trigger input here** makes a new jack, with a marker at that spot.
- **Add child marker to trigger A** gives a jack you already have another spot to jump to.
  Each trigger goes to the next marker in the order you added them, then back around to
  the first.

Each jack has a letter, and its markers are numbered in the order they play: A1, A2, A3.
Drag a marker's triangle to move it, or right-click it to remove it. For the finest
placement, zoom in first. You can have up to 16 trigger inputs with up to 16 markers each.
Resetting a lane also starts its markers over from the first one. Triggers do nothing while
Longhand is paused or stopped.

**Snap markers and triggers to**, in the same menu, lines markers up with 1/16, 1/8, 1/4, 1/2 or
whole notes as you add or drag them. Markers you've already placed stay where they are.

**Clear triggers and markers**, in the same menu, removes them from one lane or from every
lane. Your drawings stay as they are.

### Recording with the knob

Pick a lane, press **REC** and turn the **RECORD KNOB**. The lane takes on every move you
make, replacing what was there. While you record, the new part is drawn in dots, so you can
tell it from the old shape.

Recording starts from wherever the lane is playing. **RECORD MODE** sets how long it goes on:
to begin with, once around the lane's LENGTH. To record a lane from the beginning, press **STOP** until it goes back to the start, then press **REC**.

| Control | What it does |
|---|---|
| **PLAY** (Space) | Plays or pauses all four lanes. Pausing holds each lane's voltage. |
| **STOP** (S) | Stops, and sends every lane to 0 V. Press it again to go back to the start. |
| **REC** (R) | Starts recording the selected lane. Press it again to finish. |
| **COUNT-IN** | Counts off one bar on the screen before recording starts, or two if you set **Count-in length** in the right-click menu. The lane waits where it is, then carries on from there. It's off to begin with. |
| **RECORD MODE: ONCE** | Records once around the lane, then plays straight on. |
| **RECORD MODE: LOOP** | Keeps recording over itself, round and round the lane, until you press REC again. The lane's length stays the same. |
| **RECORD MODE: OPEN** | Records until you press REC again. When you record past the end of the lane, the lane gets longer to fit, up to 64 bars, or 5 minutes with SYNC off. If you stop before the end, its length stays the same. A lane playing backward doesn't get longer: it keeps going round until you press REC. |

The keys in brackets work while the mouse is over Longhand, including while you're turning the
RECORD KNOB.

### Clock

| Jack or knob | What it does |
|---|---|
| **CLOCK** | Sets the tempo from an external clock. It expects one pulse per beat, and other rates are in the right-click menu. |
| **RESET** | Sends all four lanes back to the start. |
| **BPM** | The tempo when CLOCK isn't patched. The knob moves in whole BPM. Lanes with SYNC off ignore it, and it fades out when all four are off. |
| **CLICK** | A metronome click for the count-in. Patch it to your mixer to hear it. |

### Getting around the screen

| Control | What it does |
|---|---|
| **VIEW** | Shows all four lanes, or only the selected one across the whole screen. |
| **ZOOM TIME** | Zooms in around the playback position. The mouse wheel zooms in around the mouse instead. |
| **ZOOM VOLTS** | Zooms in on the voltage, for small, careful drawing. Alt+wheel does the same. |
| **SCROLL** | Moves through the lane when you're zoomed in. While a lane plays, the view follows its playback position, so pause first to look somewhere else. You can also drag the bar under the screen, use Shift+wheel, or Shift+drag. |

### Right-click menu

Each lane has a submenu for copying its shape to another lane, clearing it, or saving it
to a file and loading it back.

**Standard shapes**, in the same submenu, gives you a starting point to draw or record over.
Pick a sine, triangle, square, up ramp or down ramp, then how long each cycle lasts, from a
1/16 note to 16 measures, or from 0.1 seconds to 5 minutes with SYNC off. The shape replaces what's in the lane, fills its RANGE, and repeats
to fill its LENGTH. If the cycles don't fit evenly, the lane gets longer. SPEED goes back to
x1 so the timing is right.

**Snap start of recording to** makes recording wait for the next 1/16, 1/8, 1/4, 1/2 or whole
note, so it starts in time. With COUNT-IN on, the full count starts there instead.

## Shorthand

<img src="docs/shorthand.png" alt="Shorthand panel in VCV Rack" width="430">

Shorthand records the movement of a knob and plays it back as an LFO. Turn the big
**RECORD** knob while it's recording, and it repeats every move you made, freely or in time
with a clock. It's a smaller, one-lane relative of [Longhand](#longhand), and it also runs
on the MetaModule.

### Recording

Turn the transport knob to **REC**, then turn **RECORD**. Shorthand records once around its
LENGTH, replacing what was there, then goes straight on to playing it back. New recording
shows in red on the screen.

Recording starts from wherever Shorthand is playing. To record from the beginning, turn the
knob to **STOP** first, then up to REC.

The knob stays at REC when the recording is done. To record again, turn it away and back.
Turning it away while you're recording ends the recording early, and keeps what you've done
so far.

To start over, click **CLEAR** on the screen, or pick **Clear** in the right-click menu, which also
works on the MetaModule. With SYNC off, it turns LENGTH all the way down too, ready for a new recording.

| Control | What it does |
|---|---|
| **RECORD** | The knob whose movements are recorded. All the way down is the lowest voltage, all the way up is the highest. |
| **STOP** | Stops, goes back to the start, and sends the output to 0 V. |
| **PAUSE** | Stops where it is, and holds that voltage. |
| **PLAY** | Plays the recording, round and round. |
| **REC** | Starts recording. |
| **COUNT-IN** | Counts off one bar on the screen before recording starts, or two if you set **Count-in length** in the right-click menu. The LFO waits where it is, then carries on from there. It's off to begin with. |
| **LOOP REC** | Keeps recording over itself, round and round, until you stop it. |

### Playing it back

| Control | What it does |
|---|---|
| **SPEED** | How fast it plays, from 1/16 speed to 16 times. When SYNC is on, the knob clicks through halves and doubles, and each change starts on the next beat. |
| **SYNC** | Keeps it in time with the clock, or lets it run freely. See [With SYNC off](#with-sync-off-1). |
| **DIR** | Forward, backward, or back and forth. |
| **LENGTH** | How long it is before it repeats, from 1 beat to 64 bars. The knob clicks from one length to the next: whole beats up to 4 bars, then whole bars. With SYNC off, it's a time instead, up to 5 minutes. |
| **POLARITY** | **UNI** only goes up from 0 V. **BI** swings above and below 0 V. It starts out on UNI. |
| **RANGE** | How many volts it covers: 1, 2, 5 or 10 V. A smaller range cuts off anything you recorded outside it. Widen it again and it comes back. |
| **DEPTH** | The size of the whole shape, from full down to nothing. |
| **BPM** | The tempo when CLOCK isn't patched. The knob moves in whole BPM. With SYNC off, it does nothing. |

### With SYNC off

With SYNC off there are no beats or measures, only time. The grid goes away, and LENGTH reads in
minutes, seconds and milliseconds.

- **Turn LENGTH all the way down and record**, and it gets as long as your recording, up to 5
  minutes. LENGTH moves there when you stop.
- **Turn LENGTH all the way down again** to make it longer. It keeps playing what you have, and if
  you're still recording at the end, it carries on past it.
- **Turn LENGTH up** to set the length yourself. Recording then goes once around it. A shorter LENGTH
  only hides the rest, so you can turn it back up.

Recording starts right away, with no count-in or snapping.

Turning SYNC off keeps your shape, and it goes on playing at the same speed. Turning SYNC back on
clears it, so you get a warning first: you have 5 seconds to switch it back. **Undo SYNC change**
in the right-click menu brings a cleared recording back.

### Inputs and outputs

| Jack | What it does |
|---|---|
| **AMP CV** | Changes the size of the shape from where DEPTH sets it. 0 V leaves it alone, −10 V flattens it to nothing, and +10 V stretches it until its peak fills the range. |
| **RESET** | Sends it back to the start. |
| **REC** | A trigger starts recording. Another one ends it. |
| **CLOCK** | Sets the tempo from an external clock. It expects one pulse per beat, and other rates are in the right-click menu. |
| **OUT** | The recorded voltage. |
| **CLICK** | A metronome click for the count-in. Patch it to your mixer to hear it. |

### Right-click menu

**Snap start of recording to** makes recording wait for the next 1/16, 1/8, 1/4, 1/2 or whole
note, so it starts in time. With COUNT-IN on, the full count starts there instead.

**Standard shapes** gives you a starting point to play as it is, or record over. Pick a sine,
triangle, saw or square, then how long each cycle lasts, from a 1/16 note to 16 measures, or
from 0.1 seconds to 5 minutes with SYNC off. The shape replaces what's there, fills the RANGE,
and repeats to fill the LENGTH. If the cycles don't fit evenly, LENGTH gets longer. SPEED goes back to x1 so the timing is right.

**Clear** wipes the recording, and the menu can also undo the last thing you did to it, or bring it back.

### In VCV Rack

These keys work while the mouse is over Shorthand, including while you're turning RECORD.
The transport knob turns to match.

| Key | What it does |
|---|---|
| **Space** | Play or pause. |
| **S** | Stop and go back to the start. |
| **R** | Start recording. Press it again to finish. |

You can zoom in on the screen, in the same way as on Longhand:

| Mouse | What it does |
|---|---|
| **Wheel** | Zooms in on time, around the mouse. |
| **Alt+wheel** | Zooms in on the voltage. |
| **Shift+wheel** or **Shift+drag** | Moves the view when you're zoomed in. |

While it plays, the view follows the playback position, so pause first to look somewhere else. The
thin bar above the shape shows which part you're looking at.

Ctrl+Z undoes a recording, a standard shape or a clear too.

### On the MetaModule

PLAY, RECORD, PAUSE and STOP show in large text across Shorthand's screen for a moment
whenever they change. Every knob and switch can be mapped to one of the MetaModule's knobs,
so you can record and change settings by hand.

## Installing

**VCV Rack:** copy the `.vcvplugin` file into your Rack plugins folder, then restart Rack.
On Windows, that folder is `%LOCALAPPDATA%\Rack2\plugins-win-x64`.

**MetaModule:** put the `.mmplugin` file in a folder named `metamodule-plugins` at the
root of an SD card or USB drive. Then load **Coming in Second** from the plugins menu.
This needs firmware 2.4 or later.

## Building

### VCV Rack

You need the [Rack SDK](https://vcvrack.com/manual/PluginDevelopmentTutorial) and a
toolchain. On Windows, the toolchain is MSYS2 with the MINGW64 packages listed in the
Rack manual. Then run:

```bash
make RACK_DIR=/path/to/Rack-SDK
make install
```

`RACK_DIR` defaults to `C:/Rack-SDK`. The path must not contain spaces.

On Windows, the Makefile passes `-B` to make gcc use the assembler and linker in
`C:/msys64/mingw64/bin`. This works around stray `zlib1.dll` files in `C:\Windows\System32`
that break the toolchain's own copies. Set `MINGW_BIN` to change the folder.

### MetaModule

You need:

- the [metamodule-plugin-sdk](https://github.com/4ms/metamodule-plugin-sdk), tag `api-v2.4.0`;
- [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads) 12.3 `arm-none-eabi`, on your `PATH`;
- CMake and Ninja;
- `rsvg-convert`, to regenerate the graphics.

```bash
cd metamodule
./make-assets.sh        # only needed after changing the key, knob, fader or switch SVGs
cmake --fresh -B build -G Ninja -DMETAMODULE_SDK_DIR=/path/to/metamodule-plugin-sdk
cmake --build build
```

The plugin is written to `metamodule/metamodule-plugins/ComingInSecond-v<version>.mmplugin`,
using the version from `plugin.json`. That is the file name 4ms requires for releases.

The faceplate PNGs (`metamodule/assets/<slug>.png`) are rendered by VCV Rack, with the
panel labels and icons baked in. On the MetaModule, every widget that draws itself shows up
as a "display" in the module's element list, so the modules skip their static labels and
icons there (`PanelArt` in `src/house_style.hpp`). After changing a panel's SVG, labels
or layout, run this from the repo root (Windows, needs VCV Rack installed):

```bash
make dist
metamodule/bake-panels.sh
```

The MetaModule build compiles the same source as the VCV build. MetaModule-specific
code is behind `#ifdef METAMODULE`. On MetaModule, the piano keys are image-based
switches, because the MetaModule draws param widgets itself. The LENGTH knob there is a
plain black image (`res/knobs/dark-knob.svg`), drawn to stay clear on the small screen.

### Adding a module

All Coming in Second modules live in this one plugin. To add one:

1. Write `src/<Module>.cpp`. Include `house_style.hpp` there for the shared colors,
   labels, font, LEDs, knobs and screws.
2. Draw the panel as `res/<Module>.svg`.
3. Declare the model in `src/plugin.hpp`, and register it in `src/plugin.cpp`.
4. Add the module to `modules` in `plugin.json`, and to `MetaModuleIncludedModules`
   in `metamodule/plugin-mm.json`.
5. Add the `.cpp` to `target_sources` in `metamodule/CMakeLists.txt`.
6. Add labels and icons with `addPanelArt()`, and call `stripForPanelBaking(this)` at the end
   of the widget's constructor. Then run `make dist` and `metamodule/bake-panels.sh` to
   render the MetaModule faceplate.

## License

[GPL-3.0-or-later](LICENSE)
