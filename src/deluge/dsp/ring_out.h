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

#pragma once

#include "dsp/stereo_sample.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief What the mod FX that ring on after their input stops share: carrying main's q31 buffer through a float
/// effect a chunk at a time, and ending the ring.

namespace deluge::dsp {

/// @brief When an effect that rings on once its input stops may stop being rendered, and the fade that ends a ring cut
/// short.
class RingOut {
public:
	/// The longest an effect rings on once its input stops. A low, long ring can last for minutes: past this it fades
	/// out and stops.
	static constexpr int32_t kMaxSamples = 10 * 44100;
	/// The fade at a tail's end, which takes the output to zero rather than cutting it.
	static constexpr int32_t kFadeSamples = 4410;
	/// What the owner is told beyond the tail, so its render-skip deadline (fixed when the input stops, a block either
	/// way of when the effect sees it stop) falls after the fade has finished.
	static constexpr int32_t kMargin = 256;

	/// @return The tail, fade included, of a ring that falls by a factor of e every @p samplesPerNeper samples: from
	/// 10× full scale to about −120 dB, at most kMaxSamples.
	[[nodiscard]] static int32_t tailFor(float samplesPerNeper) {
		constexpr float kNepers = 16.118f; // ln(1e7)
		return static_cast<int32_t>(std::min(kNepers * samplesPerNeper, static_cast<float>(kMaxSamples - kFadeSamples)))
		       + kFadeSamples;
	}

	void reset() { *this = RingOut{}; }

	/// Starts a block of @p size samples. @p tail is how long the effect would ring if its input stopped now.
	/// @return Whether there's anything to render. If not the owner silences its state.
	[[nodiscard]] bool startBlock(int32_t size, bool anySoundComingIn, int32_t tail) {
		intoTail_ = -1;
		if (anySoundComingIn) {
			samplesWithoutInput_ = 0;
			asleep_ = false;
			tail_ = tail;
		}
		else {
			if (asleep_ || samplesWithoutInput_ >= tail_) {
				sleep();
				return false;
			}
			intoTail_ = samplesWithoutInput_;
			samplesWithoutInput_ += size;
		}
		fading_ = intoTail_ >= 0 && intoTail_ + size > tail_ - kFadeSamples;
		return true;
	}

	/// Fades a chunk of the block, from its sample @p at. The tail's last kFadeSamples ramp to zero, so a tail cut
	/// short (kMaxSamples) doesn't click; input coming back mid-fade ramps back up at the same rate, rather than
	/// jumping to the ring's level.
	void fade(std::span<float> left, std::span<float> right, std::size_t at) {
		if (!fading_ && gain_ >= 1.f) [[likely]] {
			return;
		}
		constexpr float kStep = 1.f / static_cast<float>(kFadeSamples);
		for (std::size_t i = 0; i < left.size(); ++i) {
			const float wanted =
			    fading_ ? static_cast<float>(tail_ - (intoTail_ + static_cast<int32_t>(at + i))) * kStep : 1.f;
			gain_ = std::clamp(wanted, 0.f, gain_ + kStep);
			left[i] *= gain_;
			right[i] *= gain_;
		}
	}

	/// Ends the block, whose loudest output was @p peak.
	/// @return Whether the ring has died away. If so the owner silences its state.
	[[nodiscard]] bool endBlock(float peak) {
		constexpr float kQuiet = 1e-6f; // about −120 dBFS
		if (intoTail_ < 0 || peak >= kQuiet) {
			return false;
		}
		sleep();
		return true;
	}

	/// @return How long the effect may still ring, from now: 0 once it has gone quiet. Fixed when its input stops (the
	/// owner sets its render-skip deadline from it then), and counting down from there.
	[[nodiscard]] int32_t getSamplesToShutdown() const {
		return asleep_ ? 0 : std::max(tail_ - samplesWithoutInput_, int32_t{0}) + kMargin;
	}

private:
	void sleep() {
		asleep_ = true;
		gain_ = 1.f; // the effect is silent, so whatever wakes it starts at full level
	}

	int32_t tail_ = kMaxSamples; ///< The tail, from the settings when input last came in.
	int32_t samplesWithoutInput_ = 0;
	int32_t intoTail_ = -1; ///< How far into the tail the block starts, or −1 while input comes in.
	float gain_ = 1.f;      ///< The output's level: below 1 in (or coming back up from) a tail's fade.
	bool asleep_ = false;
	bool fading_ = false;
};

/// A knob's word (−2^31 … 2^31 − 1) as 0 … 1.
[[nodiscard]] inline float knobToUnit(q31_t knob) {
	return (static_cast<float>(knob) * 0x1p-32f) + 0.5f;
}

/// q31 frames to float: the interleaved load splits them into left and right, the conversion with 31 fraction bits
/// scales them.
inline void framesToFloat(std::span<const ::StereoSample> from, float* left, float* right) {
	std::size_t i = 0;
	for (; i + 4 <= from.size(); i += 4) {
		const auto [l, r] = Argon<int32_t>::LoadInterleaved<2>(&from[i].l);
		l.ConvertTo<float, 31>().StoreTo(&left[i]);
		r.ConvertTo<float, 31>().StoreTo(&right[i]);
	}
	for (; i < from.size(); ++i) {
		left[i] = static_cast<float>(from[i].l) * 0x1p-31f;
		right[i] = static_cast<float>(from[i].r) * 0x1p-31f;
	}
}

/// Float to q31 frames: the conversion saturates, so a ring past full scale clips rather than wraps.
/// @return The loudest of the samples, as a float.
[[nodiscard]] inline float floatToFrames(const float* left, const float* right, std::span<::StereoSample> to) {
	std::size_t i = 0;
	Argon<float> loudest{0.f};
	for (; i + 4 <= to.size(); i += 4) {
		const Argon<float> l = Argon<float>::Load(&left[i]);
		const Argon<float> r = Argon<float>::Load(&right[i]);
		loudest = loudest.Max(l.Absolute().Max(r.Absolute()));
		argon::store_interleaved<2>(
		    &to[i].l, std::array<Argon<int32_t>, 2>{l.ConvertTo<int32_t, 31>(), r.ConvertTo<int32_t, 31>()});
	}
	ArgonHalf<float> pair = loudest.GetLow().Max(loudest.GetHigh());
	float peak = std::max<float>(pair.GetLane<0>(), pair.GetLane<1>());
	for (; i < to.size(); ++i) {
		peak = std::max(peak, std::max(std::abs(left[i]), std::abs(right[i])));
		to[i].l = static_cast<q31_t>(std::clamp(left[i] * 0x1p31f, -0x1p31f, 0x1.fffffep30f));
		to[i].r = static_cast<q31_t>(std::clamp(right[i] * 0x1p31f, -0x1p31f, 0x1.fffffep30f));
	}
	return peak;
}

} // namespace deluge::dsp
