#include "dsp/delay/moving_head_delay.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <vector>

namespace {
bool outOfMemory = false;
}

// The delay gets its buffer from the firmware's allocator. It isn't cleared there, so fill it with something loud
void* allocLowSpeed(uint32_t requiredSize, void* /*thingNotToStealFrom*/) {
	if (outOfMemory) {
		return nullptr;
	}
	void* memory = std::malloc(requiredSize);
	std::fill_n(static_cast<float*>(memory), requiredSize / sizeof(float), 1e9f);
	return memory;
}
extern "C" void delugeDealloc(void* address) {
	std::free(address);
}

namespace {

using Controls = MovingHeadDelay::Controls;
constexpr double kRate = 44100;
constexpr float kUnit = 1 << 22;
constexpr Controls kWetOnly{.delay = 1000, .feedback = 0, .mix = 1, .unit = kUnit, .pingPong = false};

/// Renders input through delay in blocks of differing sizes, with controls from controlsAt(sample)
template <typename F>
std::vector<StereoSample> render(MovingHeadDelay& delay, std::vector<StereoSample> audio, F controlsAt) {
	constexpr size_t blockSizes[] = {64, 9, 128, 1, 37, 100};
	size_t block = 0;
	for (size_t at = 0; at < audio.size();) {
		const size_t n = std::min(blockSizes[block++ % std::size(blockSizes)], audio.size() - at);
		delay.process(std::span{audio}.subspan(at, n), controlsAt(at));
		at += n;
	}
	return audio;
}

std::vector<StereoSample> render(MovingHeadDelay& delay, std::vector<StereoSample> audio, Controls controls) {
	return render(delay, std::move(audio), [=](size_t) { return controls; });
}

std::vector<StereoSample> silence(size_t n) {
	return std::vector<StereoSample>(n, StereoSample{0, 0});
}

std::vector<StereoSample> impulse(size_t n, int32_t l, int32_t r) {
	auto audio = silence(n);
	audio[0] = {l, r};
	return audio;
}

std::vector<StereoSample> sine(size_t n, double hz, double level = kUnit) {
	std::vector<StereoSample> audio(n);
	for (size_t i = 0; i < n; i++) {
		const auto x = static_cast<int32_t>(level * std::sin(2 * std::numbers::pi * hz * i / kRate));
		audio[i] = {x, x};
	}
	return audio;
}

/// The biggest step between two samples: a click shows up as one much bigger than the sine's own
double biggestStep(const std::vector<StereoSample>& audio, size_t from) {
	double biggest = 0;
	for (size_t i = from + 1; i < audio.size(); i++) {
		biggest = std::max(biggest, std::abs(static_cast<double>(audio[i].l) - audio[i - 1].l));
	}
	return biggest;
}

/// The average frequency, from the upward zero crossings
double frequency(const std::vector<StereoSample>& audio, size_t from, size_t to) {
	double first = -1;
	double last = -1;
	int32_t cycles = -1;
	for (size_t i = from + 1; i < to; i++) {
		if (audio[i - 1].l < 0 && audio[i].l >= 0) {
			last = i - static_cast<double>(audio[i].l) / (static_cast<double>(audio[i].l) - audio[i - 1].l);
			first = (first < 0) ? last : first;
			cycles++;
		}
	}
	return cycles * kRate / (last - first);
}

bool near(double a, double b, double tolerance) {
	return std::abs(a - b) <= tolerance;
}

} // namespace

