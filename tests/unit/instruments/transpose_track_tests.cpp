// The transpose track: how far its notes shift the others', which of them counts, and what each track then plays.
#include "CppUTest/TestHarness.h"
#include "gui/menu_item/midi/transpose.h"
#include "io/midi/midi_transpose.h"
#include "model/clip/clip_instance.h"
#include "model/note/note.h"
#include "model/scale/musical_key.h"
#include "model/settings/runtime_feature_settings.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback_clock.h"
#include "played_notes.h"
#include "processing/stem_export/stem_export.h"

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
	void addNote(InstrumentClip* clip, int32_t note, int32_t pos, int32_t length) {
		auto* stack = world.stack(memory)->addTimelineCounter(clip)->addNoteRow(note, addRow(clip, note));
		CHECK(
		    stack->getNoteRow()->attemptNoteAdd(pos, length, 100, kNumProbabilityValues, Iterance{}, 0, stack, nullptr)
		    != 0);
	}
	// As for a note that fills its clip, when the clip loops
	void move(MelodicInstrument* track, int32_t note) { track->moveHeldNote(stackFor(track), note); }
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

TEST(TransposeTrackTests, EachTrackFollowsItsOwnMode) {
	struct {
		TransposeMode mode;
		const char* played;
	} const expected[] = {{kScale, "74 "}, {kChromatic, "74 "}, {kVoiceLead, "62 "}, {kOff, "67 "}};
	notes.press(67);
	for (MelodicInstrument* track : notes.tracks()) {
		for (auto const& [mode, played] : expected) {
			track->setTransposeMode(mode);
			notes.on(track, 67);
			STRCMP_EQUAL(played, notes.playing(track).c_str());
			notes.off(track, 67);
			STRCMP_EQUAL("", notes.playing(track).c_str());
		}
	}
}

TEST(TransposeTrackTests, NotesPlayingKeepTheirPitchAndNewOnesGoBack) {
	for (MelodicInstrument* track : notes.tracks()) {
		track->setTransposeMode(kChromatic);
		notes.on(track, 60);
		notes.press(62);
		STRCMP_EQUAL("60 ", notes.playing(track).c_str());
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.playing(track).c_str());
		notes.on(track, 60);
		notes.release(62);
		STRCMP_EQUAL("62 ", notes.playing(track).c_str());
		notes.off(track, 60);
		notes.on(track, 60);
		STRCMP_EQUAL("60 ", notes.playing(track).c_str());
		notes.off(track, 60);
	}
}

// E.g. a pad auditioned while the sequencer plays its note
TEST(TransposeTrackTests, ANoteStartedAgainAtANewPitchEndsTheOldOne) {
	for (MelodicInstrument* track : notes.tracks()) {
		track->setTransposeMode(kChromatic);
		notes.on(track, 60);
		notes.press(62);
		notes.on(track, 60);
		STRCMP_EQUAL("62 ", notes.playing(track).c_str());
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.playing(track).c_str());
		notes.release(62);
	}
}

