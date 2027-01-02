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
