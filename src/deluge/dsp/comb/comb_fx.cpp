/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "dsp/comb/comb_fx.h"
#include "modulation/params/param.h"
#include "util/functions.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cmath>
#include <numbers>

namespace params = deluge::modulation::params;

namespace {

/// How fast the knobs are followed, in samples: about 5 ms. A step of a knob or of a square LFO becomes a quick glide.
constexpr float kFollow = 220.f;

/// The delay is kept in fixed point while it moves, with this many bits under the sample: the whole samples then index
/// the line from the core, without a (slow) trip there from a NEON register.
constexpr int kDelayBits = 20;

/// @p from followed @p by of the way to @p to, landing on it once it's too near to hear.
[[nodiscard]] float follow(float from, float to, float by) {
	const float moved = from + ((to - from) * by);
	return std::abs(to - moved) < 1e-5f ? to : moved;
}

/// Four samples of a one pole low pass, y = (1 − pole)·x + pole·(the last y), worked out at once: each is a sum of the
/// four inputs and the y before them.
class OnePole {
public:
	explicit OnePole(float pole) {
		const float in = 1.f - pole;
		const float p2 = pole * pole;
		const float p3 = p2 * pole;
		from0_ = Argon<float>{in, in * pole, in * p2, in * p3};
		from1_ = Argon<float>{0.f, in, in * pole, in * p2};
		from2_ = Argon<float>{0.f, 0.f, in, in * pole};
		from3_ = Argon<float>{0.f, 0.f, 0.f, in};
		fromLast_ = Argon<float>{pole, p2, p3, p2 * p2};
	}
	/// @p last holds the y before in its last lane.
	[[gnu::always_inline]] Argon<float> operator()(Argon<float> x, Argon<float> last) const {
		ArgonHalf<float> low = x.GetLow();
		ArgonHalf<float> high = x.GetHigh();
		ArgonHalf<float> before = last.GetHigh();
		// In two sums, which don't wait on each other
		const Argon<float> a = (from0_.Multiply(low.GetLane<0>())).MultiplyAdd(from1_, low.GetLane<1>());
		const Argon<float> b = (from2_.Multiply(high.GetLane<0>())).MultiplyAdd(from3_, high.GetLane<1>());
		return (a + b).MultiplyAdd(fromLast_, before.GetLane<1>());
	}

private:
	Argon<float> from0_, from1_, from2_, from3_, fromLast_;
};

/// The sum of the taps @p t0 (the oldest, 2 whole samples back) to @p t3 (−1 back), as a cubic through them read
/// @p f of a sample back: Lagrange's.
[[gnu::always_inline]] inline Argon<float> readTaps(Argon<float> t0, Argon<float> t1, Argon<float> t2, Argon<float> t3,
                                                    Argon<float> f) {
	const Argon<float> one{1.f};
	const Argon<float> two{2.f};
	const Argon<float> outer = f * (f - one); // f(f − 1)
	const Argon<float> inner = outer - two;   // (f + 1)(f − 2)
	const Argon<float> ends = (t0 * (f + one)).MultiplySubtract(t3, f - two);
	const Argon<float> middle = (t2 * (f - one)).MultiplySubtract(t1, f);
	return (ends * (outer * (1.f / 6.f))).MultiplyAdd(middle, inner * 0.5f);
}

/// Lane @p i of @p x
[[nodiscard]] float laneOf(Argon<float> x, std::size_t i) {
	alignas(16) std::array<float, 4> lanes;
	x.StoreTo(lanes.data());
	return lanes[i];
}

/// Bends @p x so it never passes ±1, and leaves it alone up to ±½: past there, e over, it loses e²/2, so it's flat from
/// ±1½ on.
[[gnu::always_inline]] inline Argon<float> soften(Argon<float> x) {
	const Argon<float> held = x.Max(Argon<float>{-1.5f}).Min(Argon<float>{1.5f});
	const Argon<float> over = held - held.Max(Argon<float>{-0.5f}).Min(Argon<float>{0.5f});
	return held.MultiplySubtract(over * 0.5f, over.Absolute());
}

} // namespace

CombFX::Settings CombFX::settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback) {
	// Rate is exponential (getExp: a doubling per 2^26, ±8 octaves over the knob's 50 steps): 25/48 of an octave per
	// octave makes a step a whole tone
	const float ratio = static_cast<float>(std::max(rate, int32_t{1}))
	                    / static_cast<float>(paramNeutralValues[params::GLOBAL_MOD_FX_RATE]);
	const float pitch = std::clamp((25.f / 48.f) * std::log2(ratio), kLowestPitch, kHighestPitch);
	// Depth is a parabola (getFinalParameterValueVolume): neutral at the knob's centre, 4× neutral at its top
	const float depthRatio = static_cast<float>(std::max(depth, int32_t{0}))
	                         / (4.f * static_cast<float>(paramNeutralValues[params::GLOBAL_MOD_FX_DEPTH]));
	return {.pitch = pitch,
	        .feedback = std::min(std::sqrt(depthRatio), 1.f),
	        .damping = deluge::dsp::knobToUnit(feedback),
	        .spread = static_cast<float>(offset) * 0x1p-31f};
}

