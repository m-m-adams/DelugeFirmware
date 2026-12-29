#include "dsp/comb/comb_fx.h"
#include "modulation/params/param.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

// The comb mod FX: it's in tune, does nothing at no feedback, glides rather than steps when its frequency or feedback
// moves, renders the same whatever the blocks' sizes, never runs away, and goes to sleep once it has rung out.

// CombFX reads these. trio_fx_spec.cpp has them: the app's table lives with code a spec can't link
extern int32_t paramNeutralValues[deluge::modulation::params::kNumParams];

namespace {

namespace params = deluge::modulation::params;
constexpr int32_t kMost = std::numeric_limits<int32_t>::max();
constexpr int32_t kLeast = std::numeric_limits<int32_t>::min();

/// The mod FX values a comb's rendered with, from its knobs, 0 to 50 as the menu has them.
struct Knobs {
	double frequency = 25;
	double feedback = 25;
	double damping = 0;
	double spread = 25;

	[[nodiscard]] static int32_t word(double knob) {
		return static_cast<int32_t>(std::clamp((knob / 50 - 0.5) * 0x1p32, -0x1p31, 0x1p31 - 1));
	}
	void process(CombFX& fx, std::span<StereoSample> buffer, bool input) const {
		const double rate = 121739 * std::exp2(((frequency / 50) - 0.5) * 16);
		const double depth = 526133494 * 4.0 * (feedback / 50) * (feedback / 50);
		fx.process(buffer, static_cast<int32_t>(std::min<double>(rate, kMost)),
		           static_cast<int32_t>(std::min<double>(depth, kMost)), word(spread), word(damping), input);
	}
};

void setNeutrals() {
	paramNeutralValues[params::GLOBAL_MOD_FX_RATE] = 121739;
	paramNeutralValues[params::GLOBAL_MOD_FX_DEPTH] = 526133494;
}

/// @p n frames of a sine at @p hz, @p level of full scale.
std::vector<StereoSample> sine(std::size_t n, double hz, double level) {
	std::vector<StereoSample> v(n);
	for (std::size_t i = 0; i < n; ++i) {
		const double x = level * std::sin(2 * std::numbers::pi * hz * static_cast<double>(i) / 44100);
		v[i].l = v[i].r = static_cast<int32_t>(x * 0x1p31);
	}
	return v;
}

/// Plays @p sound through a new comb in blocks of @p block.
void play(const Knobs& knobs, std::vector<StereoSample>& sound, std::size_t block) {
	auto fx = std::make_unique<CombFX>();
	for (std::size_t at = 0; at < sound.size(); at += block) {
		knobs.process(*fx, std::span{sound}.subspan(at, std::min(block, sound.size() - at)), true);
	}
}

/// The comb's steady gain, on the left or the right, for a sine at @p hz.
double gainAt(const Knobs& knobs, double hz, bool right = false) {
	std::vector<StereoSample> sound = sine(44100, hz, 0.01);
	play(knobs, sound, 128);
	double peak = 0;
	for (std::size_t i = 33075; i < sound.size(); ++i) {
		peak = std::max(peak, std::abs(static_cast<double>(right ? sound[i].r : sound[i].l)));
	}
	return peak / (0.01 * 0x1p31);
}

/// The biggest third difference in @p sound's left, of full scale: big where a click is, tiny for a low sine.
double roughest(const std::vector<StereoSample>& sound, std::size_t from) {
	double most = 0;
	for (std::size_t i = std::max<std::size_t>(from, 3); i < sound.size(); ++i) {
		const double d = static_cast<double>(sound[i].l) - (3.0 * sound[i - 1].l) + (3.0 * sound[i - 2].l)
		                 - static_cast<double>(sound[i - 3].l);
		most = std::max(most, std::abs(d));
	}
	return most * 0x1p-31;
}

} // namespace

