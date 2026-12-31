// What a new synth of each type in the Shift + Synth list starts with (Sound::setupAsNewSynthType()). Not the DX7,
// whose engine isn't built for the tests.

#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound_instrument.h"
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
	sound.setupAsNewSynthType({.mode = mode}, sound_template, song, &manager);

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
