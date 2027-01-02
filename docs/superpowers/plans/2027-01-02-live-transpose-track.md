# Live Transpose Track Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The transpose track shifts each synth, MIDI and CV track's new notes as they play, and leaves the song key and clips alone.

**Architecture:** Part 1 moves the arps' record of sounding notes into a `SoundingNotes` class, with no change in behaviour. Part 2 has each melodic track work out a shifted pitch at note-on and store it in that record, so the note-off releases what was played. The shift is worked out from a list of held transpose notes, the song key and the track's mode.

**Tech Stack:** C++23 firmware, CppUTest host tests (32-bit, gcc-14), delugemu emulator.

**Spec:** `docs/superpowers/specs/2027-01-02-live-transpose-track-design.md`

## Global Constraints

- The arp does not know about transposing. No transpose or scale header is included from `arpeggiator.*` or `sounding_notes.*`.
- Notes already sounding keep their pitch and release correctly. The one exception is a note that fills its whole loop, which moves at the loop point.
- The transpose track never changes a clip, the song key or the song scale.
- Kits and audio tracks do not follow, and kit behaviour does not change.
- Audio path: fixed storage, no allocation. If the list is full, skip the new note.
- `ARP_MAX_INSTRUCTION_NOTES` stays 4.
- The value stored in flash byte 162 keeps its meaning: 0 = scale (was In Key), 1 = chromatic.
- Part 1 is finished and passing before Part 2 starts, so it can be merged by itself.
- Source paths are under `src/deluge/` and tests under `tests/unit/` unless written in full.

**Building the tests.** Run from the repo root, with `CC=gcc-14 CXX=g++-14`:

```bash
cmake -B build-tests -S tests -G Ninja
cmake --build build-tests --target UnitTests InstrumentTests
build-tests/unit/UnitTests -g <Group>
build-tests/unit/instruments/InstrumentTests -g <Group>
```

If the sandbox can't clone dependencies, fetch them at their pinned refs and pass `-DFETCHCONTENT_SOURCE_DIR_<NAME>=<dir>`.

## Review Focus

1. **The transpose changes between an arp step and the next one, and the next step's written pitch equals the old step's played pitch.** The old note is released. (Task 3: `ANewEntryDoesNotHoldBackAnOff`; Task 6: `AnArpStepWrittenAtTheSoundingPitchIsReleased`)
2. **The song key is changed by hand while shifted notes ring.** Their note-offs still match, and new notes use the new key. (Task 6: `ChangingTheKeyLeavesSoundingNotesReleasable`)
3. **A track's mode or preset is changed while a shifted note is held.** The note releases. (Task 6: `ChangingModeLeavesSoundingNotesReleasable`; Task 10: `ThePresetChangeKeepsTheMode`)
4. **Playback stops in the middle of a transpose note, then you play the keys.** They sound as written. (Task 5: `StoppingPlaybackClearsTheShift`)
5. **The transpose clip itself has an arp, or its notes overlap.** Every press gets its release, and no shift sticks. (Task 5: `OverlappingTransposeNotesUnwind`)

## Files

| File | Responsibility |
|---|---|
| Create `modulation/sounding_notes.h`, `.cpp` | The list of sounding notes. Knows nothing about scales |
| Create `gui/menu_item/transpose_mode.h`, `.cpp` | The per-track menu item |
| Modify `io/midi/midi_transpose.*` | The shift, the held transpose notes and the starting mode. Stops moving clips |
| Modify `modulation/arpeggiator.*`, `model/clip/arp_freeze.cpp` and every track type | Read and write `SoundingNotes` |
| Modify `model/instrument/melodic_instrument.*` | Holds the track's mode and the shift helper |

---

# Part 1: take the sounding notes out of the arp

### Task 1: The `SoundingNotes` class

**Files:** Create `modulation/sounding_notes.h`, `modulation/sounding_notes.cpp`. Test: create `tests/unit/sounding_notes_tests.cpp`. Modify `tests/unit/CMakeLists.txt` (source list).

**Interfaces:** Produces:

