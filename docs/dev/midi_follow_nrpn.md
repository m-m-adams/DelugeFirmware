# MIDI Follow over NRPN

MIDI Follow takes CCs through a file, `MIDIFollow.XML`, which maps them to parameters. There are 128 CCs on a channel, and
notes, the mod wheel and mute and solo take some. The Deluge has about 90 parameters, over 800 patch cables a sound
could have, and as many menu settings again. NRPNs have 16,384 numbers and stay on a channel, which a follow channel
needs, so everything else is reached by them. Sysex would have been the other way, but it has no channel.

There's nothing to set up on the Deluge. Any follow channel, A to C or a track's, takes NRPNs, and they go to the
clip a CC on that channel would go to. A kit's go to the selected row, or to the whole kit with AFFECT ENTIRE on.

## The messages

    CC 99  page
    CC 98  item
    CC 6   value, coarse
    CC 38  value, fine

A controller with only CC 6 works too. The Deluge acts on CC 6 alone until a number gets its first CC 38. From then it
waits for the pair, so that a sweep doesn't step back and forth.

`MIDIFollow.XML`'s default mappings leave these four CCs alone. If yours maps one of them, or one is learned to a knob,
it does that too.

| Page | What it is | Item |
| --- | --- | --- |
| 0 | A parameter | The parameter |
| 1 to 15 | A patch cable from a source | The parameter it goes to |
| 16 to 30 | The depth of a patch cable, from a source | The number of the cable |
| 31 | A patch cable's polarity: 0 bipolar, anything else unipolar | The number of the cable |
| 32 | A menu setting: types, switches and so on | The setting |

So the number itself is the pair. Envelope 2 to the lowpass filter's cutoff is page 5, item 23, in every song and every
preset.

### Values

A parameter's and a cable's value is all 14 bits. A pan, a pitch and a cable's strength are 0 at 8192.

A setting's is one of these:

- A list takes the number of the option in CC 6. A list of two takes anything but 0 as the second, so a button that
  sends 127 works.
- A number, marked "spread", is spread over the 14 bits as a knob would be.
- A transpose or a modulator's transpose is semitones in CC 6, with 64 for none, and cents above that in CC 38. Where
  the menu shows a modulator's ratio instead, CC 6 is the whole part and CC 38 the hundredths.

An option or a number that isn't there is ignored, as is a setting whose menu isn't there right now. Sample settings
need a loaded sample, for instance.

## Parameters

The names are `MIDIFollow.XML`'s. "Cable" says a patch cable can go to it, and "Kit, audio" that a kit with AFFECT
ENTIRE and an audio clip have it.

