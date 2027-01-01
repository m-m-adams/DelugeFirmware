// Envelopes rendered as a voice renders them, with a config like a sound's: how long each speed's stages take, whatever
// the curve.
#include "instruments.h"
#include "modulation/envelope.h"
#include "modulation/envelope_curve.h"
#include "song_files.h"
#include "util/functions.h"
#include <limits>
#include <string>
#include <utility>

namespace {
using deluge::modulation::EnvelopeConfig;
using deluge::modulation::EnvelopeMode;
using deluge::modulation::EnvelopeShape;
using deluge::modulation::EnvelopeSpeed;

constexpr int32_t kBlock = 32;
constexpr float kMinus30dB = 0.0316228f;
constexpr uint32_t kInstant = 262144; // the attack rate with the knob at 0

struct Rates {
	uint32_t attack{kInstant};
	uint32_t decay{1 << 20}; // AHD's hold: over in a block
	uint32_t release{2000};  // AHD's decay
};

EnvelopeConfig makeConfig(EnvelopeMode mode, EnvelopeSpeed speed, int32_t curve) {
	EnvelopeConfig config{.mode = mode};
	config.setCurve(curve);
	config.setSpeed(speed);
	return config;
}

float toLevel(int32_t value) {
	return static_cast<float>((static_cast<double>(value) + 2147483648.0) / 4294967296.0);
}

float render(Envelope& envelope, const EnvelopeConfig& config, const Rates& rates) {
	return toLevel(envelope.render(kBlock, rates.attack, rates.decay, 0, rates.release, config));
}

// How many samples a decay from full takes to fall 30 dB
int32_t samplesToFall30dB(const EnvelopeConfig& config, const Rates& rates) {
	Envelope envelope;
	envelope.noteOn(true, 0, config.mode);
	int32_t samples = 0;
	while (render(envelope, config, rates) > kMinus30dB) {
		samples += kBlock;
	}
	return samples;
}

} // namespace

TEST_GROUP(EnvelopeTests){};

TEST(EnvelopeTests, EverySpeedFalls30dBAtTheClassicTimeWhateverTheCurve) {
	const Rates rates{.release = 100}; // a 1.9 s stage
	const auto classic = static_cast<float>(
	    samplesToFall30dB(makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::MEDIUM, EnvelopeShape::kClassicCurve), rates));
	for (auto [speed, times] :
	     {std::pair{EnvelopeSpeed::FAST, 0.1f}, {EnvelopeSpeed::MEDIUM, 1.f}, {EnvelopeSpeed::SLOW, 4.f}}) {
		for (int32_t curve : {-50, -20, 0, 10, 32, 41, 50}) {
			const float expected = classic * times;
			DOUBLES_EQUAL(expected, samplesToFall30dB(makeConfig(EnvelopeMode::AHD, speed, curve), rates),
			              expected * 0.01f + 2 * kBlock);
		}
	}
}

// A held AR note gliding up to its level
TEST(EnvelopeTests, GlidesTakeTheClassicTimeWhateverTheCurve) {
	auto samplesToWithin30dB = [](EnvelopeSpeed speed, int32_t curve) {
		const auto config = makeConfig(EnvelopeMode::AR, speed, curve);
		constexpr int32_t kFull = std::numeric_limits<int32_t>::max();
		Envelope envelope;
		envelope.noteOn(false, kFull, config.mode);
		int32_t samples = 0;
		while (toLevel(envelope.render(kBlock, 100, 100, kFull, 100, config)) < 1.f - kMinus30dB) {
			samples += kBlock;
		}
		return samples;
	};
	const auto classic = static_cast<float>(samplesToWithin30dB(EnvelopeSpeed::MEDIUM, EnvelopeShape::kClassicCurve));
	for (auto [speed, times] :
	     {std::pair{EnvelopeSpeed::FAST, 0.1f}, {EnvelopeSpeed::MEDIUM, 1.f}, {EnvelopeSpeed::SLOW, 4.f}}) {
		for (int32_t curve : {-50, 0, 1, 10, 32, 50}) {
			const float expected = classic * times;
			// A straight line has an end and an exponential doesn't, which puts them a few percent apart
			DOUBLES_EQUAL(expected, samplesToWithin30dB(speed, curve), expected * 0.07f + 2 * kBlock);
		}
	}
}

// Notes with the release at 0 and stolen voices end with this fade, which clicks if it's any shorter
TEST(EnvelopeTests, FastReleaseTakes128SamplesAtEverySpeedAndCurve) {
	for (EnvelopeSpeed speed : {EnvelopeSpeed::FAST, EnvelopeSpeed::MEDIUM, EnvelopeSpeed::SLOW}) {
		for (int32_t curve : {-50, 0, 32, 50}) {
			const auto config = makeConfig(EnvelopeMode::ADSR, speed, curve);
			Envelope envelope;
			envelope.noteOn(true, 0, config.mode);
			render(envelope, config, {});
			envelope.unconditionalRelease(EnvelopeStage::FAST_RELEASE);
			int32_t samples = 0;
			while (envelope.state != EnvelopeStage::OFF) {
				render(envelope, config, {.release = 32703}); // the release rate with the knob at 0
				samples += kBlock;
			}
			LONGS_EQUAL(128, samples);
		}
	}
}

TEST(EnvelopeTests, OverflowingRateFinishesTheStage) {
	const auto config = makeConfig(EnvelopeMode::ADSR, EnvelopeSpeed::FAST, EnvelopeShape::kClassicCurve);
	Envelope envelope;
	envelope.noteOn(false, 0, config.mode);
	render(envelope, config, {.attack = std::numeric_limits<int32_t>::max(), .decay = 100});
	CHECK(envelope.state == EnvelopeStage::DECAY);
}

TEST_GROUP(EnvelopeSoundTests) {
	Instruments instruments;
	SoundInstrument& synth = *instruments.synth;
	// The synth's envelope settings after a save and load
	std::array<EnvelopeConfig, kNumEnvelopes> saveAndLoad() {
		std::string text = save(*instruments.song);
		Song* loaded = load(text);
		std::array<EnvelopeConfig, kNumEnvelopes> read{};
		for (Output* output = loaded->firstOutput; output != nullptr; output = output->next) {
			if (output->type == OutputType::SYNTH) {
				read = static_cast<SoundInstrument*>(output)->envelopeConfig;
			}
		}
		loaded->~Song();
		delugeDealloc(loaded);
		return read;
	}
};

TEST(EnvelopeSoundTests, SpeedLoadsBackAsSaved) {
	synth.envelopeConfig[1] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::FAST, 40);
	synth.envelopeConfig[2] = makeConfig(EnvelopeMode::ADSR, EnvelopeSpeed::SLOW, 32);
	const auto read = saveAndLoad();

	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		const EnvelopeConfig& saved = synth.envelopeConfig[e];
		CHECK(saved.speed == read[e].speed);
		LONGS_EQUAL(saved.curve, read[e].curve);
		DOUBLES_EQUAL(saved.rateScale, read[e].rateScale, 0.0);
		DOUBLES_EQUAL(saved.fallRateScale, read[e].fallRateScale, 0.0);
	}
}

// Sounds that don't use it save as they did before
TEST(EnvelopeSoundTests, DefaultsArentSaved) {
	synth.envelopeConfig[0].mode = EnvelopeMode::AHD;
	const std::string text = save(*instruments.song);
	CHECK(text.find("envelope1Settings") != std::string::npos);
	const std::string settings = text.substr(text.find("envelope1Settings"), 80);
	CHECK(settings.find("speed") == std::string::npos);
}