```cpp
struct SoundingNote {
	int16_t source;        // held input note it came from
	int16_t pitch;         // what the arp asked for; ARP_NOTE_NONE = free slot
	int16_t played;        // what the track played; ARP_NOTE_NONE until it does
	uint8_t memberChannel; // MIDI_CHANNEL_NONE until the track sets it
	bool gliding;
};
class SoundingNotes {
public:
	explicit SoundingNotes(std::span<SoundingNote> slots);      // the owner's fixed storage
	SoundingNote* start(int16_t source, int16_t pitch);         // nullptr if full
	SoundingNote end(SoundingNote& note);                       // frees the slot, returns a copy
	SoundingNote* find(int16_t source);                         // ignores gliding entries
	[[nodiscard]] bool isPlaying(int16_t played) const;         // any entry, gliding or not
	void clear();
	template <typename F> void forEach(F&& f);                  // occupied slots only; f may end() its entry
};
```

- `start()` with the same source and pitch as an entry that isn't gliding returns that entry, with `played` left alone. This stops one-shot entries piling up.
- Slots never move, so a pointer stays valid until `end()`.

`played` starts empty, not as the arp's pitch. Otherwise an arp step that hasn't played yet could look like it is holding the last step's pitch, and that pitch would never be released.

- [ ] **Step 1: Write the failing tests** in group `SoundingNotesTests`, over 4 slots:
  - `StartedNoteHasNotPlayed`: after `start(60, 72)`, `find(60)->pitch == 72`, `played == ARP_NOTE_NONE`, `!isPlaying(72)`.
  - `EndReturnsWhatWasPlayed`: set `played = 74`, `memberChannel = 3`. `end()` returns both, then `find(60) == nullptr` and `!isPlaying(74)`.
  - `SharedPitchPlaysUntilTheLastEnds`: sources 60 and 62 both with `played = 64`. End one: `isPlaying(64)`. End the other: `!isPlaying(64)`.
  - `AFullListRefusesAFifth`: the fifth `start()` returns `nullptr` and the first four are still found.
  - `RestartingANoteReusesItsEntry`: 10 calls of `start(60, 60)` return one pointer and leave three free slots.
  - `AGlidingNoteIsSeparate`: with the entry for 60 gliding, `start(60, 60)` returns a different entry, and `isPlaying` still sees the gliding one.
- [ ] **Step 2: Run them.** `UnitTests -g SoundingNotesTests`. Expected: the build fails with `sounding_notes.h` not found.
- [ ] **Step 3: Implement the class** as above.
- [ ] **Step 4: Run them again.** Expected: 6 tests pass.
- [ ] **Step 5: Commit** `Add SoundingNotes, a list of the notes a track has sounding`.

### Task 2: The arps and their tracks use `SoundingNotes`

This is one task because the arp's fields are read directly by every track type, so a part-way split doesn't compile.

