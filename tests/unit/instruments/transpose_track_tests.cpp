// The transpose track: how far its notes shift the others', which of them counts, and what each track then plays.
#include "CppUTest/TestHarness.h"
#include "io/midi/midi_transpose.h"
#include "model/scale/musical_key.h"
#include "played_notes.h"

constexpr auto kScale = TransposeMode::SCALE;
constexpr auto kChromatic = TransposeMode::CHROMATIC;
constexpr auto kVoiceLead = TransposeMode::VOICE_LEAD;
constexpr auto kOff = TransposeMode::OFF;

namespace {
MusicalKey keyOf(int16_t root, std::initializer_list<uint8_t> scale = {0, 2, 4, 5, 7, 9, 11}) {
	MusicalKey key;
	key.rootNote = root;
	key.modeNotes = NoteSet{};
	for (uint8_t note : scale) {
		key.modeNotes.add(note);
	}
	return key;
}

// A chord, each note shifted
std::string shifted(TransposeMode mode, int32_t transpose_note, std::initializer_list<int32_t> chord = {60, 64, 67},
                    MusicalKey const& key = keyOf(0)) {
	std::string notes;
	for (int32_t note : chord) {
		notes += std::to_string(MIDITranspose::shiftNote(mode, note, transpose_note, key)) + " ";
	}
	return notes;
}
} // namespace

TEST_GROUP(TransposeShiftTests){};

TEST(TransposeShiftTests, ReferenceIsNoShift) {
	for (TransposeMode mode : {kScale, kChromatic, kVoiceLead, kOff}) {
		STRCMP_EQUAL("60 64 67 ", shifted(mode, 60).c_str());
	}
}
TEST(TransposeShiftTests, Chromatic) {
	STRCMP_EQUAL("62 66 69 ", shifted(kChromatic, 62).c_str());
	STRCMP_EQUAL("59 63 66 ", shifted(kChromatic, 59).c_str());
}
TEST(TransposeShiftTests, ScaleMovesByDegrees) {
	STRCMP_EQUAL("62 65 69 ", shifted(kScale, 62).c_str());
	STRCMP_EQUAL("67 71 74 ", shifted(kScale, 67).c_str());
	STRCMP_EQUAL("55 59 62 ", shifted(kScale, 55).c_str());
	STRCMP_EQUAL("74 77 81 ", shifted(kScale, 74).c_str());
}
TEST(TransposeShiftTests, VoiceLeadWraps) {
	for (int32_t transpose_note : {55, 67, 79}) {
		STRCMP_EQUAL("67 71 62 ", shifted(kVoiceLead, transpose_note).c_str());
	}
}
TEST(TransposeShiftTests, OutOfScaleTransposeNoteIsIgnored) {
	STRCMP_EQUAL("60 64 67 ", shifted(kScale, 61).c_str());
	STRCMP_EQUAL("60 64 67 ", shifted(kVoiceLead, 61).c_str());
}
TEST(TransposeShiftTests, OffIsNoShift) {
	STRCMP_EQUAL("60 64 67 ", shifted(kOff, 67).c_str());
}
TEST(TransposeShiftTests, AnAccidentalKeepsItsDistance) {
	STRCMP_EQUAL("63 ", shifted(kScale, 62, {61}).c_str());
}
TEST(TransposeShiftTests, PentatonicCountsItsOwnDegrees) {
	STRCMP_EQUAL("64 69 72 ", shifted(kScale, 64, {60, 64, 67}, keyOf(0, {0, 2, 4, 7, 9})).c_str());
}
TEST(TransposeShiftTests, OutOfRangeMovesByOctaves) {
	STRCMP_EQUAL("120 ", shifted(kChromatic, 72, {120}).c_str());
	STRCMP_EQUAL("3 ", shifted(kChromatic, 48, {3}).c_str());
}
TEST(TransposeShiftTests, ReferenceIsTheRootNearestMiddleC) {
	LONGS_EQUAL(60, MIDITranspose::referenceNote(keyOf(0)));
	LONGS_EQUAL(65, MIDITranspose::referenceNote(keyOf(41)));
	LONGS_EQUAL(54, MIDITranspose::referenceNote(keyOf(66)));
	LONGS_EQUAL(55, MIDITranspose::referenceNote(keyOf(-5)));
	LONGS_EQUAL(59, MIDITranspose::referenceNote(keyOf(11)));
}

TEST_GROUP(HeldTransposeNotesTests) {
	HeldTransposeNotes held;
	// 0 if there isn't one
	[[nodiscard]] int32_t newest() const {
		return held.newest([](int16_t) { return true; }).value_or(0);
	}
};

