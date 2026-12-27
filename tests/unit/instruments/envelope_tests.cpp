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

float render(Envelope& envelope, const EnvelopeConfig& config, const Rates& rates) {
	int32_t value = envelope.render(kBlock, rates.attack, rates.decay, 0, rates.release, config);
	return static_cast<float>((static_cast<double>(value) + 2147483648.0) / 4294967296.0);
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
	     {std::pair{EnvelopeSpeed::SHORT, 0.1f}, {EnvelopeSpeed::MEDIUM, 1.f}, {EnvelopeSpeed::LONG, 4.f}}) {
		for (int32_t curve : {-50, -20, 0, 10, 32, 41, 50}) {
			const float expected = classic * times;
			DOUBLES_EQUAL(expected, samplesToFall30dB(makeConfig(EnvelopeMode::AHD, speed, curve), rates),
			              expected * 0.01f + 2 * kBlock);
		}
	}
}

// The rate the release knob gives at 50. The slowest Long one still falls 30 dB in about a minute, and Short's suits a
// drum
TEST(EnvelopeTests, LongestReleases) {
	auto seconds = [](EnvelopeSpeed speed) {
		return samplesToFall30dB(makeConfig(EnvelopeMode::AHD, speed, EnvelopeShape::kClassicCurve), {.release = 7})
		       / 44100.0;
	};
	DOUBLES_EQUAL(1.6, seconds(EnvelopeSpeed::SHORT), 0.1);
	DOUBLES_EQUAL(16.4, seconds(EnvelopeSpeed::MEDIUM), 0.2);
	DOUBLES_EQUAL(65.4, seconds(EnvelopeSpeed::LONG), 1.0);
}

TEST(EnvelopeTests, OverflowingRateFinishesTheStage) {
	const auto config = makeConfig(EnvelopeMode::ADSR, EnvelopeSpeed::SHORT, EnvelopeShape::kClassicCurve);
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
	synth.envelopeConfig[1] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::SHORT, 40);
	synth.envelopeConfig[2] = makeConfig(EnvelopeMode::ADSR, EnvelopeSpeed::LONG, 32);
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