| Item | Cable | Kit, audio | Name |
| --- | --- | --- | --- |
| 0 | yes | yes | volumePostFX |
| 1 | yes |  | oscAVolume |
| 2 | yes |  | oscBVolume |
| 3 | yes |  | noiseVolume |
| 4 | yes |  | modulator1Volume |
| 5 | yes |  | modulator2Volume |
| 6 | yes |  | waveFold |
| 7 | yes |  | modulator1Feedback |
| 8 | yes |  | modulator2Feedback |
| 9 | yes |  | carrier1Feedback |
| 10 | yes |  | carrier2Feedback |
| 11 | yes | yes | pan |
| 12 | yes | yes | pitch |
| 13 | yes |  | oscAPitch |
| 14 | yes |  | oscBPitch |
| 15 | yes |  | modulator1Pitch |
| 16 | yes |  | modulator2Pitch |
| 17 | yes |  | oscAPhaseWidth |
| 18 | yes |  | oscBPhaseWidth |
| 19 | yes |  | oscAWavetablePosition |
| 20 | yes |  | oscBWavetablePosition |
| 21 | yes |  | modulator1PulseWidth |
| 22 | yes |  | modulator2PulseWidth |
| 23 | yes | yes | lpfFrequency |
| 24 | yes | yes | lpfResonance |
| 25 | yes | yes | lpfMorph |
| 26 | yes | yes | hpfFrequency |
| 27 | yes | yes | hpfResonance |
| 28 | yes | yes | hpfMorph |
| 29 | yes |  | env1Attack |
| 30 | yes |  | env1Decay |
| 31 | yes |  | env1Sustain |
| 32 | yes |  | env1Release |
| 33 | yes |  | env2Attack |
| 34 | yes |  | env2Decay |
| 35 | yes |  | env2Sustain |
| 36 | yes |  | env2Release |
| 37 | yes |  | env3Attack |
| 38 | yes |  | env3Decay |
| 39 | yes |  | env3Sustain |
| 40 | yes |  | env3Release |
| 41 | yes |  | env4Attack |
| 42 | yes |  | env4Decay |
| 43 | yes |  | env4Sustain |
| 44 | yes |  | env4Release |
| 45 | yes |  | lfo1Rate |
| 46 | yes |  | lfo2Rate |
| 47 | yes |  | lfo3Rate |
| 48 | yes |  | lfo4Rate |
| 49 | yes | yes | arpRate |
| 50 | yes | yes | modFXRate |
| 51 | yes | yes | modFXDepth |
| 52 | yes | yes | delayRate |
| 53 | yes | yes | delayFeedback |
| 54 | yes | yes | reverbAmount |
| 64 |  | yes | stutterRate |
| 65 |  | yes | bass |
| 66 |  | yes | treble |
| 67 |  | yes | bassFreq |
| 68 |  | yes | trebleFreq |
| 69 |  | yes | sampleRateReduction |
| 70 |  | yes | bitcrushAmount |
| 71 |  | yes | modFXOffset |
| 72 |  | yes | modFXFeedback |
| 73 |  | yes | compressorShape |
| 74 |  | yes | compressorThreshold |
| 75 |  | yes | saturation |
| 76 |  | yes | arpGate |
| 77 |  | yes | rhythm |
| 78 |  | yes | sequenceLength |
| 79 |  | yes | chordPolyphony |
| 80 |  | yes | ratchetAmount |
| 81 |  | yes | noteProbability |
| 82 |  | yes | reverseProbability |
| 83 |  | yes | bassProbability |
| 84 |  | yes | swapProbability |
| 85 |  | yes | glideProbability |
| 86 |  | yes | chordProbability |
| 87 |  | yes | ratchetProbability |
| 88 |  | yes | spreadGate |
| 89 |  | yes | spreadOctave |
| 90 |  | yes | spreadVelocity |
| 91 |  |  | portamento |
| 92 |  | yes | sidechainCompressorVolume |

Item 0 is the volume knob. A cable to volume actually goes to one of two other parameters, depending on its source, and
item 0 on the cable pages finds the right one.

## Sources

"Depth page" is the page for a cable from the source to another cable's depth. LFO 1 and 3 are the ones a clip shares,
and LFO 2 and 4 are per voice.

| Page | Depth page | Source |
| --- | --- | --- |
| 1 | 16 | lfo1 |
| 2 | 17 | lfo3 |
| 3 | 18 | compressor |
| 4 | 19 | envelope1 |
| 5 | 20 | envelope2 |
| 6 | 21 | envelope3 |
| 7 | 22 | envelope4 |
| 8 | 23 | lfo2 |
| 9 | 24 | lfo4 |
| 10 | 25 | x |
| 11 | 26 | y |
| 12 | 27 | aftertouch |
| 13 | 28 | velocity |
| 14 | 29 | note |
| 15 | 30 | random |

## Settings