TEST(TransposeTrackTests, ARunningArpShiftsFromItsNextStep) {
	for (MelodicInstrument* track : notes.tracks()) {
		track->setTransposeMode(kChromatic);
		notes.setArp(track, true);
		notes.arpOf(track).numOctaves = 1;
		notes.on(track, 60);
		notes.steps(track);
		notes.press(62);
		STRCMP_EQUAL("60 ", notes.playing(track).c_str());
		notes.steps(track);
		STRCMP_EQUAL("62 ", notes.playing(track).c_str());
		notes.release(62);
		notes.steps(track);
		STRCMP_EQUAL("60 ", notes.playing(track).c_str());
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
}

TEST(TransposeTrackTests, MonoFallbackKeepsTheHeldNotesPitch) {
	notes.synth->polyphonic = PolyphonyMode::MONO;
	for (MelodicInstrument* track : {static_cast<MelodicInstrument*>(notes.synth), notes.cv}) {
		track->setTransposeMode(kChromatic);
		notes.on(track, 60);
		notes.press(62);
		notes.on(track, 64);
		STRCMP_EQUAL("66 ", notes.playing(track).c_str());
		notes.off(track, 64);
		STRCMP_EQUAL("60 ", notes.playing(track).c_str());
		notes.off(track, 60);
		notes.release(62);
	}
}

// Whatever happens in whatever order, once everything's released nothing is left on
TEST(TransposeTrackTests, RandomPlayPairs) {
	uint32_t seed = 12345;
	auto random = [&](int32_t below) {
		seed = seed * 1664525 + 1013904223;
		return static_cast<int32_t>((seed >> 16) % below);
	};
	constexpr TransposeMode kModes[] = {kScale, kChromatic, kVoiceLead, kOff};
	constexpr PolyphonyMode kPolyphony[] = {PolyphonyMode::POLY, PolyphonyMode::MONO, PolyphonyMode::LEGATO};
	for (int32_t round = 0; round < 50; round++) {
		notes.synth->polyphonic = kPolyphony[round % 3];
		for (int32_t event = 0; event < 300; event++) {
			MelodicInstrument* track = notes.tracks()[random(3)];
			const int32_t note = 58 + random(8);
			switch (random(10)) {
			case 0:
			case 1:
			case 2:
				notes.on(track, note);
				break;
			case 3:
			case 4:
				notes.off(track, note);
				break;
			case 5:
				notes.press(note);
				break;
			case 6:
				notes.release(note);
				break;
			case 7:
				if (random(4) == 0) {
					notes.setArp(track, random(2) != 0);
					notes.arpOf(track).glideProbability = random(2) != 0 ? 0xFFFFFFFF : 0;
				}
				break;
			case 8:
				track->setTransposeMode(kModes[random(4)]);
				notes.world.song->key.rootNote = random(12);
				break;
			default:
				notes.steps(track);
			}
			notes.sent.take();
		}
		for (MelodicInstrument* track : notes.tracks()) {
			for (int32_t note = 58; note < 66; note++) {
				notes.off(track, note);
			}
			STRCMP_EQUAL("", notes.playing(track).c_str());
			CHECK(track->arpeggiator.sounding.begin() == track->arpeggiator.sounding.end());
		}
		STRCMP_EQUAL("", notes.sent.unpaired().c_str());
	}
}

TEST(TransposeTrackTests, AMovedMidiNoteOverlapsTheOldOne) {
	notes.midi->setTransposeMode(kChromatic);
	notes.on(notes.midi, 60);
	notes.move(notes.midi, 60);
	notes.press(62);
	notes.move(notes.midi, 60);
	notes.move(notes.midi, 60);
	notes.off(notes.midi, 60);
	STRCMP_EQUAL("+60 +62 -60 -62 ", notes.sent.take().c_str());
}

TEST(TransposeTrackTests, ACvNoteIsMovedIfItHasTheOutput) {
	notes.cv->setTransposeMode(kChromatic);
	notes.on(notes.cv, 60);
	notes.press(62);
	notes.move(notes.cv, 60);
	STRCMP_EQUAL("62 ", notes.playing(notes.cv).c_str());
	notes.on(notes.cv, 67);
	notes.release(62);
	notes.move(notes.cv, 60);
	STRCMP_EQUAL("69 ", notes.playing(notes.cv).c_str());
	notes.off(notes.cv, 67);
	STRCMP_EQUAL("60 ", notes.playing(notes.cv).c_str());
}

TEST(TransposeTrackTests, AMovedSynthChordKeepsItsVoices) {
	notes.synth->setTransposeMode(kVoiceLead);
	notes.synth->outputMidiChannel = 0;
	for (int32_t note : {60, 64, 67}) {
		notes.on(notes.synth, note);
	}
	notes.press(67);
	for (int32_t note : {60, 64, 67}) {
		notes.move(notes.synth, note);
	}
	STRCMP_EQUAL("62 67 71 ", notes.playing(notes.synth).c_str());
	LONGS_EQUAL(3, notes.synth->voices().size());
	for (int32_t note : {60, 64, 67}) {
		notes.off(notes.synth, note);
	}
	STRCMP_EQUAL("", notes.playing(notes.synth).c_str());
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
}

TEST(TransposeTrackTests, AMidiChordMovesEachNoteOnce) {
	notes.midi->setTransposeMode(kVoiceLead);
	for (int32_t note : {60, 64, 67}) {
		notes.on(notes.midi, note);
	}
	notes.press(67);
	for (int32_t note : {60, 64, 67}) {
		notes.move(notes.midi, note);
	}
	STRCMP_EQUAL("62 67 71 ", notes.playing(notes.midi).c_str());
	for (int32_t note : {60, 64, 67}) {
		notes.off(notes.midi, note);
	}
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
}

// Notes from different input channels on one pitch. Whichever ends last switches it off, where it was last played
TEST(TransposeTrackTests, NotesOnOnePitchShareAnMpeChannel) {
	static_cast<MIDIInstrument*>(notes.midi)->setChannel(MIDI_CHANNEL_MPE_LOWER_ZONE);
	notes.midi->setTransposeMode(kChromatic);
	notes.on(notes.midi, 64);
	notes.off(notes.midi, 64);
	for (int32_t note : {60, 67, 64, 62}) {
		notes.on(notes.midi, note);
	}
	notes.press(65);
	notes.on(notes.midi, 59);
	auto& sounding = notes.midi->arpeggiator.sounding;
	LONGS_EQUAL(2, std::ranges::count(sounding, 64, &SoundingNote::played));
	LONGS_EQUAL(sounding.find(59)->memberChannel, sounding.find(64)->memberChannel);
}

TEST(TransposeTrackTests, AnArpIsNotMoved) {
	notes.midi->setTransposeMode(kChromatic);
	notes.setArp(notes.midi, true);
	notes.on(notes.midi, 60);
	notes.steps(notes.midi);
	notes.press(62);
	notes.sent.take();
	notes.move(notes.midi, 60);
	STRCMP_EQUAL("", notes.sent.take().c_str());
}

namespace {
// The synth, MIDI, CV and transpose clips playing
class Playing {
public:
	explicit Playing(Transposing& notes, bool in_arranger = false)
	    : midi_clock_(playbackHandler.midiOutClockEnabled), playback_mode_(currentPlaybackMode) {
		playbackHandler.midiOutClockEnabled = false;
		notes.world.song->lastClipInstanceEnteredStartPos = in_arranger ? 0 : -1;
		notes.world.kit_clip->activeIfNoSolo = false;
		notes.world.audio_clip->activeIfNoSolo = false;
		playbackHandler.setupPlaybackUsingInternalClock();
	}
	~Playing() {
		playbackHandler.endPlayback();
		playbackHandler.midiOutClockEnabled = midi_clock_;
		currentPlaybackMode = playback_mode_;
	}
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	Playing(Playing&&) = delete;
	Playing& operator=(Playing&&) = delete;

private:
	bool midi_clock_;
	PlaybackMode* playback_mode_;
};

// A transpose note of a bar and a half, and a chromatic synth with a note on the beat, its clip half a bar long
class LongTransposeNote : public Transposing {
public:
	LongTransposeNote() : catch_notes_(runtimeFeatureSettings.get(RuntimeFeatureSettingType::CatchNotes)) {
		catchNotes(false);
		// A tick is soon enough for a note to still be started late
		world.song->setClockTempoFromNumSamples(441);
		synth->setTransposeMode(kChromatic);
		addNote(world.synth_clip, 60, 0, 24);
		transpose_clip->loopLength = 384;
		addNote(transpose_clip, 67, 0, 288);
	}
	~LongTransposeNote() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::CatchNotes, catch_notes_); }
	LongTransposeNote(const LongTransposeNote&) = delete;
	LongTransposeNote& operator=(const LongTransposeNote&) = delete;
	LongTransposeNote(LongTransposeNote&&) = delete;
	LongTransposeNote& operator=(LongTransposeNote&&) = delete;

	static void catchNotes(bool on) {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::CatchNotes, on ? 1 : 0);
	}
	// Where the transpose notes held move note 60
	static int32_t shifted60() { return MIDITranspose::shift(kChromatic, 60); }
	// Each clip on its output's row in the arranger, the transpose track below the others
	void placeInArranger() {
		for (InstrumentClip* clip : {world.synth_clip, transpose_clip}) {
			ClipInstanceVector& instances = clip->output->clipInstances;
			ClipInstance* instance = instances.getElement(instances.insertAtKey(0));
			instance->length = 384;
			instance->clip = clip;
		}
		CHECK(world.song->firstOutput == transpose);
		world.song->firstOutput = transpose->next;
		Output* last = world.song->firstOutput;
		while (last->next != nullptr) {
			last = last->next;
		}
		last->next = transpose;
		transpose->next = nullptr;
	}

