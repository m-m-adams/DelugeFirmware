#include "CppUTest/TestHarness.h"
#include "model/instrument/midi_cc_shortcuts.h"

TEST_GROUP(MIDICCShortcutsTests) {
	MIDICCShortcuts shortcuts;
};

// The name of a parameter puts the CC on the pad with that parameter's label: cutoff is column 8, top row.
TEST(MIDICCShortcutsTests, NamedParameterTakesItsLabelledPad) {
	CHECK(shortcuts.isEmpty());
	CHECK(shortcuts.set("lpfFrequency", 74));
	CHECK_FALSE(shortcuts.isEmpty());
	CHECK_EQUAL(74, shortcuts.getCC(8, 7));
	CHECK_EQUAL(CC_NUMBER_NONE, shortcuts.getCC(8, 6));
	shortcuts.clear();
	CHECK(shortcuts.isEmpty());
	CHECK_EQUAL(CC_NUMBER_NONE, shortcuts.getCC(8, 7));
}

// A hand-edited file can hold anything; what can't be used is refused and leaves the pads alone. The velocity pad opens
// the velocity editor, so it isn't assignable.
TEST(MIDICCShortcutsTests, RefusesUnknownNamesAndNumbers) {
	CHECK_FALSE(shortcuts.set("cutoff", 74));
	CHECK_FALSE(shortcuts.set("", 74));
	CHECK_FALSE(shortcuts.set("spreadVelocity", 74));
	CHECK_FALSE(shortcuts.set("lpfFrequency", -1));
	CHECK_FALSE(shortcuts.set("lpfFrequency", 120));
	CHECK(shortcuts.isEmpty());
	CHECK(shortcuts.set("lpfFrequency", 0));
	CHECK(shortcuts.set("lpfFrequency", 119));
}

// Clips hold the mod wheel as the Y axis, but files keep saying CC 1.
TEST(MIDICCShortcutsTests, ModWheelIsTheYAxisInClips) {
	CHECK(shortcuts.set("lfo1Rate", 1));
	CHECK_EQUAL(CC_NUMBER_Y_AXIS, shortcuts.getCC(12, 0));
	CHECK_EQUAL(1, shortcuts.getAssignedCC(12, 0));
}

TEST(MIDICCShortcutsTests, ExpressionKeepsItsPads) {
	CHECK_EQUAL(CC_NUMBER_PITCH_BEND, shortcuts.getCC(14, 7));
	CHECK_EQUAL(CC_NUMBER_AFTERTOUCH, shortcuts.getCC(15, 0));
	CHECK_EQUAL(CC_NUMBER_Y_AXIS, shortcuts.getCC(15, 7));
}

// Saving writes each pad under its name and loading looks that name up, so every name must lead back to its own pad.
TEST(MIDICCShortcutsTests, EveryPadNameLeadsBackToItsPad) {
	int32_t numPads = 0;
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			char const* name = MIDICCShortcuts::getPadName(x, y);
			if (name != nullptr) {
				shortcuts.clear();
				CHECK(shortcuts.set(name, 74));
				CHECK_EQUAL(74, shortcuts.getAssignedCC(x, y));
				numPads++;
			}
		}
	}
	CHECK(numPads > 40);
}

using ModKnobs = std::array<int8_t, kNumModButtons * kNumPhysicalModKnobs>;

// Loading a definition file gives each empty gold knob the CC of the parameter it has on a synth: cutoff and resonance
// are knobs 3 and 2. A knob the user set keeps its CC, and one whose parameter has no shortcut stays empty.
TEST(MIDICCShortcutsTests, FillsOnlyEmptyKnobs) {
	ModKnobs knobs;
	knobs.fill(CC_NUMBER_NONE);
	knobs[2] = 20;
	shortcuts.set("lpfFrequency", 74);
	shortcuts.set("lpfResonance", 71);
	shortcuts.applyToModKnobs(knobs, MIDICCShortcuts{});
	CHECK_EQUAL(74, knobs[3]);
	CHECK_EQUAL(20, knobs[2]);
	CHECK_EQUAL(CC_NUMBER_NONE, knobs[0]);
}

// Loading another synth's file moves the knobs the last file set to the new CCs, or empties them if it has none there.
// Otherwise the cutoff knob would keep sending the last synth's cutoff CC.
TEST(MIDICCShortcutsTests, ReplacesKnobsThePreviousFileSet) {
	ModKnobs knobs;
	knobs.fill(CC_NUMBER_NONE);
	MIDICCShortcuts previous;
	previous.set("lpfFrequency", 74);
	previous.set("lpfResonance", 71);
	previous.applyToModKnobs(knobs, MIDICCShortcuts{});
	shortcuts.set("lpfFrequency", 19);
	shortcuts.applyToModKnobs(knobs, previous);
	CHECK_EQUAL(19, knobs[3]);
	CHECK_EQUAL(CC_NUMBER_NONE, knobs[2]);
}

// Every parameter a knob takes must be the name of a pad: with a CC on every pad only the two knobs whose parameters
// have no pad, sidechain level and vibrato, stay empty.
TEST(MIDICCShortcutsTests, EveryKnobWithAPadGetsItsCC) {
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			char const* name = MIDICCShortcuts::getPadName(x, y);
			if (name != nullptr) {
				shortcuts.set(name, 74);
			}
		}
	}
	ModKnobs knobs;
	knobs.fill(CC_NUMBER_NONE);
	shortcuts.applyToModKnobs(knobs, MIDICCShortcuts{});
	for (size_t knob = 0; knob < knobs.size(); knob++) {
		CHECK_EQUAL(knob == 9 || knob == 10 ? CC_NUMBER_NONE : 74, knobs[knob]);
	}
}
