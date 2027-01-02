#include "modulation/sounding_notes.h"

#include "CppUTest/TestHarness.h" // Last: its `new` macro breaks the standard headers

namespace {
struct Notes {
	etl::vector<SoundingNote, 4> storage;
	SoundingNotes sounding{storage};
};
} // namespace

TEST_GROUP(SoundingNotesTests){};

TEST(SoundingNotesTests, AStartedNoteHasNotPlayed) {
	Notes notes;
	SoundingNote* note = notes.sounding.start(60, 72);
	POINTERS_EQUAL(note, notes.sounding.find(60));
	LONGS_EQUAL(72, note->pitch);
	LONGS_EQUAL(ARP_NOTE_NONE, note->played);
	CHECK_FALSE(notes.sounding.isPlaying(72));
}

TEST(SoundingNotesTests, EndingANoteHandsBackWhatWasPlayed) {
	Notes notes;
	SoundingNote* note = notes.sounding.start(60, 72);
	note->played = 74;
	note->memberChannel = 3;

	EndedNotes ended;
	notes.sounding.end(ended, [](SoundingNote const& n) { return n.source == 60; });
	LONGS_EQUAL(1, ended.size());
	LONGS_EQUAL(74, ended[0].played);
	LONGS_EQUAL(3, ended[0].memberChannel);
	POINTERS_EQUAL(nullptr, notes.sounding.find(60));
	CHECK_FALSE(notes.sounding.isPlaying(74));
}

TEST(SoundingNotesTests, ASharedPitchPlaysUntilTheLastNoteOnItEnds) {
	Notes notes;
	notes.sounding.start(60, 60)->played = 64;
	notes.sounding.start(62, 62)->played = 64;

	EndedNotes ended;
	notes.sounding.end(ended, [](SoundingNote const& n) { return n.source == 60; });
	CHECK(notes.sounding.isPlaying(64));
	notes.sounding.end(ended, [](SoundingNote const& n) { return n.source == 62; });
	CHECK_FALSE(notes.sounding.isPlaying(64));
}

TEST(SoundingNotesTests, AFullListRefusesANote) {
	Notes notes;
	for (int16_t n = 0; n < 4; n++) {
		CHECK(notes.sounding.start(n, n) != nullptr);
	}
	POINTERS_EQUAL(nullptr, notes.sounding.start(4, 4));
	for (int16_t n = 0; n < 4; n++) {
		CHECK(notes.sounding.find(n) != nullptr);
	}
}

TEST(SoundingNotesTests, APitchIsReleasedOnceNothingPlaysIt) {
	Notes notes;
	for (int16_t source : {60, 61, 62}) {
		notes.sounding.start(source, source)->played = 64;
	}
	auto released = [&](auto matches) {
		EndedNotes ended;
		notes.sounding.end(ended, matches);
		int32_t count = 0;
		notes.sounding.forEachToRelease(ended, [&](SoundingNote const&) { count++; });
		return count;
	};
	LONGS_EQUAL(0, released([](SoundingNote const& note) { return note.source == 61; }));
	LONGS_EQUAL(1, released([](SoundingNote const&) { return true; }));
	notes.sounding.start(60, 60);
	LONGS_EQUAL(0, released([](SoundingNote const&) { return true; }));
}

TEST(SoundingNotesTests, ANoteGlidedFromIsSeparateFromTheSameNoteStartedAgain) {
	Notes notes;
	SoundingNote* glided = notes.sounding.start(60, 60);
	glided->played = 60;
	glided->gliding = true;
	POINTERS_EQUAL(nullptr, notes.sounding.find(60));
	CHECK(notes.sounding.start(60, 60) != glided);
	CHECK(notes.sounding.isPlaying(60));
}

TEST(SoundingNotesTests, NotesThereIsNoRoomToHandBackStayForNextTime) {
	etl::vector<SoundingNote, 16> storage;
	SoundingNotes sounding{storage};
	for (int16_t n = 0; n < 10; n++) {
		sounding.start(n, n);
	}
	EndedNotes ended;
	sounding.end(ended, [](SoundingNote const&) { return true; });
	LONGS_EQUAL(ended.max_size(), ended.size());
	LONGS_EQUAL(10 - ended.max_size(), storage.size());
}
