# Live transpose track: design

## What and why

The transpose track should shift notes as they are played. It should not change the song key or the notes in any clip.
This lets you sequence chord changes across the song while the clips stay as written and held notes ring on.

Today each transpose note moves the rows of every scale mode clip, changes the song's root note (and rotates its scale,
in In Key mode), and stops any notes that are sounding (`MIDITranspose::doTranspose`, `Song::transposeAllScaleModeClips`,
`InstrumentClip::transpose`).

## Goals

- Each synth, MIDI and CV track has its own transposer, with one setting: Off, Chromatic, Scale or Voice Lead.
- The transposer works after the arp. The arp does not know about it.
- A shift applies to new notes only. Notes already sounding keep their pitch and release correctly.
- When the transpose note ends, new notes play as written again.

## Non-goals

- Kit and audio tracks do not follow.
- No chord detection: several held transpose notes are not read as a chord.
- The encoder's song transpose (press and turn vertical in song view) is unchanged. It still moves the key.
- No "hold the last transpose note" option now. It must stay cheap to add (see Held transpose notes).

## Failure would be

A stuck note, a note cut off by a transpose change, or a clip or song key changed by the transpose track.

## Behaviour

### The shift

A transpose note is measured from a fixed reference: the song's root note in the octave nearest middle C (note 60). The
reference itself means no shift.

| Mode | New notes move by |
|---|---|
| Chromatic | The semitones from the reference to the transpose note |
| Scale | The scale degrees from the reference to the transpose note, across octaves |
| Voice Lead | The same degrees, but each note wraps to stay in its own octave, counted from root to root |

Examples in C major, for a clip that plays C E G:

| Transpose note | Chromatic | Scale | Voice Lead |
|---|---|---|---|
| D above the reference | D F# A | D F A | D F A |
| G above the reference | G B D (D in the next octave) | G B D (D in the next octave) | D G B, all in the clip's octave |
| G below the reference | G B D (G and B in the octave below) | the same | D G B, all in the clip's octave |

- Scale and Voice Lead match screen transpose (`Song::incrementYNoteInKey`, without and with "in octave") applied once
  per degree. That function moves one step per call, so the transposer needs the same result for any number of steps.
- A note outside the scale keeps its distance from the in-scale note it is displayed on (`MusicalKey::accidentalAnchor`),
  as in screen transpose. This uses the song's key even when the clip is not in scale mode.
- Scale and Voice Lead ignore transpose notes outside the scale, as In Key does now. Chromatic accepts any note.
- The transpose note's octave makes no difference to Voice Lead.
- A note shifted outside 0 to 127 moves by octaves until it fits. A note that isn't shifted is never altered.
- The shift is worked out at each note-on, from the held transpose note and the song key at that moment.

### Held transpose notes

- The newest held transpose note sets the shift. When it ends, the newest one still held takes over. With none held,
  there is no shift.
- A Scale or Voice Lead track skips held notes outside the scale and uses the newest held one in it. So one transpose
  track can drive Chromatic and Scale tracks at once.
- Notes come from the transpose track or from the learned MIDI channel, and both feed the same list.
- A learned CC or program change never sends a release. It keeps its shift until the next transpose message or until
  playback stops.
- Stopping playback, stopping the transpose clip, or changing song clears what they were holding. A key still held on a
  learned keyboard may be cleared by a stop too.
- Keep the "what happens on release" decision in one place, so that holding the last note can be added as an option.

### The track's sounding notes

Each following track keeps a list of its sounding notes, filled after the arp. Each entry pairs the pitch the arp asked
for with the pitch that was played.

- **Note-on:** work out the shifted pitch, add the entry, play the shifted pitch.
- **Note-off:** look up the arp's pitch and release what was played. This releases every entry for that arp pitch, as an
  arp note-off does today. With no entry, use the arp's pitch.
- **Shared pitch:** if two entries play the same pitch, release it only when the last one ends. On MIDI and CV, a second
  note-on for a sounding pitch sends its note-off first, so that ons and offs stay paired.
- **Mono and legato:** falling back to a note that is still held returns to the pitch in its entry. It does not use the
  current shift.
- **All notes off:** clears the list wherever the arp is reset.
- Changing the track's mode does not affect notes that are sounding.

A running arp picks up a change at its next step. Auditioned and live-played notes are shifted too, and are recorded as
written. Freezing the arp into a clip writes unshifted notes.

### Notes that fill their whole loop

**Proposed, waiting for Mark's answer.** A note as long as its loop is not sent again when the loop repeats: it rings on
(`NoteRow::playNote`, `noteMightBeConstant`). A one-bar pad under a four-bar transpose clip would keep its first chord
until it is stopped. So at the loop point, if the note would now play at a different pitch from the one in its entry,
release it and play it again at the new pitch. If the pitch is the same, it rings on as today. This applies to synth, MIDI
and CV tracks.

### Timing

- **Normal ticks:** nothing to add. Transpose clips already play before all others on the same tick, and arps tick after
  all clips, in both song and arranger playback.
