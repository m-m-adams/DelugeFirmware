// Envelopes rendered as a voice renders them, with a config like a sound's: how long each speed's stages take, whatever
// the curve, and an AHD envelope looping.
#include "instruments.h"
#include "model/voice/voice.h"
#include "modulation/envelope.h"
#include "modulation/envelope_curve.h"
#include "song_files.h"
#include "util/functions.h"
#include <cmath>
#include <limits>
#include <string>
#include <vector>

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

EnvelopeConfig makeConfig(EnvelopeMode mode, EnvelopeSpeed speed, int32_t curve, int32_t loop = 0) {
	EnvelopeConfig config{.mode = mode, .loop = static_cast<int8_t>(loop)};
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

// The highest level in each time round an envelope takes, until it's finished or `max_loops` are done
std::vector<float> peaks(Envelope& envelope, const EnvelopeConfig& config, const Rates& rates, size_t max_loops) {
	envelope.noteOn(rates.attack > Envelope::kNoAttackRate, 0, config.mode);
	std::vector<float> result;
	EnvelopeStage last = EnvelopeStage::OFF;
	while (true) {
		float level = render(envelope, config, rates);
		if (envelope.state == EnvelopeStage::OFF) {
			return result;
		}
		if (envelope.state < last) { // back to the start
			if (result.size() == max_loops) {
				return result;
			}
			result.push_back(level);
		}
		result.back() = std::max(result.back(), level);
		last = envelope.state;
	}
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

TEST(EnvelopeTests, WithoutLoopAHDPlaysOnce) {
	Envelope envelope;
	auto levels = peaks(envelope, makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::MEDIUM, 32), {}, 10);
	LONGS_EQUAL(1, levels.size());
}

TEST(EnvelopeTests, OnlyAHDLoops) {
	Envelope envelope;
	auto levels = peaks(envelope, makeConfig(EnvelopeMode::ADSR, EnvelopeSpeed::MEDIUM, 32, 50), {}, 10);
	LONGS_EQUAL(1, levels.size());
}

TEST(EnvelopeTests, FullLoopKeepsItsLevel) {
	for (uint32_t attack : {kInstant, 5000U}) {
		Envelope envelope;
		auto levels =
		    peaks(envelope, makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::MEDIUM, 32, 50), {.attack = attack}, 500);
		LONGS_EQUAL(500, levels.size());
		for (float level : levels) {
			DOUBLES_EQUAL(1.0, level, 1e-6);
		}
	}
}

TEST(EnvelopeTests, PartialLoopGetsQuieterThenEnds) {
	Envelope envelope;
	auto levels = peaks(envelope, makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::MEDIUM, 32, 25), {}, 100);
	LONGS_EQUAL(13, levels.size()); // 1 down to 2^-12
	for (size_t i = 0; i < levels.size(); i++) {
		DOUBLES_EQUAL(1.0, levels[i] / std::exp2(-static_cast<float>(i)), 1e-3);
	}
	// The next note starts at full level again
	levels = peaks(envelope, makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::MEDIUM, 32), {}, 1);
	DOUBLES_EQUAL(1.0, levels.at(0), 1e-6);
}

TEST_GROUP(EnvelopeSoundTests) {
	Instruments instruments;
	SoundInstrument& synth = *instruments.synth;
	ParamManagerForTimeline& params_ = instruments.synth_clip->paramManager;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};

	void teardown() override {
		synth.killAllVoices();
		AudioEngine::VoicePool::get().clear();
	}

	ModelStackWithSoundFlags* stack() {
		return instruments.stack(memory)
		    ->addTimelineCounter(instruments.synth_clip)
		    ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
		    ->addSoundFlags();
	}
	void renderBlock() {
		std::array<StereoSample, kBlock> output{};
		std::array<int32_t, kBlock> reverb{};
		synth.render(stack(), output, reverb.data(), 0);
		AudioEngine::audioSampleTimer += kBlock;
	}
	void startNote() {
		AudioEngine::cpuDireness = 0;
		synth.envelopeConfig[0] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::SHORT, 32);
		auto set = [&](int32_t p, int32_t knob) {
			params_.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(getParamFromUserValue(p, knob));
		};
		set(params::LOCAL_ENV_0_ATTACK, 0);
		set(params::LOCAL_ENV_0_DECAY, 0);
		set(params::LOCAL_ENV_0_RELEASE, 10);
		synth.setupPatchingForAllParamManagers(instruments.song);
		synth.patcher.performInitialPatching(synth, params_);
		std::array<int16_t, kNumExpressionDimensions> mpe{};
		synth.noteOnPostArpeggiator(stack(), 57, 57, 100, mpe.data(), 0, 0, 0);
	}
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
	// About how long the envelope takes: 0.65 s of decay, 10 times as fast
	static constexpr int32_t kOnceBlocks = 44100 * 65 / 1000 / kBlock;
};