// clang-format off
describe moving_head_delay("the moving head delay", ${
	it("repeats the input after the delay time, and is otherwise silent", _ {
		MovingHeadDelay delay;
		expect(delay.init()).to_be_true();
		const auto out = render(delay, impulse(5000, 1 << 22, -(1 << 21)), kWetOnly);
		for (size_t i = 0; i < out.size(); i++) {
			// The highpass leaves a little after it, 66dB down
			const double l = (i == 1000) ? 1 << 22 : 0;
			const double r = (i == 1000) ? -(1 << 21) : 0;
			if (!near(out[i].l, l, 2100) || !near(out[i].r, r, 1050)) {
				expect(i).to_equal(size_t{0});
			}
		}
	});

	it("sets the first repeat's level with the mix and the others' with the feedback", _ {
		MovingHeadDelay delay;
		delay.init();
		Controls controls = kWetOnly;
		controls.feedback = 0.5f;
		controls.mix = 0.25f;
		const auto out = render(delay, impulse(4000, 1 << 20, 1 << 20), controls);
		expect(out[0].l).to_equal(1 << 20);
		expect(near(out[1000].l, 1 << 19, 1000)).to_be_true();
		expect(near(out[2000].l, 1 << 18, 1000)).to_be_true();
		expect(near(out[3000].l, 1 << 17, 1000)).to_be_true();
	});

	it("leaves the input alone at no mix, at full level halfway, and out at full mix", _ {
		for (const auto& [mix, dry] : {std::pair{0.f, 1.0}, {0.5f, 1.0}, {0.75f, 0.5}, {1.f, 0.0}}) {
			MovingHeadDelay delay;
			delay.init();
			Controls controls = kWetOnly;
			controls.mix = mix;
			const auto out = render(delay, impulse(10, 1 << 20, 1 << 20), controls);
			expect(near(out[0].l, dry * (1 << 20), 1)).to_be_true();
		}
	});

	it("swaps sides with each repeat when ping-ponging, starting on the right", _ {
		MovingHeadDelay delay;
		delay.init();
		Controls controls = kWetOnly;
		controls.feedback = 0.5f;
		controls.pingPong = true;
		const auto out = render(delay, impulse(4000, 1 << 20, 1 << 20), controls);
		expect(near(out[1000].r, 1 << 20, 1000) && near(out[1000].l, 0, 1000)).to_be_true();
		expect(near(out[2000].l, 1 << 19, 1000) && near(out[2000].r, 0, 1000)).to_be_true();
		expect(near(out[3000].r, 1 << 18, 1000) && near(out[3000].l, 0, 1000)).to_be_true();
	});

	it("keeps its pitch and level all the way round the buffer, at the shortest and longest times", _ {
		for (const float time : {0.f, 100.f, 1e9f}) {
			MovingHeadDelay delay;
			delay.init();
			Controls controls = kWetOnly;
			controls.delay = time;
			const auto in = sine(3 * MovingHeadDelay::kSize, 441);
			const auto out = render(delay, in, controls);
			const auto offset = static_cast<size_t>(
			    std::clamp(time, MovingHeadDelay::kMinDelay, MovingHeadDelay::kMaxDelay));
			double worst = 0;
			for (size_t i = offset + 20000; i < out.size(); i++) {
				worst = std::max(worst, std::abs(static_cast<double>(out[i].l) - in[i - offset].l));
			}
			expect(worst < kUnit * 0.01).to_be_true(); // The highpass's phase shift
		}
	});

	it("bends the pitch only while the head moves", _ {
		MovingHeadDelay delay;
		delay.init();
		// Shortens by a tenth of a sample each sample, which should play a tenth fast
		const auto out = render(delay, sine(100000, 441), [](size_t at) {
			Controls controls = kWetOnly;
			controls.delay = 10000.f - 0.1f * std::clamp(static_cast<float>(at) - 30000.f, 0.f, 40000.f);
			return controls;
		});
		expect(near(frequency(out, 15000, 29000), 441, 0.05)).to_be_true();
		expect(near(frequency(out, 35000, 65000), 441 * 1.1, 0.2)).to_be_true();
		expect(near(frequency(out, 76000, 100000), 441, 0.05)).to_be_true();
		expect(delay.currentDelay()).to_equal(6000.f);
	});

	it("doesn't click when modulated, or when the time jumps", _ {
		const auto in = sine(200000, 441);
		const double step = biggestStep(in, 0);

		MovingHeadDelay vibrato;
		vibrato.init();
		const auto bent = render(vibrato, in, [](size_t at) {
			Controls controls = kWetOnly;
			controls.delay = 5000.f + 200.f * std::sin(at * 5.f * 2 * std::numbers::pi_v<float> / 44100.f);
			return controls;
		});
		expect(biggestStep(bent, 6000) < step * 1.3).to_be_true();

		MovingHeadDelay jumping;
		jumping.init();
		const auto jumped = render(jumping, in, [](size_t at) {
			Controls controls = kWetOnly;
			controls.delay = (at / 10000) % 2 ? 22050.f : 11025.f;
			return controls;
		});
		expect(biggestStep(jumped, 23000) < step * 1.3).to_be_true();

		// Short enough to glide, which goes as fast as 4x
		MovingHeadDelay gliding;
		gliding.init();
		const auto glided = render(gliding, in, [](size_t at) {
			Controls controls = kWetOnly;
			controls.delay = (at / 10000) % 2 ? 9000.f : 6000.f;
			return controls;
		});
		expect(biggestStep(glided, 10000) < step * 4.1).to_be_true();
	});

	it("stops on a whole sample once the time settles, so repeats keep their treble", _ {
		MovingHeadDelay delay;
		delay.init();
		Controls controls = kWetOnly;
		controls.delay = 1000.5f;
		controls.feedback = 1;
		render(delay, silence(30000), controls);
		expect(near(delay.currentDelay(), std::round(delay.currentDelay()), 0)).to_be_true();
	});

	it("stays limited when the feedback is over 1", _ {
		MovingHeadDelay delay;
		delay.init();
		Controls controls = kWetOnly;
		controls.feedback = 2;
		auto in = sine(400000, 441);
		std::fill(in.begin() + 5000, in.end(), StereoSample{0, 0});
		const auto out = render(delay, in, controls);
		double peak = 0;
		for (size_t i = 200000; i < out.size(); i++) {
			peak = std::max(peak, std::abs(static_cast<double>(out[i].l)));
		}
		expect(peak > kUnit * 2 && peak < kUnit * 8).to_be_true();
	});

	it("does nothing without memory", _ {
		outOfMemory = true;
		MovingHeadDelay delay;
		expect(delay.init()).to_be_false();
		outOfMemory = false;
		const auto out = render(delay, impulse(2000, 1 << 20, 1 << 20), kWetOnly);
		expect(out[0].l).to_equal(1 << 20);
		expect(out[1000].l).to_equal(0);
	});
});
// clang-format on

CPPSPEC_SPEC(moving_head_delay)