| Item | Setting | Values |
| --- | --- | --- |
| 0 | Synth mode | 0 Subtractive, 1 Fm, 2 Ringmod, 3 Complex |
| 1 | Oscillator 1 type | 0 Sine, 1 Triangle, 2 Square, 3 Analog square, 4 Saw, 5 Analog saw, 6 Supersaw, 7 Wavetable, 8 Sample, 9 Dx7, 10 Input |
| 2 | Oscillator 2 type | 0 Sine, 1 Triangle, 2 Square, 3 Analog square, 4 Saw, 5 Analog saw, 6 Supersaw, 7 Wavetable, 8 Sample, 10 Input |
| 3 | Warper 1 type (complex), resonator 1 type (physical) | 0 Off, 1 Fm, 2 Sync, 3 Ringmod, 4 Phase dist |
| 4 | Warper 2 type, resonator 2 type | 0 Off, 1 Fm, 2 Sync, 3 Ringmod, 4 Phase dist |
| 5 | Modulator 2's destination (FM), or how the physical engine's pairs are connected | 0 Carriers, 1 Modulator 1 |
| 6 | Oscillator sync | 0 off, 1 on |
| 8 | Oscillator 1 transpose, or an audio clip's | -9600 to 9600 hundredths |
| 9 | Oscillator 2 transpose | -9600 to 9600 hundredths |
| 10 | Modulator 1 transpose | -9600 to 9600 hundredths |
| 11 | Modulator 2 transpose | -9600 to 9600 hundredths |
| 12 | Modulator 1 detune | -50 to 50 spread |
| 13 | Modulator 2 detune | -50 to 50 spread |
| 14 | Oscillator 1 retrigger phase (-1 is off) | -1 to 360 spread |
| 15 | Oscillator 2 retrigger phase | -1 to 360 spread |
| 16 | Modulator 1 retrigger phase | -1 to 360 spread |
| 17 | Modulator 2 retrigger phase | -1 to 360 spread |
| 20 | Sample 1 repeat mode | 0 Cut, 1 Once, 2 Loop, 3 Stretch, 4 Pingpong |
| 21 | Sample 1 reverse, or an audio clip's | 0 off, 1 on |
| 22 | Sample 1 speed | -48 to 48 spread |
| 23 | Sample 1 pitch and speed, or an audio clip's | 0 Linked, 1 Independent |
| 24 | Sample 1 interpolation, or an audio clip's | 0 Linear, 1 Sinc |
| 25 | Sample 1 loop crossfade | 0 to 100 spread |
| 26 | Sample 1 variants mode | 0 Cycle, 1 Random, 2 No Repeat, 3 Velocity |
| 28 | Sample 2 repeat mode | 0 Cut, 1 Once, 2 Loop, 3 Stretch, 4 Pingpong |
| 29 | Sample 2 reverse | 0 off, 1 on |
| 30 | Sample 2 speed | -48 to 48 spread |
| 31 | Sample 2 pitch and speed | 0 Linked, 1 Independent |
| 32 | Sample 2 interpolation | 0 Linear, 1 Sinc |
| 33 | Sample 2 loop crossfade | 0 to 100 spread |
| 34 | Sample 2 variants mode | 0 Cycle, 1 Random, 2 No Repeat, 3 Velocity |
| 36 | Unison voices | 1 to 8 spread |
| 37 | Unison detune | 0 to 50 spread |
| 38 | Unison stereo spread | 0 to 50 spread |
| 39 | Polyphony (a kit row also has 4 Choke) | 0 Auto, 1 Polyphonic, 2 Monophonic, 3 Legato |
| 40 | Max voices | 0 to 16 spread |
| 41 | Choke group (kit row) | 1 to 8 spread |
| 42 | Voice priority | 0 Low, 1 Medium, 2 High |
| 44 | Lowpass filter mode | 0 12dB Ladder, 1 24dB Ladder, 2 Drive, 3 Lowpass Gate, 4 SVF Bandpass, 5 SVF Notch, 6 Off |
| 45 | Highpass filter mode | 0 SVF Bandpass, 1 SVF Notch, 2 HP Ladder, 3 Off |
| 46 | Filter route | 0 Hpf > Lpf, 1 Lpf > Hpf, 2 Parallel |
| 48 | LFO 1 shape | 0 Sine, 1 Triangle, 2 Square, 3 Saw, 4 S&H, 5 Random Walk, 6 Warble |
| 49 | LFO 1 sync | 0 to 27 |
| 50 | LFO 2 shape | 0 Sine, 1 Triangle, 2 Square, 3 Saw, 4 S&H, 5 Random Walk, 6 Warble |
| 51 | LFO 2 sync | 0 to 27 |
| 52 | LFO 3 shape | 0 Sine, 1 Triangle, 2 Square, 3 Saw, 4 S&H, 5 Random Walk, 6 Warble |
| 53 | LFO 3 sync | 0 to 27 |
| 54 | LFO 4 shape | 0 Sine, 1 Triangle, 2 Square, 3 Saw, 4 S&H, 5 Random Walk, 6 Warble |
| 55 | LFO 4 sync | 0 to 27 |
| 56 | Envelope 1 mode | 0 ADSR, 1 AHD, 2 AR, 3 MPE |
| 57 | Envelope 1 curve | -50 to 50 spread |
| 58 | Envelope 1 follows (MPE mode) | 0 Pressure (Z), 1 Mod wheel (Y) |
| 59 | Envelope 2 mode | 0 ADSR, 1 AHD, 2 AR, 3 MPE |
| 60 | Envelope 2 curve | -50 to 50 spread |
| 61 | Envelope 2 follows (MPE mode) | 0 Pressure (Z), 1 Mod wheel (Y) |
| 62 | Envelope 3 mode | 0 ADSR, 1 AHD, 2 AR, 3 MPE |
| 63 | Envelope 3 curve | -50 to 50 spread |
| 64 | Envelope 3 follows (MPE mode) | 0 Pressure (Z), 1 Mod wheel (Y) |
| 65 | Envelope 4 mode | 0 ADSR, 1 AHD, 2 AR, 3 MPE |
| 66 | Envelope 4 curve | -50 to 50 spread |
| 67 | Envelope 4 follows (MPE mode) | 0 Pressure (Z), 1 Mod wheel (Y) |
| 68 | Mod FX type | 0 Disabled, 1 Flanger, 2 Chorus, 3 Phaser, 4 Warble, 5 Dimension, 6 Grain, 7 Trio |
| 69 | Distortion type | 0 Legacy, 1 Smooth |
| 70 | Clipping (legacy distortion) | 0 to 15 spread |
| 71 | Stereo width | -25 to 25 spread |
| 72 | Delay ping-pong | 0 Off, 1 On |
| 73 | Delay type | 0 Digital, 1 Analog |
| 74 | Delay sync | 0 to 27 |
| 75 | Stutter direction | 0 Use Song Settings, 1 Forward, 2 Reversed, 3 Forw-Ping, 4 Rvrs-Ping |
| 76 | Stutter quantize | 0 off, 1 on |
| 77 | Send to sidechain (kit row) | 0 to 50 spread |
| 78 | Sidechain sync | 0 to 9 |
| 79 | Sidechain attack | 0 to 50 spread |
| 80 | Sidechain release | 0 to 50 spread |
| 81 | Compressor ratio | 0 to 128 spread |
| 82 | Compressor attack | 0 to 128 spread |
| 83 | Compressor release | 0 to 128 spread |
| 84 | Compressor sidechain highpass | 0 to 128 spread |
| 85 | Compressor blend | 0 to 128 spread |
| 88 | Arpeggiator preset | 0 Off, 1 Up, 2 Down, 3 Both, 4 Random, 5 Walk, 6 Custom |
| 89 | Arpeggiator on | 0 Off, 1 On |
| 90 | Arpeggiator sync | 0 to 27 |
| 91 | Arpeggiator octaves | 1 to 8 spread |
| 92 | Arpeggiator octave mode | 0 Up, 1 Down, 2 Up & Down, 3 Alternate, 4 Random |
| 93 | Arpeggiator note mode | 0 Up, 1 Down, 2 Up & Down, 3 Random, 4 Walk1, 5 Walk2, 6 Walk3, 7 Played Order, 8 Pattern |
| 94 | Kit row chord | 0 None, 1 5th, 2 Sus2, 3 Min, 4 Maj, 5 Sus4, 6 Min7, 7 Dom7, 8 Maj7 |
| 95 | Arpeggiator step repeat | 1 to 8 spread |
| 96 | Include in the kit's arpeggiator (kit row) | 0 Off, 1 On |
| 97 | Randomizer lock | 0 Off, 1 On |
| 98 | Arpeggiator MPE velocity | 0 Disabled, 1 Aftertouch, 2 MPE Y |
| 100 | Bend range | 0 to 96 spread |
| 101 | Finger bend range, or a kit row's bend range | 0 to 96 spread |
| 102 | Sequence direction | 0 Forward, 1 Reversed, 2 Ping-Pong |