// The voice's length is up to envelope 1, whatever the others do
TEST(EnvelopeSoundTests, VoiceEndsWithEnvelope1WhileOthersLoop) {
	synth.envelopeConfig[1] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::SHORT, 32, EnvelopeConfig::kMaxLoop);
	startNote();
	renderBlock();
	renderBlock();
	CHECK_TRUE(synth.hasActiveVoices());
	CHECK_FALSE(synth.allowNoteTails(stack()));
	for (int32_t i = 0; i < 2 * kOnceBlocks; i++) {
		renderBlock();
	}
	CHECK_FALSE(synth.hasActiveVoices());
}

TEST(EnvelopeSoundTests, LoopsCarryOnPastNoteOff) {
	startNote();
	Voice& voice = *synth.voices().front();
	constexpr int32_t kLimit = 100;
	auto timesRoundAfterNoteOff = [&](int32_t e, int32_t loop) {
		synth.envelopeConfig[e] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::MEDIUM, 32, loop);
		Envelope& envelope = voice.envelopes[e];
		envelope.noteOn(true, 0, EnvelopeMode::AHD);
		envelope.noteOff(e, &synth, &params_, &voice);
		int32_t times = 1;
		EnvelopeStage last = envelope.state;
		while (envelope.state != EnvelopeStage::OFF && times < kLimit) {
			render(envelope, synth.envelopeConfig[e], {});
			times += envelope.state < last;
			last = envelope.state;
		}
		return times;
	};
	for (int32_t e = 1; e < kNumEnvelopes; e++) {
		LONGS_EQUAL(1, timesRoundAfterNoteOff(e, 0));
		LONGS_EQUAL(13, timesRoundAfterNoteOff(e, 25)); // 1 down to 2^-12
		LONGS_EQUAL(kLimit, timesRoundAfterNoteOff(e, EnvelopeConfig::kMaxLoop));
	}
}

// Even if a file says it does
TEST(EnvelopeSoundTests, Envelope1DoesntLoadALoop) {
	synth.envelopeConfig[0] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::SHORT, 32, 50);
	const auto read = saveAndLoad();
	CHECK(read[0].speed == EnvelopeSpeed::SHORT);
	LONGS_EQUAL(0, read[0].loop);
}

TEST(EnvelopeSoundTests, SpeedAndLoopLoadBackAsSaved) {
	synth.envelopeConfig[1] = makeConfig(EnvelopeMode::AHD, EnvelopeSpeed::SHORT, 40, 17);
	synth.envelopeConfig[2] = makeConfig(EnvelopeMode::ADSR, EnvelopeSpeed::LONG, 32);
	const auto read = saveAndLoad();

	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		const EnvelopeConfig& saved = synth.envelopeConfig[e];
		CHECK(saved.speed == read[e].speed);
		LONGS_EQUAL(saved.loop, read[e].loop);
		LONGS_EQUAL(saved.curve, read[e].curve);
		DOUBLES_EQUAL(saved.rateScale, read[e].rateScale, 0.0);
		DOUBLES_EQUAL(saved.fallRateScale, read[e].fallRateScale, 0.0);
	}
}

// Sounds that don't use them save as they did before
TEST(EnvelopeSoundTests, DefaultsArentSaved) {
	synth.envelopeConfig[0].mode = EnvelopeMode::AHD;
	const std::string text = save(*instruments.song);
	CHECK(text.find("envelope1Settings") != std::string::npos);
	const std::string settings = text.substr(text.find("envelope1Settings"), 80);
	CHECK(settings.find("speed") == std::string::npos);
	CHECK(settings.find("loop") == std::string::npos);
}
