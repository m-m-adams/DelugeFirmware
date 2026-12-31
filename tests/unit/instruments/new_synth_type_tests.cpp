// What a new synth of each type in the Shift + Synth list starts with (Sound::setupAsNewSynthType()). Not the DX7,
// whose engine isn't built for the tests.

#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound_instrument.h"
#include "util/functions.h"
#include <array>

namespace params = deluge::modulation::params;
using deluge::SoundTemplate;
using deluge::modulation::EnvelopeMode;

namespace {
bool hasCable(ParamManagerForTimeline& manager, PatchSource source, int32_t p) {
	ParamDescriptor destination;
	destination.setToHaveParamOnly(p);
	return manager.getPatchCableSet()->getPatchCableIndex(source, destination) != 255;
}

void check(Song* song, SynthMode mode, SoundTemplate sound_template, EnvelopeMode envelope) {
	SoundInstrument sound;
	ParamManagerForTimeline manager;
	CHECK(manager.setupWithPatching() == Error::NONE);
	Sound::initParams(&manager);
	sound.setupAsNewSynthType(mode, sound_template, song, &manager);

	CHECK(sound.synthMode == mode);
	CHECK(sound.envelopeConfig[0].mode == envelope);
	CHECK_EQUAL(envelope != EnvelopeMode::MPE, hasCable(manager, PatchSource::AFTERTOUCH, params::LOCAL_VOLUME));
	const bool modulators = mode != SynthMode::SUBTRACTIVE;
	CHECK_EQUAL(modulators, hasCable(manager, PatchSource::Y, params::LOCAL_MODULATOR_0_VOLUME));
	CHECK_EQUAL(!modulators, hasCable(manager, PatchSource::Y, params::LOCAL_LPF_FREQ));
	// The physical mode's velocity cables, and its resonators at full level
	const bool physical = mode == SynthMode::PHYSICAL;
	for (int32_t p :
	     {params::LOCAL_OSC_A_PHASE_WIDTH, params::LOCAL_OSC_B_PHASE_WIDTH, params::LOCAL_OSC_A_WAVE_INDEX}) {
		CHECK_EQUAL(physical, hasCable(manager, PatchSource::VELOCITY, p));
	}
	CHECK_EQUAL(physical ? std::numeric_limits<int32_t>::max() : std::numeric_limits<int32_t>::min(),
	            manager.getPatchedValueForRender(params::LOCAL_MODULATOR_0_VOLUME));
}
} // namespace

TEST_GROUP(NewSynthTypeTests){};

TEST(NewSynthTypeTests, EachTypeGetsItsModeCablesAndTemplate) {
	Instruments world;
	for (SynthMode mode : {SynthMode::SUBTRACTIVE, SynthMode::FM, SynthMode::VIRTUAL_ANALOG, SynthMode::PHYSICAL}) {
		check(world.song, mode, SoundTemplate::ADSR, EnvelopeMode::ADSR);
		check(world.song, mode, SoundTemplate::DRUM, EnvelopeMode::AHD);
		check(world.song, mode, SoundTemplate::MPE, EnvelopeMode::MPE);
	}
}

// The DX7 mode plays source 0 alone: source 1, the noise and oscillator sync are off whatever their params say, as
// after switching a sound that used them. The mode is set directly, as the DX engine isn't built for the tests.
TEST(NewSynthTypeTests, TheDx7ModePlaysNoOtherSource) {
	Instruments world;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	for (int32_t p : {params::LOCAL_OSC_A_VOLUME, params::LOCAL_OSC_B_VOLUME, params::LOCAL_NOISE_VOLUME}) {
		manager.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(std::numeric_limits<int32_t>::max());
	}
	world.synth->oscillatorSync = true;
	for (const bool dx7 : {false, true}) {
		world.synth->synthMode = dx7 ? SynthMode::DX7 : SynthMode::SUBTRACTIVE;
		CHECK_TRUE(world.synth->isSourceActiveEver(0, &manager));
		CHECK_EQUAL(!dx7, world.synth->isSourceActiveEver(1, &manager));
		CHECK_EQUAL(!dx7, world.synth->isSourceActiveCurrently(1, &manager));
		CHECK_EQUAL(!dx7, world.synth->isNoiseActiveEver(&manager));
		CHECK_EQUAL(!dx7, world.synth->renderingOscillatorSyncEver(&manager));
	}
	world.synth->synthMode = SynthMode::SUBTRACTIVE;
}

// A mode's name in a file reads back as that mode.
TEST(NewSynthTypeTests, EachModesFileNameReadsBack) {
	for (int32_t mode = 0; mode < kNumSynthModes; mode++) {
		CHECK(stringToSynthMode(synthModeToString(static_cast<SynthMode>(mode))) == static_cast<SynthMode>(mode));
	}
}
