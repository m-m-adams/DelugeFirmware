// Every note a synth, MIDI or CV track switches on is switched off, with its arp on or off.
#include "CppUTest/TestHarness.h"
#include "played_notes.h"

TEST_GROUP(TrackNoteOffTests) {
	PlayedNotes notes;
};

TEST(TrackNoteOffTests, AMidiNoteIsSwitchedOff) {
	notes.on(notes.midi, 60);
	notes.off(notes.midi, 60);
	STRCMP_EQUAL("+60 -60 ", notes.sent.take().c_str());
}

// Receivers which count note-ons would hold it forever otherwise
TEST(TrackNoteOffTests, AMidiNotePlayedAgainIsSwitchedOffFirst) {
	notes.on(notes.midi, 60);
	notes.on(notes.midi, 60);
	notes.off(notes.midi, 60);
	STRCMP_EQUAL("+60 -60 +60 -60 ", notes.sent.take().c_str());
}

TEST(TrackNoteOffTests, AnArpsNotesAreSwitchedOff) {
	for (MelodicInstrument* track : notes.tracks()) {
		notes.setArp(track, true);
		for (int32_t note : {60, 64, 67}) {
			notes.on(track, note);
		}
		notes.steps(track, 32);
		for (int32_t note : {64, 60, 67}) {
			notes.off(track, note);
		}
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
	CHECK(notes.voices().empty());
}

TEST(TrackNoteOffTests, GlidingArpNotesAreSwitchedOff) {
	for (MelodicInstrument* track : notes.tracks()) {
		notes.setArp(track, true);
		PlayedNotes::arpOf(track).glideProbability = 0xFFFFFFFF;
		for (int32_t note : {60, 64, 67}) {
			notes.on(track, note);
		}
		notes.steps(track, 31);
		for (int32_t note : {60, 64, 67}) {
			notes.off(track, note);
		}
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
	CHECK(notes.voices().empty());
}

// The held note is handed back to be played plain, at the pitch the arp last played it
TEST(TrackNoteOffTests, ANoteHeldThroughItsArpBeingSwitchedOffIsSwitchedOff) {
	for (MelodicInstrument* track : notes.tracks()) {
		notes.setArp(track, true);
		notes.on(track, 60);
		notes.steps(track, 1); // Now an octave up
		notes.setArp(track, false);
		notes.steps(track, 1);
		STRCMP_EQUAL("72 ", notes.playing(track).c_str());
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
	CHECK(notes.voices().empty());
}

TEST(TrackNoteOffTests, AMonophonicTrackFallsBackToTheNoteStillHeld) {
	for (PolyphonyMode mode : {PolyphonyMode::MONO, PolyphonyMode::LEGATO}) {
		notes.synth->polyphonic = mode;
		for (MelodicInstrument* track : {static_cast<MelodicInstrument*>(notes.synth), notes.cv}) {
			notes.on(track, 60);
			notes.on(track, 64);
			STRCMP_EQUAL("64 ", notes.playing(track).c_str());
			notes.off(track, 64);
			STRCMP_EQUAL("60 ", notes.playing(track).c_str());
			notes.off(track, 60);
			STRCMP_EQUAL("", notes.playing(track).c_str());
		}
	}
}

TEST(TrackNoteOffTests, AShiftedNoteReleasesItsPlayedPitch) {
	for (MelodicInstrument* track : notes.tracks()) {
		notes.on(track, 60);
		notes.playAs(track, 60, 62);
		STRCMP_EQUAL("62 ", notes.playing(track).c_str());
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
}

TEST(TrackNoteOffTests, TwoNotesOnOnePitchReleaseOnce) {
	for (MelodicInstrument* track : {notes.midi, static_cast<MelodicInstrument*>(notes.synth)}) {
		notes.on(track, 60);
		notes.playAs(track, 60, 64);
		notes.sent.take();
		notes.on(track, 64);
		if (track == notes.midi) {
			STRCMP_EQUAL("-64 +64 ", notes.sent.take().c_str());
		}
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.sent.take().c_str());
		CHECK(!notes.playing(track).empty());
		notes.off(track, 64);
		STRCMP_EQUAL("", notes.playing(track).c_str());
	}
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
}

TEST(TrackNoteOffTests, FallbackReturnsToThePlayedPitch) {
	for (PolyphonyMode mode : {PolyphonyMode::MONO, PolyphonyMode::LEGATO}) {
		notes.synth->polyphonic = mode;
		for (MelodicInstrument* track : {static_cast<MelodicInstrument*>(notes.synth), notes.cv}) {
			notes.on(track, 60);
			notes.playAs(track, 60, 62);
			notes.on(track, 67);
			STRCMP_EQUAL("67 ", notes.playing(track).c_str());
			notes.off(track, 67);
			STRCMP_EQUAL("62 ", notes.playing(track).c_str());
			notes.off(track, 60);
			STRCMP_EQUAL("", notes.playing(track).c_str());
		}
	}
}

TEST(TrackNoteOffTests, NoteIsOnSeesAShiftedNote) {
	notes.on(notes.synth, 60);
	notes.playAs(notes.synth, 60, 62);
	CHECK(notes.synth->noteIsOn(60, false));
	CHECK(!notes.synth->noteIsOn(62, false));
}

// The next step asks for the pitch that the last one was shifted to, and isn't playing it yet
TEST(TrackNoteOffTests, ANewEntryDoesNotHoldBackAnOff) {
	for (MelodicInstrument* track : notes.tracks()) {
		notes.setArp(track, true);
		notes.arpOf(track).numOctaves = 1;
		notes.on(track, 60);
		notes.on(track, 62);
		notes.steps(track, 1);
		const int32_t note = track->arpeggiator.sounding.begin()->source;
		notes.playAs(track, note, 122 - note);
		notes.sent.take();
		notes.steps(track, 1);
		const std::string next = std::to_string(122 - note);
		if (track == notes.midi) {
			STRCMP_EQUAL(("-" + next + " +" + next + " ").c_str(), notes.sent.take().c_str());
		}
		STRCMP_EQUAL((next + " ").c_str(), notes.playing(track).c_str());
	}
}

// The arp's first step plays a note that's still sounding from before
TEST(TrackNoteOffTests, ANoteHeldThroughItsArpBeingSwitchedOnIsSwitchedOff) {
	notes.on(notes.midi, 60);
	notes.setArp(notes.midi, true);
	notes.steps(notes.midi);
	STRCMP_EQUAL("+60 -60 +60 ", notes.sent.take().c_str());
	notes.off(notes.midi, 60);
	STRCMP_EQUAL("", notes.sent.unpaired().c_str());
}

// The Randomizer can skip a note that's then held
TEST(TrackNoteOffTests, AHeldNoteThatIsNotSoundingHasNoAftertouch) {
	notes.synth->outputMidiChannel = 0;
	for (MelodicInstrument* track : {notes.midi, static_cast<MelodicInstrument*>(notes.synth)}) {
		auto aftertouch = [&](int32_t note) {
			track->polyphonicExpressionEventOnChannelOrNote(1 << 30, 2, note, MIDICharacteristic::NOTE);
			return notes.sent.take();
		};
		// A synth's comes from its parameter
		auto set_probability = [&](uint32_t probability) {
			notes.arpOf(track).noteProbability = probability;
			if (track == notes.synth) {
				notes.synth->getActiveClip()
				    ->paramManager.getUnpatchedParamSet()
				    ->params[deluge::modulation::params::UNPATCHED_NOTE_PROBABILITY]
				    .setCurrentValueBasicForSetup(static_cast<int32_t>(probability - 0x80000000U));
			}
		};
		set_probability(0);
		notes.on(track, 60);
		set_probability(0xFFFFFFFF);
		notes.on(track, 62);
		STRCMP_EQUAL("+62 ", notes.sent.take().c_str());
		STRCMP_EQUAL("~62 ", aftertouch(62).c_str());
		notes.off(track, 62);
		STRCMP_EQUAL("-62 ", notes.sent.take().c_str());
		STRCMP_EQUAL("", aftertouch(60).c_str());
		notes.off(track, 60);
		STRCMP_EQUAL("", notes.sent.take().c_str());
	}
}