- **Starting partway through a transpose note:** its shift applies. This covers starting or jumping playback, an arranger
  loop that starts inside a transpose note, and launching or unmuting the transpose clip. Today a transpose note is only
  picked up late within 50 ms (`kAmountNoteOnLatenessAllowed`). The transpose track must also resume before other tracks,
  which `Arrangement::resetPlayPos` does not do.
- **Solo:** a transpose clip that is on keeps running while other clips or tracks are soloed, so a soloed part still
  follows the chords.
- **Stem export:** clip export keeps the transpose clip running, as arranger track export already does.

## Settings

- **Per track:** a "Transpose" item in the sound menu of synth tracks and in the menu of MIDI and CV tracks, with Off,
  Chromatic, Scale and Voice Lead. It is hidden for kits and for the transpose track itself.
- It belongs to the track, not to a clip. It is saved with the song but not in a preset, and it stays with the track when
  you change preset (as Track Link does: `Output::takeTrackLinkFrom`).
- **Starting mode:** the existing setting in `SETTINGS > MIDI > TRANSPOSE > MODE` becomes the mode for new tracks. It
  gains Voice Lead and Off, and In Key is renamed Scale. The value stored in flash must still mean the same for existing
  users.
- **Older songs:** a track with no saved mode takes the starting mode if it has any scale mode clip. Otherwise it is Off.
- **Transpose clips and scale mode:** a transpose clip is no longer forced out of scale mode when the setting is
  Chromatic, because the mode is now per track.

## What changes for existing songs

- Gaps in a transpose clip now play the written notes. Before, the last transpose note stayed in force.
- The octave reference is fixed. Before, the first transpose note played after loading snapped to the nearest octave, so
  starting from another place in the song could give another octave. A transpose clip written in another octave now shifts
  by those octaves too, except for Voice Lead tracks.

## Where the code needs care

- `SoundInstrument::noteIsOn()` compares a voice's played pitch with the clip's written pitch. It has to go through the
  list, or shifted notes look as if they aren't playing.
- `Sound::noteOffPostArpeggiator()` reads the arp's held notes for its mono and legato fallback, and uses their written
  pitch.
- `Arpeggiator::noteOff()` returns a note to fall back to, for CV. That is a return to a held note, not a new one.
- `Sound::noteOnPostArpeggiator()` is also reached late, through `DeferredNoteOns`. Shift before the note is deferred,
  because a pending note is cancelled by its played pitch.
- `NonAudioInstrument::polyphonicExpressionEventOnChannelOrNote()` sends poly aftertouch for the arp's pitch, and
  `MIDIInstrument::setAdditionalChannels()` sends note-offs for it.
- `Sound` has its own MIDI output (`outputMidiChannel`). Its all-notes-off and poly aftertouch also read the arp's pitches.
- `Sound` also plays kit rows, which must not change.
- One-shot samples may never get a note-off, so entries can outlive their notes. A new note-on for the same arp pitch must
  not let them pile up.
- This runs in the audio path: fixed storage, no allocation. If the list is full, play the note unshifted without an entry.

## Approaches

1. **A sounding-notes list after the arp, on each track (chosen by Mark).** One more structure to keep in step with the
   arp, but the arp stays unaware and every release has one place to look.
2. **Store the played pitch in the arp's own notes.** Less new code, because the arp already remembers what it plays when
   it is on. It makes the arp aware of transposing, so it is only a fallback if the list causes problems.
3. **Shift before the arp, or keep moving the clip's rows.** Ruled out: both change notes that are already held.

## Decided by Mark

One mode per track, with Off as the opt-out. A sounding-notes list after the arp. Shifts affect new notes only. New notes
go back to written when the transpose note ends. Mono fallback, shared pitch, out of range and starting mode as above.

## Calls made while writing this

- The reference octave is fixed at the root nearest middle C.
- CC and program change messages hold their shift, because they have no release.
- The track setting is not saved in presets.
- Transpose clips are no longer forced out of scale mode.
- Starting partway through a transpose note applies its shift.
- Solo and stem export leave the transpose clip running.

## Testing

- Unit tests for the shift: each mode, both directions, more than an octave, notes outside the scale, scales with fewer
  than seven notes, range limits.
- Unit tests for the sounding notes: transpose changes during a note, two notes on one pitch, mono and legato fallback,
  reset.
- Instrument tests for synth, MIDI and CV, with the arp on and off: every note-on gets a matching note-off across
  transpose changes.
- A song saved and reloaded keeps each track's mode, and an older song gets the right starting modes.
- Starting, jumping and looping inside a transpose note, and soloing another clip, keep the right shift.
- A note that fills its loop is played again only when its pitch changes.
- An emulator run with a transpose clip against an arp, a held pad and a mono bass, in song and arranger playback.

The guidebook page on transposing (`website/src/content/docs/guidebook/04-sequencing/09-transposing.mdx`) and the
changelog change with the code.

## Left to the builder

The list's size and layout, where the transposer sits in the class structure, the saved tag's name, and the exact place of
the menu item.