float CombFX::loopGain(float feedback) {
	const float left = 1.f - feedback;
	return kMostLoopGain * (1.f - (left * left * std::sqrt(left)));
}

CombFX::Coefficients CombFX::coefficientsFor(const Settings& settings) {
	Coefficients c{};
	const float hz = 440.f * std::exp2(settings.pitch);
	c.gain = loopGain(settings.feedback);
	// The input's turned down as the loop's gain comes up. Noise comes out 1 / √(1 − gain²) times as loud as it goes
	// in, so this holds it level, less what's damped. A steady note on the comb is 1 / (1 − gain) times, so it stands
	// out more the longer the comb rings
	c.input = std::sqrt(1.f - (c.gain * c.gain));

	// The damping's corner goes from 20 kHz to 3 times the comb's frequency, evenly in octaves: so a damped comb keeps
	// its first few harmonics wherever it's tuned
	const float top = std::log2(20000.f);
	const float corner = std::min(top + (settings.damping * (std::log2(3.f * hz) - top)), top);
	constexpr float kPerHz = -2.f * std::numbers::pi_v<float> / static_cast<float>(kSampleRate);
	c.damping = std::exp(kPerHz * std::exp2(corner));
	// The high pass's is just under the comb's frequency
	c.highPass = std::exp(kPerHz * 0.7f * hz);

	// Up to half an octave each, squared so small spreads are easy to find
	const float apart = 0.5f * settings.spread * std::abs(settings.spread);
	for (std::size_t channel = 0; channel < 2; ++channel) {
		const float channelHz = hz * std::exp2(channel == 0 ? -apart : apart);
		const float omega = -kPerHz * channelHz;
		// The damping's filter delays the comb's frequency too, so the line is that much shorter to stay in tune
		const float damping = std::atan2(c.damping * std::sin(omega), 1.f - (c.damping * std::cos(omega))) / omega;
		c.delay[channel] =
		    std::clamp((static_cast<float>(kSampleRate) / channelHz) - damping, kShortestDelay, kLongestDelay);
	}
	return c;
}

template <bool kMoving>
void CombFX::render(std::span<float> samples, std::size_t channel, const Coefficients& from, const Coefficients& to,
                    float at, float perSample, uint32_t write) {
	float* const line = lines_[channel].data() + kFront;
	Channel& state = channels_[channel];
	const OnePole damp{to.damping};
	const OnePole highPass{to.highPass};
	Argon<float> damped{state.damped};
	Argon<float> lows{state.lows};

	// The value at the chunk's sample i of a coefficient going from a to b
	const auto lanes = [&](float a, float b) {
		const float step = (b - a) * perSample;
		const float first = a + ((at + 1.f) * step);
		return Argon<float>{first, first + step, first + (2.f * step), first + (3.f * step)};
	};
	Argon<float> gain = lanes(from.gain, to.gain);
	Argon<float> input = lanes(from.input, to.input);
	const Argon<float> gainStep{4.f * (to.gain - from.gain) * perSample};
	const Argon<float> inputStep{4.f * (to.input - from.input) * perSample};

	constexpr float kOne = static_cast<float>(1 << kDelayBits);
	constexpr uint32_t kFraction = (1U << kDelayBits) - 1;
	const float delayStep = (to.delay[channel] - from.delay[channel]) * perSample;
	const auto delayStepFixed = static_cast<int32_t>(delayStep * kOne);
	auto delay = static_cast<uint32_t>((from.delay[channel] + ((at + 1.f) * delayStep)) * kOne);
	Argon<uint32_t> delays{delay, delay + delayStepFixed, delay + (2 * delayStepFixed), delay + (3 * delayStepFixed)};
	const Argon<uint32_t> delaysStep{static_cast<uint32_t>(4 * delayStepFixed)};
	const Argon<float> still = (delays & Argon<uint32_t>{kFraction}).ConvertTo<float, kDelayBits>();

	for (std::size_t i = 0; i < samples.size(); i += 4) {
		const auto count = static_cast<uint32_t>(std::min<std::size_t>(4, samples.size() - i));

		// The line a delay ago
		Argon<float> back;
		if constexpr (kMoving) {
			// Each sample's own four taps, turned round into the four samples' oldest taps, next oldest and so on
			const auto taps = [&](uint32_t j) {
				const uint32_t whole = (delay + (j * static_cast<uint32_t>(delayStepFixed))) >> kDelayBits;
				return Argon<float>::Load(line + ((write + j - whole - 2) & (kLength - 1)));
			};
			const auto [a, b] = taps(0).TransposeWith(taps(1));
			const auto [c, d] = taps(2).TransposeWith(taps(3));
			back = readTaps(
			    Argon<float>::Combine(a.GetLow(), c.GetLow()), Argon<float>::Combine(b.GetLow(), d.GetLow()),
			    Argon<float>::Combine(a.GetHigh(), c.GetHigh()), Argon<float>::Combine(b.GetHigh(), d.GetHigh()),
			    (delays & Argon<uint32_t>{kFraction}).ConvertTo<float, kDelayBits>());
			delay += 4 * static_cast<uint32_t>(delayStepFixed);
			delays = delays + delaysStep;
		}
		else {
			const float* oldest = line + ((write - (delay >> kDelayBits) - 2) & (kLength - 1));
			back = readTaps(Argon<float>::Load(oldest), Argon<float>::Load(oldest + 1), Argon<float>::Load(oldest + 2),
			                Argon<float>::Load(oldest + 3), still);
		}

		// The last few samples of a block may not fill four: the rest are played as silence and played again
		alignas(16) std::array<float, 4> last{};
		float* io = samples.data() + i;
		if (count < 4) [[unlikely]] {
			std::copy_n(io, count, last.data());
			io = last.data();
		}
		const Argon<float> x = Argon<float>::Load(io) * input;
		damped = damp(back, damped);
		lows = highPass(x, lows);
		const Argon<float> y = soften((x - lows).MultiplyAdd(damped, gain));
		// The lows go straight through. In the loop they'd build up, as 0 Hz is one of a comb's harmonics too
		(y + lows).StoreTo(io);

		y.StoreTo(line + write);
		if (write < 8) [[unlikely]] {
			y.StoreTo(line + write + kLength);
		}
		if (write > kLength - 4) [[unlikely]] {
			y.StoreTo(line + static_cast<int32_t>(write) - static_cast<int32_t>(kLength));
		}
		write = (write + count) & (kLength - 1);

		gain = gain + gainStep;
		input = input + inputStep;
		if (count < 4) [[unlikely]] {
			std::copy_n(io, count, samples.data() + i);
			damped = Argon<float>{laneOf(damped, count - 1)};
			lows = Argon<float>{laneOf(lows, count - 1)};
		}
	}
	state.damped = laneOf(damped, 3);
	state.lows = laneOf(lows, 3);
}

