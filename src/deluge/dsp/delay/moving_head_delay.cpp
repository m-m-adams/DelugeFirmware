/*
 * Copyright © 2026 Mark Adams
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

#include "dsp/delay/moving_head_delay.h"
#include "argon.hpp"
#include "memory/memory_allocator_interface.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {

/// Keeps DC from building up in the feedback, like the other delays' (-3dB at 3.4Hz for each repeat)
constexpr float kHighpassCoefficient = 1.f / 2048;

/// The feedback's limit, relative to the level normal signals peak at
constexpr float kLimitAboveUnit = 4;

struct Limiter {
	float32x2_t max;
	float32x2_t cubic;

	/// x - 4/27 x^3, which levels off at 1 when x reaches 1.5
	explicit Limiter(float limit) : max(vdup_n_f32(1.5f * limit)), cubic(vdup_n_f32(4.f / 27.f / (limit * limit))) {}

	[[gnu::always_inline]] float32x2_t operator()(float32x2_t x) const {
		x = vmax_f32(vmin_f32(x, max), vneg_f32(max));
		return vmls_f32(x, vmul_f32(vmul_f32(x, x), cubic), x);
	}
};

/// The sample at pos, a 17.15 position. 4-point, 3rd-order Hermite interpolation
template <uint32_t kFractionBits>
[[gnu::always_inline]] inline float32x2_t readInterpolated(const float* buffer, uint32_t pos) {
	const float* samples = buffer + (pos >> kFractionBits) * 2; // From one before the position, thanks to the guard
	const float32x4_t first = vld1q_f32(samples);
	const float32x4_t second = vld1q_f32(samples + 4);
	const float32x2_t a = vget_low_f32(first);
	const float32x2_t b = vget_high_f32(first);
	const float32x2_t c = vget_low_f32(second);
	const float32x2_t d = vget_high_f32(second);

	const float32x2_t fraction =
	    vcvt_n_f32_u32(vdup_n_u32(pos & ((1u << kFractionBits) - 1)), static_cast<int>(kFractionBits));
	const float32x2_t half = vdup_n_f32(0.5f);

	const float32x2_t slopeAtB = vmul_f32(vsub_f32(c, a), half);
	const float32x2_t slopeAtC = vmul_f32(vsub_f32(d, b), half);
	const float32x2_t rise = vsub_f32(c, b);
	const float32x2_t bend = vsub_f32(slopeAtB, rise);
	const float32x2_t cubed = vadd_f32(bend, vsub_f32(slopeAtC, rise));
	const float32x2_t squared = vsub_f32(vneg_f32(bend), cubed);

	float32x2_t out = vmla_f32(squared, cubed, fraction);
	out = vmla_f32(slopeAtB, out, fraction);
	return vmla_f32(b, out, fraction);
}

/// Everything that happens to a sample once it's been read: the highpass, the output, and working out what to write
template <bool pingPong>
struct Loop {
	float32x2_t lowpass;
	float32x4_t gains;
	const float32x4_t gainSteps;
	const Limiter limiter;

	/// @return what to write to the buffer
	[[gnu::always_inline]] float32x2_t operator()(StereoSample* sample, float32x2_t delayed) {
		auto* audio = reinterpret_cast<int32_t*>(sample);
		const float32x2_t input = vcvt_f32_s32(vld1_s32(audio));

		gains = vaddq_f32(gains, gainSteps);
		const float32x2_t dryWet = vget_low_f32(gains);
		const float32x2_t feedback = vget_high_f32(gains);

		const float32x2_t aboveLowpass = vsub_f32(delayed, lowpass);
		lowpass = vmla_n_f32(lowpass, aboveLowpass, kHighpassCoefficient);
		delayed = aboveLowpass;

		const float32x2_t output = vmla_lane_f32(vmul_lane_f32(input, dryWet, 0), delayed, dryWet, 1);
		vst1_s32(audio, vcvt_s32_f32(output)); // Saturates

		const float32x2_t repeat = limiter(vmul_lane_f32(delayed, feedback, 0));
		if constexpr (pingPong) {
			// The input goes in on the right only, and the sides swap with each repeat
			const float32x2_t mono = vmul_n_f32(vpadd_f32(input, input), 0.5f);
			return vadd_f32(vrev64_f32(repeat), vext_f32(vdup_n_f32(0), mono, 1));
		}
		else {
			return vadd_f32(repeat, input);
		}
	}
};

} // namespace

bool MovingHeadDelay::init() {
	discard();
	buffer_ = static_cast<float*>(allocLowSpeed((kSize + kNumGuardSamples) * 2 * sizeof(float)));
	if (buffer_ == nullptr) {
		return false;
	}
	// Clearing 1MB would take too long for the audio routine. Not reading past numWritten_ does the same, given a
	// little silence for the interpolation to read before the first sample
	constexpr uint32_t numSilent = 2;
	std::fill_n(buffer_, (1 + numSilent) * 2, 0.f);
	std::fill_n(buffer_ + (1 + kSize) * 2, numSilent * 2, 0.f); // Their guards
	numWritten_ = numSilent;
	writePos_ = numSilent;
	fadeSamplesLeft_ = 0;
	lastDelay_ = 0;
	samplesSinceDelayChanged_ = 0;
	gainsValid_ = false;
	lowpass_[0] = 0;
	lowpass_[1] = 0;
	return true;
}

void MovingHeadDelay::discard() {
	if (buffer_ != nullptr) {
		delugeDealloc(buffer_);
		buffer_ = nullptr;
	}
}

/// Works out where the head goes in this block, starting a crossfade if it needs one.
/// @return how far to move head_ for each sample
int32_t MovingHeadDelay::moveHead(float delay, int32_t numSamples) {
	delay = std::clamp(delay, kMinDelay, kMaxDelay);

	if (delay != lastDelay_) {
		lastDelay_ = delay;
		samplesSinceDelayChanged_ = 0;
	}
	else if (samplesSinceDelayChanged_ < kSettleSamples) {
		samplesSinceDelayChanged_ += numSamples;
	}
	if (samplesSinceDelayChanged_ >= kSettleSamples) {
		delay = std::round(delay);
	}
	const auto target = static_cast<uint32_t>(delay * kOne);

	// If there's nothing recorded at either place yet, nobody can hear it jump
	if ((std::min(head_, target) >> kFractionBits) >= numWritten_ + numSamples) {
		head_ = target;
		fadeSamplesLeft_ = 0;
		return 0;
	}

	int64_t distance = static_cast<int64_t>(target) - head_;
	if (fadeSamplesLeft_ == 0 && std::abs(distance) > static_cast<int64_t>(kLongestGlide) * kOne) {
		oldHead_ = head_;
		head_ = target;
		fadeSamplesLeft_ = kCrossfadeSamples;
		return 0;
	}

	// Close enough to go straight there. It has to land exactly, to stop on a whole sample
	if (std::abs(distance) <= kOne / 2) {
		const auto step = static_cast<int32_t>(distance) / numSamples;
		head_ = target - static_cast<uint32_t>(step * numSamples);
		return step;
	}

	// An exponential approach, near enough: 1 - exp(-n/T) is about n / (T + n/2)
	const int64_t step = distance / (kGlideSamples + (numSamples >> 1));
	constexpr int64_t maxStep = static_cast<int64_t>(kMaxHeadSpeed) * kOne;
	return static_cast<int32_t>(std::clamp(step, -maxStep, maxStep));
}

/// The usual case: one head, reading only what's been written, with the write staying clear of the guard samples
template <bool pingPong, bool interpolating>
void MovingHeadDelay::render(StereoSample* audio, int32_t numSamples, uint32_t headStep, Gains& gains, float limit) {
	Loop<pingPong> loop{vld1_f32(lowpass_), vld1q_f32(gains.now), vld1q_f32(gains.step), Limiter{limit}};

	const float* const buffer = buffer_;
	float* writePtr = buffer_ + (writePos_ + 1) * 2;
	uint32_t readPos = (writePos_ << kFractionBits) - head_;

	for (StereoSample* const end = audio + numSamples; audio != end; audio++) {
		float32x2_t delayed;
		if constexpr (interpolating) {
			readPos -= headStep;
			delayed = readInterpolated<kFractionBits>(buffer, readPos);
		}
		else {
			delayed = vld1_f32(buffer + ((readPos >> kFractionBits) + 1) * 2);
		}
		readPos += kOne;
		vst1_f32(writePtr, loop(audio, delayed));
		writePtr += 2;
	}

	head_ += headStep * numSamples;
	writePos_ += numSamples;
	vst1_f32(lowpass_, loop.lowpass);
	vst1q_f32(gains.now, loop.gains);
}

/// As render(), but copes with anything: a crossfade, reading from before the start, and writing at the buffer's ends
template <bool pingPong>
void MovingHeadDelay::renderCarefully(StereoSample* audio, int32_t numSamples, uint32_t headStep, Gains& gains,
                                      float limit) {
	Loop<pingPong> loop{vld1_f32(lowpass_), vld1q_f32(gains.now), vld1q_f32(gains.step), Limiter{limit}};

	auto read = [&](uint32_t head) {
		// The interpolation reads from up to two samples before the head
		if ((head >> kFractionBits) + 2 > numWritten_) {
			return vdup_n_f32(0);
		}
		return readInterpolated<kFractionBits>(buffer_, (writePos_ << kFractionBits) - head);
	};

	for (StereoSample* const end = audio + numSamples; audio != end; audio++) {
		head_ += headStep;
		float32x2_t delayed = read(head_);
		if (fadeSamplesLeft_ != 0) {
			const float oldStrength = static_cast<float>(fadeSamplesLeft_) / kCrossfadeSamples;
			delayed = vmla_n_f32(vmul_n_f32(delayed, 1.f - oldStrength), read(oldHead_), oldStrength);
			fadeSamplesLeft_--;
		}

		const float32x2_t toWrite = loop(audio, delayed);
		vst1_f32(buffer_ + (writePos_ + 1) * 2, toWrite);
		if (writePos_ < 2) {
			vst1_f32(buffer_ + (kSize + writePos_ + 1) * 2, toWrite);
		}
		else if (writePos_ == kSize - 1) {
			vst1_f32(buffer_, toWrite);
		}
		writePos_ = (writePos_ + 1) & (kSize - 1);
		numWritten_ = std::min(numWritten_ + 1, kSize);
	}

	vst1_f32(lowpass_, loop.lowpass);
	vst1q_f32(gains.now, loop.gains);
}

template <bool pingPong>
void MovingHeadDelay::renderBlock(std::span<StereoSample> audio, uint32_t headStep, Gains& gains, float limit) {
	StereoSample* pos = audio.data();
	auto samplesLeft = static_cast<int32_t>(audio.size());

	const uint32_t furthest = std::max(head_, head_ + headStep * samplesLeft);
	const bool allWritten = (furthest >> kFractionBits) + 2 <= numWritten_;
	const bool interpolating = headStep != 0 || (head_ & (kOne - 1)) != 0;

	while (samplesLeft != 0) {
		int32_t numNow;
		if (allWritten && fadeSamplesLeft_ == 0 && writePos_ >= 2 && writePos_ < kSize - 1) {
			numNow = std::min(samplesLeft, static_cast<int32_t>(kSize - 1 - writePos_));
			if (interpolating) {
				render<pingPong, true>(pos, numNow, headStep, gains, limit);
			}
			else {
				render<pingPong, false>(pos, numNow, headStep, gains, limit);
			}
			numWritten_ = std::min(numWritten_ + numNow, kSize);
		}
		else {
			// Only go as far as we have to
			numNow = samplesLeft;
			if (allWritten) {
				numNow = std::min(numNow, std::max<int32_t>(fadeSamplesLeft_, 1));
			}
			renderCarefully<pingPong>(pos, numNow, headStep, gains, limit);
		}
		pos += numNow;
		samplesLeft -= numNow;
	}
}

void MovingHeadDelay::process(std::span<StereoSample> audio, const Controls& controls) {
	if (!isActive() || audio.empty()) {
		return;
	}
	const auto numSamples = static_cast<int32_t>(audio.size());

	const float target[3] = {
	    std::min(1.f, 2.f - 2.f * controls.mix), // Dry
	    std::min(1.f, 2.f * controls.mix),       // Wet
	    controls.feedback,
	};
	Gains gains{};
	for (int32_t i = 0; i < 3; i++) {
		gains.now[i] = gainsValid_ ? lastGains_[i] : target[i];
		gains.step[i] = (target[i] - gains.now[i]) / static_cast<float>(numSamples);
		lastGains_[i] = target[i];
	}
	gainsValid_ = true;

	const auto headStep = static_cast<uint32_t>(moveHead(controls.delay, numSamples));
	const float limit = controls.unit * kLimitAboveUnit;
	if (controls.pingPong) {
		renderBlock<true>(audio, headStep, gains, limit);
	}
	else {
		renderBlock<false>(audio, headStep, gains, limit);
	}
}