The complex and physical synth modes have their own oscillator types, and the numbers follow the menu there: 0 sine,
1 square and 2 saw in the complex mode, and 0 pluck, 1 strike, 2 noise, 3 pitched and 4 pulsed in the physical one.
Its resonators are 0 off, 1 string, 2 bar, 3 bell and 4 drum. The physical mode itself is 4, once it's turned on.

With a line input plugged in, an oscillator's 10, 11 and 12 are its left, right and stereo.

The syncs are in the menu's order: 0 off, 1 to 9 from whole notes down, 10 to 18 the same in triplets and 19 to 27
dotted. The sidechain's has only the first ten.

The numbers of what some sounds leave out are kept free there. Oscillator 2 has no DX7, so 9 does nothing. A kit or an
audio clip has no lowpass gate, so filter 3 does nothing.

## Choices

### The numbers never change

Controllers are set up with them. The parameters' own numbers in the code move whenever one is added in the middle, so
there's a table (`nrpn_map.h`, and the settings' at the end of `menus.cpp`). A new parameter fails a test until it's given
a free number there, and another test checks the tables above against the code.

### The depth of a cable is by the cable's number

A cable to another cable's depth has two sources and a parameter: 12,825 of them. They'd fit in 14 bits with everything
else only by packing the bits so tightly that there'd be no room for another source. So they go by the number of the
cable, counting from 0 in the order the sound holds them. It's janky. Making or deleting a cable moves the others'
numbers, and nothing on the Deluge shows them.