void CombFX::process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
                     bool anySoundComingIn) {
	const Settings wanted = settingsFor(rate, depth, offset, feedback);
	const auto size = static_cast<float>(buffer.size());
	const Settings before = now_;
	const Coefficients from = coefficients_;
	if (fresh_) {
		now_ = wanted;
	}
	else {
		const float by = size / (size + kFollow);
		now_ = {.pitch = follow(now_.pitch, wanted.pitch, by),
		        .feedback = follow(now_.feedback, wanted.feedback, by),
		        .damping = follow(now_.damping, wanted.damping, by),
		        .spread = follow(now_.spread, wanted.spread, by)};
	}
	const bool moving = !fresh_ && now_ != before;
	if (fresh_ || moving) {
		coefficients_ = coefficientsFor(now_);
	}
	fresh_ = false;

	// The ring falls by the loop's gain every period
	const float period = static_cast<float>(kSampleRate) / (440.f * std::exp2(now_.pitch - 0.5f));
	const float nepers = -std::log(std::max(coefficients_.gain, 0.01f));
	if (!ringOut_.startBlock(static_cast<int32_t>(buffer.size()), anySoundComingIn,
	                         deluge::dsp::RingOut::tailFor(period / nepers))) {
		silence();
		return;
	}
	silent_ = false;

	float peak = 0.f;
	alignas(16) std::array<std::array<float, kChunk>, 2> chunk;
	for (std::size_t at = 0; at < buffer.size(); at += kChunk) {
		const std::span<StereoSample> frames = buffer.subspan(at, std::min(kChunk, buffer.size() - at));
		deluge::dsp::framesToFloat(frames, chunk[0].data(), chunk[1].data());
		for (std::size_t channel = 0; channel < 2; ++channel) {
			const std::span<float> samples{chunk[channel].data(), frames.size()};
			if (moving) {
				render<true>(samples, channel, from, coefficients_, static_cast<float>(at), 1.f / size, write_);
			}
			else {
				render<false>(samples, channel, coefficients_, coefficients_, 0.f, 0.f, write_);
			}
		}
		write_ = (write_ + static_cast<uint32_t>(frames.size())) & (kLength - 1);
		ringOut_.fade({chunk[0].data(), frames.size()}, {chunk[1].data(), frames.size()}, at);
		peak = std::max(peak, deluge::dsp::floatToFrames(chunk[0].data(), chunk[1].data(), frames));
	}
	if (ringOut_.endBlock(peak)) {
		silence();
	}
}

void CombFX::silence() {
	if (silent_) {
		return;
	}
	for (auto& line : lines_) {
		line.fill(0.f);
	}
	channels_ = {};
	silent_ = true;
}

void CombFX::reset() {
	silence();
	ringOut_.reset();
	fresh_ = true;
}