TEST(HeldTransposeNotesTests, TheNewestHeldCounts) {
	held.press(60, true);
	held.press(62, true);
	held.press(64, true);
	LONGS_EQUAL(64, newest());
	LONGS_EQUAL(62, *held.newest([](int16_t note) { return note < 64; }));
	held.release(62);
	LONGS_EQUAL(64, newest());
	held.release(64);
	LONGS_EQUAL(60, newest());
	held.release(99);
	LONGS_EQUAL(60, newest());
	held.clear();
	LONGS_EQUAL(0, newest());
}
TEST(HeldTransposeNotesTests, ANoteHeldTwiceNeedsTwoReleases) {
	held.press(62, true);
	held.press(62, true);
	held.release(62);
	LONGS_EQUAL(62, newest());
	held.release(62);
	LONGS_EQUAL(0, newest());
}
TEST(HeldTransposeNotesTests, ANoteWithoutReleaseIsReplacedByTheNextPress) {
	held.press(62, false);
	LONGS_EQUAL(62, newest());
	held.press(64, true);
	held.release(64);
	LONGS_EQUAL(0, newest());
}
TEST(HeldTransposeNotesTests, SeventeenPressesKeepTheNewestSixteen) {
	for (int32_t note = 1; note <= 17; note++) {
		held.press(note, true);
	}
	for (int32_t note = 17; note > 1; note--) {
		LONGS_EQUAL(note, newest());
		held.release(note);
	}
	LONGS_EQUAL(0, newest());
}

namespace {
// In C major, with a MIDI track routed to transpose
class Transposing : public PlayedNotes {
public:
	InstrumentClip* transpose_clip = world.addMidiClip();
	MelodicInstrument* transpose = static_cast<MelodicInstrument*>(transpose_clip->output);

	Transposing() {
		world.song->key = keyOf(0);
		static_cast<MIDIInstrument*>(transpose)->setChannel(MIDI_CHANNEL_TRANSPOSE);
		MIDITranspose::held.clear();
	}
	~Transposing() {
		transpose->arpeggiator.reset();
		MIDITranspose::held.clear();
	}
	Transposing(const Transposing&) = delete;
	Transposing& operator=(const Transposing&) = delete;
	Transposing(Transposing&&) = delete;
	Transposing& operator=(Transposing&&) = delete;

	NoteRow* addRow(InstrumentClip* clip, int32_t note) {
		NoteRow* row = clip->noteRows.insertNoteRowAtY(note);
		CHECK(row != nullptr);
		return row;
	}
	void press(int32_t note) { on(transpose, note); }
	void release(int32_t note) { off(transpose, note); }
};
} // namespace

TEST_GROUP(TransposeTrackTests) {
	Transposing notes;
};

TEST(TransposeTrackTests, TheKeyAndClipsDoNotChange) {
	notes.addRow(notes.world.synth_clip, 64);
	const int32_t rows = notes.world.synth_clip->noteRows.getElement(0)->y;
	notes.world.synth_clip->inScaleMode = true;
	notes.on(notes.synth, 60);
	notes.press(67);
	LONGS_EQUAL(0, notes.world.song->key.rootNote);
	CHECK(notes.world.song->key.modeNotes == keyOf(0).modeNotes);
	LONGS_EQUAL(rows, notes.world.synth_clip->noteRows.getElement(0)->y);
	STRCMP_EQUAL("60 ", notes.playing(notes.synth).c_str());
}

TEST(TransposeTrackTests, OverlappingTransposeNotesUnwind) {
	notes.press(62);
	LONGS_EQUAL(62, MIDITranspose::shift(kScale, 60));
	notes.press(67);
	LONGS_EQUAL(67, MIDITranspose::shift(kScale, 60));
	notes.release(62);
	LONGS_EQUAL(67, MIDITranspose::shift(kScale, 60));
	notes.release(67);
	LONGS_EQUAL(60, MIDITranspose::shift(kScale, 60));
}

TEST(TransposeTrackTests, AScaleTrackUsesTheNewestNoteInTheScale) {
	notes.press(62);
	notes.press(61);
	LONGS_EQUAL(62, MIDITranspose::shift(kScale, 60));
	LONGS_EQUAL(61, MIDITranspose::shift(kChromatic, 60));
}

TEST(TransposeTrackTests, StoppingPlaybackClearsTheShift) {
	playbackHandler.setupPlaybackUsingInternalClock();
	MIDITranspose::noteOn(67, false);
	playbackHandler.endPlayback();
	LONGS_EQUAL(60, MIDITranspose::shift(kScale, 60));
}

TEST(TransposeTrackTests, StoppingTheTransposeTrackReleasesOnlyItsNotes) {
	MIDITranspose::noteOn(62, true); // From the learned channel
	notes.press(67);
	static_cast<MIDIInstrument*>(notes.transpose)->allNotesOff();
	LONGS_EQUAL(62, MIDITranspose::shift(kScale, 60));
}

// Turned by hand in the song view. The key moves, and with it the note that doesn't shift, which can change octave
TEST(TransposeTrackTests, TransposingTheSongKeepsTheShift) {
	notes.transpose_clip->inScaleMode = true;
	notes.addRow(notes.transpose_clip, 62);
	for (int32_t i = 0; i < 12; i++) {
		notes.world.song->transposeAllScaleModeClips(1);
		const MusicalKey& key = notes.world.song->key;
		LONGS_EQUAL(2, notes.transpose_clip->noteRows.getElement(0)->y - MIDITranspose::referenceNote(key));
	}
}