private:
	uint32_t catch_notes_;
};
} // namespace

TEST(TransposeTrackTests, NotesThatFillTheirClipMoveWhenItLoops) {
	notes.transpose_clip->loopLength = 192;
	notes.addNote(notes.transpose_clip, 62, 96, 96);
	for (MelodicInstrument* track : notes.tracks()) {
		track->setTransposeMode(kChromatic);
		notes.addNote(static_cast<InstrumentClip*>(track->getActiveClip()), 60, 0, 96);
	}
	{
		Playing playing(notes);
		playTicks(48);
		const Voice* voice = notes.synth->voices().front().get();
		for (const char* pitch : {"60 ", "62 ", "60 "}) {
			for (MelodicInstrument* track : notes.tracks()) {
				STRCMP_EQUAL(pitch, notes.playing(track).c_str());
			}
			LONGS_EQUAL(1, notes.synth->voices().size());
			POINTERS_EQUAL(voice, notes.synth->voices().front().get());
			playTicks(96);
		}
	}
	for (MelodicInstrument* track : notes.tracks()) {
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
}

TEST_GROUP(StartedTransposeNoteTests) {
	LongTransposeNote notes;
};

TEST(StartedTransposeNoteTests, AnArrangerJumpIntoItShifts) {
	notes.placeInArranger();
	Playing playing(notes, true);
	arrangement.resetPlayPos(96);
	playTicks(1, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
}

// As the arranger's loop does, where both the transpose note and the synth's have already started
TEST(StartedTransposeNoteTests, AnArrangerJumpIntoBothNotesShifts) {
	LongTransposeNote::catchNotes(true);
	notes.placeInArranger();
	Playing playing(notes, true);
	arrangement.resetPlayPos(97);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
}

TEST(StartedTransposeNoteTests, AStartInTheSongInsideItShifts) {
	LongTransposeNote::catchNotes(true);
	const int32_t last = notes.world.song->sessionClips.getNumElements() - 1;
	notes.world.song->sessionClips.swapElements(0, last);
	CHECK(notes.world.song->sessionClips.getClipAtIndex(0) == notes.transpose_clip);
	Playing playing(notes);
	session.resetPlayPos(97);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
}

TEST(StartedTransposeNoteTests, LaunchingItsClipLateShifts) {
	notes.transpose_clip->activeIfNoSolo = false;
	Playing playing(notes);
	playTicks(50, 441);
	LONGS_EQUAL(60, LongTransposeNote::shifted60());
	int32_t index = notes.world.song->sessionClips.getIndexForClip(notes.transpose_clip);
	session.toggleClipStatus(notes.transpose_clip, &index, true, 0);
	playTicks(50, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
}

TEST(StartedTransposeNoteTests, UnmutingItsTrackShifts) {
	notes.placeInArranger();
	notes.transpose->mutedInArrangementMode = true;
	Playing playing(notes, true);
	playTicks(50, 441);
	notes.transpose->mutedInArrangementMode = false;
	// As the arranger view does
	arrangement.resumeClipInstancePlayback(notes.transpose->clipInstances.getElement(0));
	playTicks(50, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
}

TEST(StartedTransposeNoteTests, TransposingTheSongKeepsItGoing) {
	notes.transpose_clip->inScaleMode = true;
	Playing playing(notes);
	playTicks(50, 441);
	notes.world.song->transposeAllScaleModeClips(2);
	LONGS_EQUAL(67, LongTransposeNote::shifted60());
	// The synth's clip has moved up with the key
	playTicks(50, 441);
	STRCMP_EQUAL("69 ", notes.playing(notes.synth).c_str());
}

TEST(StartedTransposeNoteTests, ChangingTheScaleKeepsItGoing) {
	notes.transpose_clip->inScaleMode = true;
	Playing playing(notes);
	playTicks(50, 441);
	notes.world.song->changeMusicalMode(4, -1); // G flat, in place of G
	LONGS_EQUAL(66, LongTransposeNote::shifted60());
}

TEST(StartedTransposeNoteTests, OtherTracksStillDoNotStartLate) {
	notes.addNote(notes.midi_clip, 60, 0, 96);
	Playing playing(notes);
	session.resetPlayPos(48);
	playTicks(1, 441);
	STRCMP_EQUAL("", notes.playing(notes.midi).c_str());
}

// A solo on another track leaves the transpose track playing. Each of these has the transpose note going, started at
// its clip's start, and the synth's note coming up at 96 and every 96 after.
TEST(StartedTransposeNoteTests, SoloingAClipKeepsTheShift) {
	Playing playing(notes);
	playTicks(50, 441);
	session.soloClipAction(notes.world.synth_clip, true, 0);
	playTicks(50, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
	CHECK_FALSE(notes.world.song->isClipActive(notes.midi_clip));
	// Ending it doesn't start the transpose clip again, where the soloed clip has got to
	session.soloClipAction(notes.world.synth_clip, true, 0);
	playTicks(10, 441);
	LONGS_EQUAL(110, notes.transpose_clip->getLivePos());
	LONGS_EQUAL(14, notes.midi_clip->getLivePos());
}

TEST(StartedTransposeNoteTests, SoloingAClipAtALaunchKeepsTheShift) {
	Playing playing(notes);
	playTicks(50, 441);
	session.soloClipAction(notes.world.synth_clip, false, 0);
	CHECK(session.willClipContinuePlayingAtEnd(
	    notes.world.stack(notes.memory)->addTimelineCounter(notes.transpose_clip)));
	while (!notes.world.synth_clip->soloingInSessionMode) {
		playTicks(1, 441);
	}
	CHECK_FALSE(notes.world.song->isClipActive(notes.midi_clip));
	const int32_t pos = notes.transpose_clip->getLivePos();
	CHECK(pos > 0);
	playTicks(4, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
	session.soloClipAction(notes.world.synth_clip, false, 0);
	while (notes.world.synth_clip->soloingInSessionMode) {
		playTicks(1, 441);
	}
	CHECK(notes.world.song->isClipActive(notes.midi_clip));
	LONGS_EQUAL(67, LongTransposeNote::shifted60());
}

TEST(StartedTransposeNoteTests, AStoppedTransposeClipStaysStoppedUnderSolo) {
	notes.transpose_clip->activeIfNoSolo = false;
	Playing playing(notes);
	session.soloClipAction(notes.world.synth_clip, true, 0);
	playTicks(4, 441);
	STRCMP_EQUAL("60 ", notes.playing(notes.synth).c_str());
	// But can be started and stopped
	session.toggleClipStatus(notes.transpose_clip, nullptr, true, 0);
	playTicks(96, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
	session.toggleClipStatus(notes.transpose_clip, nullptr, true, 0);
	LONGS_EQUAL(60, LongTransposeNote::shifted60());
}

// As launching the soloed clip's section does
TEST(StartedTransposeNoteTests, TurningSoloIntoPlayingKeepsTheShift) {
	Playing playing(notes);
	session.soloClipAction(notes.world.synth_clip, true, 0);
	notes.world.song->turnSoloingIntoJustPlaying();
	playTicks(4, 441);
	STRCMP_EQUAL("67 ", notes.playing(notes.synth).c_str());
	CHECK_FALSE(notes.midi_clip->activeIfNoSolo);
}

// Two clips of the transpose track can't both play
TEST(StartedTransposeNoteTests, SoloingAnotherTransposeClipStopsThisOne) {
	InstrumentClip* other = notes.world.addMidiClip();
	other->setNonAudioInstrument(static_cast<MIDIInstrument*>(notes.transpose), notes.world.song);
	other->output = notes.transpose;
	other->activeIfNoSolo = false;
	Playing playing(notes);
	playTicks(50, 441);
	session.soloClipAction(other, true, 0);
	CHECK_FALSE(notes.world.song->isClipActive(notes.transpose_clip));
	LONGS_EQUAL(60, LongTransposeNote::shifted60());
	session.soloClipAction(other, true, 0);
	CHECK(notes.world.song->isClipActive(notes.transpose_clip));
	LONGS_EQUAL(67, LongTransposeNote::shifted60());
}

TEST(StartedTransposeNoteTests, SoloingAnArrangerTrackKeepsTheShift) {
	notes.placeInArranger();
	Song& song = *notes.world.song;
	notes.synth->soloingInArrangementMode = true;
	song.reassessWhetherAnyOutputsSoloingInArrangement();
	CHECK(song.isOutputActiveInArrangement(notes.transpose));
	CHECK_FALSE(song.isOutputActiveInArrangement(notes.midi));
	notes.transpose->mutedInArrangementMode = true;
	CHECK_FALSE(song.isOutputActiveInArrangement(notes.transpose));
}

TEST(StartedTransposeNoteTests, ExportingClipStemsLeavesTheTransposeClipOn) {
	const int32_t clips = stemExport.disarmAllClipsForStemExport();
	CHECK(notes.transpose_clip->activeIfNoSolo);
	CHECK_FALSE(notes.transpose_clip->exportStem);
	CHECK_FALSE(notes.world.synth_clip->activeIfNoSolo);
	CHECK_FALSE(notes.midi_clip->activeIfNoSolo);
	stemExport.restoreAllClipMutes(clips);
	CHECK(notes.transpose_clip->activeIfNoSolo);
	CHECK(notes.midi_clip->activeIfNoSolo);

	notes.transpose_clip->activeIfNoSolo = false;
	stemExport.restoreAllClipMutes(stemExport.disarmAllClipsForStemExport());
	CHECK_FALSE(notes.transpose_clip->activeIfNoSolo);
}

TEST(TransposeTrackTests, TheMenuSetsOnlyTheClipsTrack) {
	deluge::gui::menu_item::midi::FollowTranspose menu{deluge::l10n::String::STRING_FOR_FOLLOW_TRANSPOSE};
	notes.world.song->setCurrentClip(notes.midi_clip);
	CHECK(menu.isRelevant(nullptr, 0));
	menu.readCurrentValue();
	LONGS_EQUAL(static_cast<int32_t>(kScale), menu.getValue());
	menu.setValue(kVoiceLead);
	menu.writeCurrentValue();
	CHECK(notes.midi->transposeMode() == kVoiceLead);
	CHECK(notes.synth->transposeMode() == kScale);
	CHECK(MIDITranspose::startingMode == kScale);
	LONGS_EQUAL(kNumTransposeModes, menu.size());

	for (InstrumentClip* clip : {notes.transpose_clip, notes.world.kit_clip}) {
		notes.world.song->setCurrentClip(clip);
		CHECK_FALSE(menu.isRelevant(nullptr, 0));
	}
	notes.world.song->setCurrentClip(nullptr);
}