// clang-format off
describe comb_fx("the comb mod FX", ${
	it("peaks at its frequency and its harmonics, and dips between them", _ {
		setNeutrals();
		const Knobs knobs{.frequency = 28, .feedback = 35}; // three whole tones over 440 Hz
		const double hz = 440 * std::sqrt(2.0);
		for (const double harmonic : {1.0, 2.0, 3.0}) {
			const double peak = gainAt(knobs, hz * harmonic);
			expect(peak).to_be_greater_than(gainAt(knobs, hz * harmonic * 1.01));
			expect(peak).to_be_greater_than(gainAt(knobs, hz * harmonic / 1.01));
			expect(peak).to_be_greater_than(8 * gainAt(knobs, hz * (harmonic + 0.5)));
		}
	});

	it("stays in tune when it's damped", _ {
		setNeutrals();
		const Knobs knobs{.frequency = 25, .feedback = 50, .damping = 50};
		const double peak = gainAt(knobs, 440);
		expect(peak).to_be_greater_than(gainAt(knobs, 440 * 1.005));
		expect(peak).to_be_greater_than(gainAt(knobs, 440 / 1.005));
	});

	it("leaves the sound alone at no feedback", _ {
		setNeutrals();
		const std::vector<StereoSample> dry = sine(4096, 300, 0.4);
		std::vector<StereoSample> sound = dry;
		play({.feedback = 0, .damping = 30, .spread = 40}, sound, 128);
		int64_t worst = 0;
		for (std::size_t i = 0; i < dry.size(); ++i) {
			worst = std::max(worst, std::abs(static_cast<int64_t>(sound[i].l) - dry[i].l));
			worst = std::max(worst, std::abs(static_cast<int64_t>(sound[i].r) - dry[i].r));
		}
		expect(worst).to_be_less_than(int64_t{1} << 11); // −120 dB
	});

	it("doesn't build up the lows under its frequency", _ {
		setNeutrals();
		for (const double feedback : {10.0, 25.0, 40.0, 50.0}) {
			expect(gainAt({.feedback = feedback}, 30)).to_be_less_than(1.0);
		}
	});

	it("tunes the channels apart, the right up and the left down, either side of its spread's centre", _ {
		setNeutrals();
		const Knobs knobs{.feedback = 40, .spread = 50}; // half an octave each
		const double up = 440 * std::sqrt(2.0);
		const double down = 440 / std::sqrt(2.0);
		expect(gainAt(knobs, up, true)).to_be_greater_than(8 * gainAt(knobs, up * 1.4, true));
		expect(gainAt(knobs, down, false)).to_be_greater_than(8 * gainAt(knobs, down * 1.4, false));
	});

	it("renders the same whatever the blocks' sizes", _ {
		setNeutrals();
		const Knobs knobs{.frequency = 47, .feedback = 40, .damping = 20, .spread = 35};
		std::vector<StereoSample> whole = sine(8192, 500, 0.1);
		std::vector<StereoSample> pieces = whole;
		play(knobs, whole, 128);
		auto fx = std::make_unique<CombFX>();
		std::size_t size = 1;
		for (std::size_t at = 0; at < pieces.size(); at += size, size = (size * 7 + 3) % 97 + 1) {
			size = std::min(size, pieces.size() - at);
			knobs.process(*fx, std::span{pieces}.subspan(at, size), true);
		}
		int64_t worst = 0;
		for (std::size_t i = 0; i < whole.size(); ++i) {
			worst = std::max(worst, std::abs(static_cast<int64_t>(whole[i].l) - pieces[i].l));
			worst = std::max(worst, std::abs(static_cast<int64_t>(whole[i].r) - pieces[i].r));
		}
		expect(worst).to_be_less_than(int64_t{1} << 13); // −108 dB
	});

	it("glides as an LFO moves its frequency and feedback, without clicking at each block", _ {
		setNeutrals();
		std::vector<StereoSample> sound = sine(128 * 344, 330, 0.1);
		auto fx = std::make_unique<CombFX>();
		for (std::size_t at = 0; at < sound.size(); at += 128) {
			const double lfo = std::sin(2 * std::numbers::pi * static_cast<double>(at) / 44100);
			Knobs{.frequency = 25 + (5 * lfo), .feedback = 30 + (15 * lfo), .damping = 10}.process(
			    *fx, std::span{sound}.subspan(at, 128), true);
		}
		// A delay stepping once a block would jump by up to 0.3 of a sample, which is a click of about 1e-3
		expect(roughest(sound, 4410)).to_be_less_than(2e-4);
	});

	it("is bounded, and doesn't wrap, driven at full scale with its knobs jumping about", _ {
		setNeutrals();
		auto fx = std::make_unique<CombFX>();
		std::vector<StereoSample> buffer(128);
		uint32_t random = 1;
		const auto knob = [&] {
			random = (random * 1664525U) + 1013904223U;
			return static_cast<double>(random >> 16) * 50 / 65535;
		};
		int64_t biggest = 0;
		int32_t last = 0;
		for (int block = 0; block < 2000; ++block) {
			for (std::size_t i = 0; i < buffer.size(); ++i) {
				const bool high = ((block * buffer.size() + i) / 50) % 2 == 0;
				buffer[i].l = buffer[i].r = high ? kMost : kLeast;
			}
			Knobs{.frequency = knob(), .feedback = 50, .damping = knob(), .spread = knob()}.process(*fx, buffer, true);
			for (const StereoSample& s : buffer) {
				biggest = std::max(biggest, std::abs(static_cast<int64_t>(s.l) - last));
				last = s.l;
			}
		}
		expect(biggest).to_be_less_than((int64_t{1} << 32) - 1);
		// And it still dies away
		for (int block = 0; block < 4000 && fx->getSamplesToShutdown() != 0; ++block) {
			std::ranges::fill(buffer, StereoSample{0, 0});
			Knobs{.feedback = 50}.process(*fx, buffer, false);
		}
		expect(fx->getSamplesToShutdown()).to_equal(0);
	});

	it("rings on after its input stops, tells its owner for how long, then sleeps until there's more", _ {
		setNeutrals();
		auto fx = std::make_unique<CombFX>();
		const Knobs knobs{.feedback = 35};
		std::vector<StereoSample> buffer = sine(4410, 440, 0.1);
		knobs.process(*fx, buffer, true);
		const int32_t told = fx->getSamplesToShutdown();
		int32_t rang = 0;
		int32_t loudest = 0;
		while (fx->getSamplesToShutdown() != 0 && rang < 20 * 44100) {
			buffer.assign(128, StereoSample{0, 0});
			knobs.process(*fx, buffer, false);
			rang += 128;
			loudest = std::max(loudest, std::abs(buffer[0].l));
		}
		expect(loudest).to_be_greater_than(1 << 26);
		expect(rang).to_be_greater_than(4410);
		expect(rang).to_be_less_than(told + 1);
		buffer = sine(128, 440, 0.1);
		knobs.process(*fx, buffer, true);
		expect(fx->getSamplesToShutdown()).to_be_greater_than(4410);
	});
});
// clang-format on

CPPSPEC_SPEC(comb_fx)