One thing makes it less so. A depth being moved stays with the cable it started on for a second after each message, so
a sweep that makes a cable, and so moves the others, doesn't jump to another one midway.

### A cable at 0

A cable turned to 0 is deleted, on the Deluge too. Sweeping through 0 over MIDI would lose its polarity, so the last few
deleted are remembered, and one that comes back gets the polarity it had.

### Settings go through their menus

A setting is set by the same code the menu uses, pointed at the clip for a moment. That way it's offered,
limited and applied just as it would be by hand. It also has to wait when a menu would: while the card is being read
or a file is being chosen, the last value of each of up to 16 settings is kept and set afterwards.

### Takeover

The MIDI takeover setting is for knobs that stop at the ends. NRPN edits always jump, as most of what sends 14 bits
is an app or an endless encoder.

## Feedback

It goes to the same channels as the CC feedback, but only once the Deluge has received an NRPN on a follow
channel since it was turned on. A controller that only knows CCs never gets any.

On changing clip the parameters go first, then the cables with their polarities, then the settings. It's six numbers
every 30 ms, which is what a DIN port can take. A sound takes about a second. Automation is sent at the same rate, in
turn.

A cable that isn't there isn't sent, so a controller goes on showing what it last had for that pair. Sending a 0 for
each of the 800 would take about 4 seconds each time.

## What it doesn't reach

- What needs the browser: samples, wavetables, presets and DX7 patches.
- The inside of a DX7 patch.
- The transpose of one zone of a multisample with several, and its variants, as nothing says which.
- An audio clip's attack. It's there to remove clicks, and has one value whatever its menu is turned to.
- MIDI and CV clips, whose CCs are their own.
- The song's own effects and the global settings.