**Files:**
- Modify: `modulation/arpeggiator.h`, `modulation/arpeggiator.cpp`
- Modify readers: `model/clip/arp_freeze.cpp`, `model/drum/gate_drum.cpp`, `model/drum/midi_drum.cpp`, `model/instrument/{non_audio,cv,midi}_instrument.cpp`, `model/instrument/kit.cpp`, `processing/sound/{sound,sound_drum,sound_instrument}.cpp`
- Test: `instruments/arp_note_off_tests.cpp`; create `instruments/track_note_off_tests.cpp` (add to that folder's `CMakeLists.txt` and README table)

**Interfaces:**
- Consumes: Task 1.
- Produces:

```cpp
// ArpReturnInstruction: replaces the four off arrays. Unused tails have pitch == ARP_NOTE_NONE / nullptr.
std::array<SoundingNote*, ARP_MAX_INSTRUCTION_NOTES> notesOn;      // new entries, for arpNoteOn
std::array<SoundingNote, ARP_MAX_INSTRUCTION_NOTES> notesOff;      // copies; already out of the list
std::array<SoundingNote, ARP_MAX_INSTRUCTION_NOTES> glideNotesOff;
// ArpeggiatorBase
SoundingNotes sounding;                                            // public
ArpeggiatorBase(std::span<SoundingNote> slots);
```

- `Arpeggiator` owns 128 slots and `ArpeggiatorForDrum` owns 8, because every drum has an arp.
- Removed: `ArpNote::{noteStatus, outputMemberChannel, noteCodeOnPostArp}`, `ArpeggiatorBase::{glideNoteCodeCurrentlyOnPostArp, outputMIDIChannelForGlideNoteCurrentlyOnPostArp}` and `ArpNoteStatus`.
- Added: `ArpNote::lastArpeggiated`, a `std::array<int16_t, ARP_MAX_INSTRUCTION_NOTES>` filled with `ARP_NOTE_NONE`. Only `takeNoteHeldThroughArpOff()` reads it, in place of `ARPEGGIATED`.
- `ArpeggiatorForKit::removeDrumIndex` renumbers `source`, `pitch` and `played` in `sounding`.
- Every track sets `played = pitch` when it plays an entry, and releases `played`. An entry that ends with `played == ARP_NOTE_NONE` needs no note-off. Kit row lookup and arp freeze read `pitch`.

- [ ] **Step 1: Write tests of today's behaviour** in `track_note_off_tests.cpp`, group `TrackNoteOffTests`. Add a `SentMidi` helper that clears the DIN transmit buffer, calls `midiEngine.flushAllQueuedMIDI()` and returns the list of `{on, channel, note}`. Use a MIDI instrument on channel 0, a CV instrument on channel 0 and the fixture's synth. All calls go through `sendNote()`.
  - `MidiNotePairs`: on 60, off 60 gives exactly `{on 60, off 60}`.
  - `MidiRetriggerSendsTheOffFirst`: on 60, on 60, off 60 gives on, off, on, off.
  - `MidiArpPairs`: arp on, hold 60 64 67 for 32 steps and release. Every on has one off, and nothing is left on.
  - `MidiArpGlidePairs`: the same with glide probability at maximum.
  - `MidiArpSwitchedOffWhileHeldPairs`: arp on, hold 60, switch the arp off, tick, release. Nothing is left on.
  - `CvFallsBackToTheHeldNote`: on 60, on 64, off 64. `cvEngine.isNoteOn(0, 60)`, and the gate never dropped.
  - `MonoSynthFallsBackToTheHeldNote`: the same on a mono synth. The active voice's `noteCodeAfterArpeggiation == 60`.
- [ ] **Step 2: Run them on the unchanged arp.** `InstrumentTests -g TrackNoteOffTests`. Expected: 7 pass. If one fails, the expectation is wrong or it is an existing bug: note which, and don't change behaviour in this task.
- [ ] **Step 3: Commit** `Test that tracks pair their note-ons and note-offs`.
- [ ] **Step 4: Move the arps and all readers over.** In `arp_note_off_tests.cpp` change only how `handle()` reads pitches.
- [ ] **Step 5: Run** `InstrumentTests -g TrackNoteOffTests`, `-g ArpNoteOffTests`, then all of `InstrumentTests` and `UnitTests` once. Expected: all pass.
- [ ] **Step 6: Check nothing was left behind.** `git grep -nE "noteCodeOnPostArp|outputMemberChannel|noteCodeOffPostArp|ArpNoteStatus" src tests`. Expected: no output.
- [ ] **Step 7: Build the firmware.** `./dbt build release`. Expected: it links. Put the change in RAM use in the commit message.
- [ ] **Step 8: Commit** `Arps keep their sounding notes in SoundingNotes`.

### Task 3: Release what was played

Nothing makes `played` differ from `pitch` yet, so these tests write `played` themselves. Kits are untouched.

**Files:** Modify `model/instrument/{non_audio,cv,midi}_instrument.cpp`, `processing/sound/{sound,sound_instrument}.cpp`. Test: `instruments/track_note_off_tests.cpp`.

**Interfaces:** Consumes Task 2. Produces these rules, used by Tasks 6 and 7:
- A track releases an ended entry's `played` only if `!sounding.isPlaying(played)`.
- On MIDI and CV, a note-on for a pitch another entry is playing sends that pitch's note-off first.
- Mono and legato fallback plays `sounding.find(heldNote)->played`.
- `noteIsOn(noteCode)` looks for a voice at `find(noteCode)->played`. Poly aftertouch and `setAdditionalChannels()` use `played` too.

- [ ] **Step 1: Write the failing tests.** After a note-on, `replay(entry, pitch)` in the test sends the off for the old pitch and the on for the new one, and sets `played`.
  - `AShiftedNoteReleasesItsPlayedPitch` (MIDI, CV and synth): 60 played as 62. Off 60 releases 62.
  - `TwoNotesOnOnePitchReleaseOnce` (MIDI): 60 and 62 both played as 64. Off 60 sends nothing. Off 62 sends one off for 64.
  - `FallbackReturnsToThePlayedPitch` (CV, mono synth, legato synth): 60 played as 62, then 67. Off 67 plays 62.
  - `NoteIsOnSeesAShiftedNote` (synth): with 60 played as 62, `noteIsOn(60, false)` is true and `noteIsOn(62, false)` is false.
  - `ANewEntryDoesNotHoldBackAnOff`: an arp step whose `pitch` is 62 follows a step with `played == 62`. An off for 62 is sent before the new on.
- [ ] **Step 2: Run** `InstrumentTests -g TrackNoteOffTests`. Expected: the five new tests fail.
- [ ] **Step 3: Implement the rules above.**
- [ ] **Step 4: Run** the group again, then `-g ArpNoteOffTests`. Expected: all pass.
- [ ] **Step 5: Commit** `Tracks release the pitch each note was played at`. **Part 1 ends here.**

---

# Part 2: the transposer

### Task 4: The shift

**Files:** Modify `src/definitions_cxx.hpp`, `io/midi/midi_transpose.{h,cpp}`. Test: create `instruments/transpose_track_tests.cpp` (the shift calls `Song`, which `UnitTests` mocks).

**Interfaces:** Produces:

```cpp
// definitions_cxx.hpp: replaces MIDITransposeControlMethod. Values are stored in flash.
enum class TransposeMode : uint8_t { SCALE, CHROMATIC, VOICE_LEAD, OFF };
constexpr auto kNumTransposeModes = util::to_underlying(TransposeMode::OFF) + 1;
// midi_transpose.h, in namespace MIDITranspose
int32_t referenceNote(MusicalKey const& key);
int32_t shiftNote(TransposeMode mode, int32_t note, int32_t transposeNote, MusicalKey const& key);
```

- Value 2 was `CHORD`, which no menu ever offered, so Voice Lead can use it.
- Reference: root pitch class 0 to 5 gives 60 + class, and 6 to 11 gives 48 + class. F# is the same distance either way and goes to 54.
- Scale and Voice Lead call the existing `Song::incrementYNoteInKey(note, ±1, inOctave, key)` once per degree, so they match screen transpose by construction. They start from the note's anchor, `key.accidentalAnchor(note, key.prefersFlats())`, then add back its distance from it.
- If the transpose note is out of the scale in Scale or Voice Lead, return the note unchanged.
- If a shifted result is outside 0 to 127, move it by 12 until it fits.

- [ ] **Step 1: Write the failing tests** in group `TransposeShiftTests`. In C major, the chord is 60 64 67:

| Test | Transpose note | Expected |
|---|---|---|
| `ReferenceIsNoShift` | 60, each mode | 60 64 67 |
| `ChromaticUp` | 62 | 62 66 69 |
| `ScaleUp` | 62 | 62 65 69 |
| `ScaleFifthUp` | 67 | 67 71 74 |
| `ScaleFourthDown` | 55 | 55 59 62 |
| `ScaleMoreThanAnOctave` | 74 | 74 77 81 |
| `VoiceLeadWraps` | 67, 55 and 79 | 67 71 62 |
| `OutOfScaleTransposeNoteIsIgnored` | 61, Scale and Voice Lead | 60 64 67 |
| `OffIsNoShift` | 67 | 60 64 67 |

  Also `AnAccidentalKeepsItsDistance` (61 with transpose note 62 in Scale gives 63), `PentatonicCountsItsOwnDegrees` (C D E G A, transpose note 64: 60 64 67 gives 64 69 72), `OutOfRangeMovesByOctaves` (120 with transpose note 72, chromatic, gives 120) and `ReferenceIsTheRootNearestMiddleC` (C 60, F 65, F# 54, G 55, B 59).
- [ ] **Step 2: Run** `InstrumentTests -g TransposeShiftTests`. Expected: the build fails on `shiftNote`.
- [ ] **Step 3: Implement both functions**, and rename the enum at its users.
- [ ] **Step 4: Run** the group. Expected: all pass.
- [ ] **Step 5: Commit** `Add the transpose track's note shift`.

### Task 5: Held transpose notes replace changing the key

**Files:** Modify `io/midi/midi_transpose.{h,cpp}`, `model/instrument/midi_instrument.cpp` (`sendNoteToInternal`, `allNotesOff`), `playback/learned_commands.cpp`, `playback/playback_handler.cpp` (`endPlayback`, `doSongSwap`), `model/song/song.{h,cpp}` (remove `hasBeenTransposed` and `transposeOffset`), `storage/flash_storage.cpp`. Test: `instruments/transpose_track_tests.cpp`.

**Interfaces:** Produces:

```cpp
class HeldTransposeNotes {
public:
	void press(int16_t note, bool hasRelease); // drops any held note that has no release; if 16 are held, drops the oldest
	void release(int16_t note);                // the only place that decides what a release does
	void clear();
	template <typename Accepts> std::optional<int16_t> newest(Accepts accepts) const;
};
namespace MIDITranspose {
extern TransposeMode startingMode;             // was controlMethod; same flash byte
extern HeldTransposeNotes held;
void noteOn(int32_t note, bool hasRelease);
void noteOff(int32_t note);
int32_t shift(TransposeMode mode, int32_t note); // uses currentSong->key; returns note if nothing is held
}
```

The same note can be held twice, by the track and a keyboard, so `release()` removes one matching entry. CC and program change pass `hasRelease = false`.

- [ ] **Step 1: Write the failing tests.**
  - `HeldTransposeNotesTests`: `NewestWins`; `ReleasingTheNewestFallsBack`; `ReleasingAnOlderOneKeepsTheNewest`; `NewestAcceptedSkipsOthers`; `ANoteHeldTwiceNeedsTwoReleases`; `ANoteWithoutReleaseIsReplacedByTheNextPress`; `SeventeenPressesKeepTheNewestSixteen`; `ReleasingAnUnknownNoteDoesNothing`.
  - `TransposeTrackTests`, with a second MIDI instrument on `MIDI_CHANNEL_TRANSPOSE`:
    - `TheKeyAndClipsDoNotChange`: play 67. The root, scale and every clip's row notes are as before, and a sounding synth voice is still on.
    - `OverlappingTransposeNotesUnwind`: on 62, on 67, off 62, off 67. The shift of 60 in Scale mode is 62, 67, 67, 60.
    - `StoppingPlaybackClearsTheShift`, `StoppingTheTransposeClipClearsItsNotes`, `SwappingSongsClearsTheShift`.
    - `AScaleTrackUsesTheNewestNoteInTheScale`: hold 62 then 61. Scale shifts 60 to 62, and Chromatic to 61.
- [ ] **Step 2: Run both groups.** Expected: the build fails on `HeldTransposeNotes`.
- [ ] **Step 3: Implement.** Delete the clip-moving body of `doTranspose`. Keep `Song::transposeAllScaleModeClips`, because the encoder still uses it.
- [ ] **Step 4: Run both groups.** Expected: all pass.
- [ ] **Step 5: Commit** `Hold transpose notes instead of changing the song key`.

### Task 6: Tracks play the shifted pitch

**Files:** Modify `model/instrument/melodic_instrument.{h,cpp}`, `model/instrument/non_audio_instrument.cpp`, `processing/sound/sound.{h,cpp}`, `processing/sound/sound_instrument.{h,cpp}`. Test: `instruments/transpose_track_tests.cpp`.

**Interfaces:**
- Consumes: `MIDITranspose::shift`, `SoundingNote::played`.
- Produces:

```cpp
// MelodicInstrument
std::optional<TransposeMode> transpose_mode_;  // empty until it is set, loaded or first asked for
TransposeMode transposeMode();                 // if empty, stores and returns MIDITranspose::startingMode
void setTransposeMode(TransposeMode mode);
int32_t pitchToPlay(int32_t pitch);            // unchanged if Off, or if needsEarlyPlayback() (the transpose track)
// Sound: virtual, returns pitch. SoundInstrument overrides it with MelodicInstrument's.
virtual int32_t pitchToPlay(int32_t pitch);
```

Each place that plays a new entry sets `played = pitchToPlay(pitch)`: `NonAudioInstrument::sendNote` and its two arp tick paths, `Sound::noteOn`, and `Sound::startArpNoteOns`. In `Sound` this comes before `DeferredNoteOns::startVoice`. A fallback to a held note does not call it.

- [ ] **Step 1: Write the failing tests**, in C major with the track's mode set directly:
  - `EachTrackFollowsItsOwnMode`: hold 67 and play 67 on three MIDI tracks set to Chromatic, Voice Lead and Off. They send 74, 62 and 67.
  - `SynthAndCvPlayTheShiftedPitch`.
  - `SoundingNotesKeepTheirPitch`: on 60, press transpose 62, off 60. Sends on 60, off 60.
  - `NewNotesGoBackWhenTheTransposeNoteEnds`.
  - `ARunningArpShiftsFromItsNextStep`.
  - `AnArpStepWrittenAtTheSoundingPitchIsReleased`: an arp over C and D, with the transpose moving 60 to 62 and back between steps. Everything pairs.
  - `MonoFallbackKeepsTheHeldNotesPitch`: 60 held as written, press transpose 62, on 64, off 64. Returns to 60.
  - `ChangingTheKeyLeavesSoundingNotesReleasable`, `ChangingModeLeavesSoundingNotesReleasable`: nothing is left on afterwards.
  - `RandomPlayPairs`: with a fixed seed, 5,000 random events (note on and off, transpose press and release, arp on and off, mode change, arp tick) on a MIDI, a CV and a synth track. After releasing everything, no MIDI note is on, the gate is off and every voice is releasing.
  - `RecordingWritesTheWrittenNote`: record 60 with transpose 62 held. The clip's note row is 60.
- [ ] **Step 2: Run** `-g TransposeTrackTests`. Expected: the new tests fail, except `SoundingNotesKeepTheirPitch`.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the group, then `-g TrackNoteOffTests`, `-g ArpNoteOffTests` and the arp freeze group. Expected: all pass.
- [ ] **Step 5: Commit** `Synth, MIDI and CV tracks follow the transpose track`.

### Task 7: Notes that fill their loop move, legato

**Files:** Modify `model/note/note_row.cpp` (`playNote`, constant branch), `model/instrument/melodic_instrument.h`, `model/instrument/non_audio_instrument.{h,cpp}`, `processing/sound/sound_instrument.{h,cpp}`. Test: `instruments/transpose_track_tests.cpp`.

**Interfaces:**
- Consumes: Tasks 3 and 6.
- Produces: `virtual void MelodicInstrument::moveHeldNote(ModelStackWithThreeMainThings* modelStack, int32_t noteCode)`. It does nothing if the arp is on, the note has no entry, or `pitchToPlay(pitch) == played`.
- **Synth:** move voices whose input note is `noteCode`, that play the entry's old pitch and aren't releasing. Set `lastNoteCode` to the old pitch first, so that portamento slides from there. With no such voice (a mono synth is playing another note), only the entry changes, so a later fallback goes to the new pitch. `Sound`'s own MIDI output follows the MIDI rule.
- **MIDI and CV:** note-on for the new pitch, set `played`, then note-off for the old pitch. Task 3's shared-pitch rules apply.

- [ ] **Step 1: Write the failing tests**, calling `playNote(..., noteMightBeConstant = true)` with note 60 already playing:
  - `ALoopFillingMidiNoteOverlapsItsMove`: transpose 62 pressed. Sends on 62 then off 60.
  - `ALoopFillingCvNoteKeepsItsGate`: the gate stays on and 62 is playing.
  - `ALoopFillingSynthNoteKeepsItsVoice`: the same voice object, not restarted, now at 62. With portamento on, its slide starts two semitones below.
  - `ASamePitchLoopSendsNothing`.
  - `AChordMovesEachNoteOnce`: voice lead 60 64 67 with transpose 67. The synth ends with three voices, at 67 71 62.
  - `TheArpIsNotMovedAtTheLoopPoint`.
- [ ] **Step 2: Run** the group. Expected: the first three and the chord test fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the group. Expected: all pass.
- [ ] **Step 5: Commit** `Move loop-filling notes to the new pitch at the loop point`.

### Task 8: Starting inside a transpose note

**Files:** Modify `model/note/note_row.cpp` (`attemptLateStartOfNextNoteToPlay`, `resumePlayback`), `playback/mode/arrangement.cpp` (`resetPlayPos`), `playback/mode/session.cpp` (`resetPlayPos` and the other loop that resumes several clips). Test: `instruments/transpose_track_tests.cpp`, using `playbackHandler` as `arp_freeze_tests.cpp` does.

**Interfaces:** Consumes `Output::needsEarlyPlayback()`. An output that returns true starts a note however late it is, and whatever the Catch Notes setting is. The resume loops visit those outputs first.

- [ ] **Step 1: Write the failing tests.** A four-bar transpose clip holds 67, the synth has a note on each beat, and Catch Notes is off.
  - `ArrangerStartInsideATransposeNoteShifts`: start at bar 3. The first synth voice is shifted.
  - `ArrangerJumpInsideATransposeNoteShifts`, `ArrangerLoopStartInsideATransposeNoteShifts`.
  - `LaunchingTheTransposeClipMidNoteShifts`, `UnmutingTheTransposeTrackMidNoteShifts`.
  - `OtherTracksKeepTheLatenessLimit`: a one-shot drum 100 ms late still doesn't start.
- [ ] **Step 2: Run** the group. Expected: all but the last fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the group. Expected: all pass.
- [ ] **Step 5: Commit** `Pick up a transpose note that has already started`.

### Task 9: Solo and stem export keep the transpose clip running

**Files:** Modify `model/song/song.cpp` (`isClipActive`, `isOutputActiveInArrangement`), `playback/mode/session.cpp` (solo and unsolo, immediate and at launch), `processing/stem_export/stem_export.cpp` (`disarmAllClipsForStemExport` and its restore). Test: `instruments/transpose_track_tests.cpp`.

**Interfaces:** Produces `bool Song::playsThroughSolo(Clip const& clip) const`: true when `clip.activeIfNoSolo` and its output `needsEarlyPlayback()`. For such a clip, another clip's solo neither stops it nor ends its recorded instance, and ending the solo doesn't restart it.

- [ ] **Step 1: Write the failing tests:** `SoloingAClipKeepsTheShift` (immediate and at launch), `UnsoloingDoesNotRestartTheTransposeClip` (its position carries on), `SoloingAnArrangerTrackKeepsTheShift`, `AStoppedTransposeClipStaysStoppedUnderSolo`, `ClipStemExportLeavesTheTransposeClipOn` (and restores everything afterwards), `SoloingStillStopsOtherClips`.
- [ ] **Step 2: Run** the group. Expected: the new tests fail, except the stopped clip and the last one.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the group, then all of `InstrumentTests` once. Expected: all pass.
- [ ] **Step 5: Commit** `Keep the transpose clip running under solo and stem export`.

### Task 10: Saving, older songs and preset changes

**Files:** Modify `model/output.cpp` (song-only attributes, beside `trackLink`), `model/instrument/melodic_instrument.{h,cpp}`, `model/song/song.cpp` (end of `readFromFile`, and both `takeTrackLinkFrom` calls). Test: `instruments/song_round_trip_tests.cpp`.

**Interfaces:**
- Consumes: `transpose_mode_` from Task 6.
- Produces: attribute `transposeMode` with values `off`, `chromatic`, `scale`, `voiceLead`, and `MelodicInstrument::takeTransposeModeFrom(Output const& old)`. Nothing is copied from a kit, an audio track or the transpose track.
- At the end of a song load, each melodic track with an empty mode gets `startingMode` if any of its clips (session or arrangement-only) is in scale mode, and `OFF` otherwise. An unknown value counts as empty.

- [ ] **Step 1: Write the failing tests:** `EachTracksTransposeModeLoadsBackAsSaved` (all four, on synth, MIDI and CV), `AnOlderSongsScaleTracksTakeTheStartingMode`, `AnOlderSongsOtherTracksAreOff`, `APresetDoesNotSaveTheTransposeMode`, `ThePresetChangeKeepsTheMode`, `ANewTrackTakesTheStartingMode`.
- [ ] **Step 2: Run** `-g SongRoundTripTests`. Expected: the new tests fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the group. Expected: all pass.
- [ ] **Step 5: Commit** `Save each track's transpose mode with the song`.

### Task 11: Menus, scale mode and docs

**Files:**
- Create: `gui/menu_item/transpose_mode.{h,cpp}`
- Modify: `gui/ui/menus.cpp` (beside each `track_link_menu` that serves synths, MIDI and CV), `gui/menu_item/midi/transpose.h`, `gui/l10n/{english.json,seven_segment.json,strings.h}`
- Modify, to remove the forced exit from scale mode: `gui/views/instrument_clip_view.cpp` (3 places), `model/clip/instrument_clip_minder.cpp`, `io/midi/midi_transpose.*`
- Docs: `website/src/content/docs/guidebook/04-sequencing/09-transposing.mdx`, `website/src/content/docs/changelogs/CHANGELOG.mdx`, and the menu hierarchy pages
- Test: `instruments/menu_hierarchy_tests.cpp`, `instruments/transpose_track_tests.cpp`

**Interfaces:** Produces `menu_item::TransposeMode final : Selection`. Both menus list Scale, Chromatic, Voice Lead, Off, in stored order, so no table is needed to convert them. `isRelevant()` is false for kits, audio and the transpose track.

| String | OLED | 7SEG |
|---|---|---|
| Item | Transpose | TRAN |
| Scale | Scale | SCAL |
| Chromatic | Chromatic | CHRO |
| Voice Lead | Voice Lead | VOIC |
| Off | the existing Off/Disabled string | as existing |

- [ ] **Step 1: Write the failing tests:** `TheMenuSetsOnlyThisTrack`, `TheMenuIsHiddenForKitsAndTheTransposeTrack`, `ATransposeClipCanUseScaleMode` (with the starting mode Chromatic), `AStoredStartingModeKeepsItsMeaning` (flash 0 is Scale, 1 is Chromatic, 200 is Scale).
- [ ] **Step 2: Run** `-g TransposeTrackTests`. Expected: the new tests fail.
- [ ] **Step 3: Implement the menus and remove the forced exits.** Delete strings that nothing uses any more.
- [ ] **Step 4: Update the docs.** The guidebook page covers the three modes with the design's C major examples, the per-track setting, the fixed reference octave, and gaps playing as written. The changelog entry says that existing songs with gaps in a transpose clip, or with one written in another octave, will sound different.
- [ ] **Step 5: Run** `-g TransposeTrackTests`, the menu hierarchy group and `node website/scripts/verify-menu-hierarchies.mjs`. Expected: all pass.
- [ ] **Step 6: Commit** `Choose how each track follows the transpose track`.

### Task 12: Check it in the emulator

**Files:** Scripts and recordings go in `/mnt/project-files/live-transpose-track/`, not in the repo.

- [ ] **Step 1: Run** `UnitTests` and `InstrumentTests` in full once, then `./dbt build release`. Expected: all pass, and it links.
- [ ] **Step 2: Make a test song** with a four-bar transpose clip (C, G, A, F), an arp synth, a one-bar pad that fills its loop, a mono bass and a MIDI track. Give the tracks different modes.
- [ ] **Step 3: Play it** in song view and in the arranger, including an arranger loop that starts inside a transpose note, and with the pad soloed. Log the DIN MIDI. Expected: the logged notes match the design's rules, every on has an off, nothing sounds after stop, and the saved song's key and clips are unchanged.
- [ ] **Step 4: Measure** the audio routine's time with this song against upstream main. Expected: no difference beyond the noise of repeated runs.
- [ ] **Step 5: Fix what this finds**, each with a test, then push the branch.
