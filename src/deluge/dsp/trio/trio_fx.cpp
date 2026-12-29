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

#include "dsp/trio/trio_fx.h"
#include "modulation/params/param.h"
#include "util/functions.h"

#include <algorithm>
#include <argon.hpp>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace params = deluge::modulation::params;

namespace {

/// The block is carried through the kernel this many samples at a time (two float buffers of it on the stack). A
/// whole number of the kernel's runs, and each chunk glides its share of the block's knob change, so a long block
/// voices as one render of it would.
constexpr std::size_t kChunk = 2 * deluge::dsp::fp::trio::kRun;
static_assert(kChunk % 4 == 0);

/// @p from moved @p t of the way to @p to, knob by knob.
[[nodiscard]] TrioFX::Kernel::Settings between(const TrioFX::Kernel::Settings& from, const TrioFX::Kernel::Settings& to,
                                               float t) {
	return {.pitch = from.pitch + ((to.pitch - from.pitch) * t),
	        .spread = from.spread + ((to.spread - from.spread) * t),
	        .resonance = from.resonance + ((to.resonance - from.resonance) * t),
	        .movement = from.movement + ((to.movement - from.movement) * t)};
}

/// Takes the bands away from the input, which is @p left and @p right, scaled from @p from at the start to @p to at the
/// end. The buffers are whole fours long, so the last few may be worked out past the samples.
void takeBands(std::span<float> left, std::span<float> right, const float* leftBands, const float* rightBands,
               float from, float to) {
	const float step = (to - from) / static_cast<float>(left.size());
	Argon<float> gain{from + step, from + (2.f * step), from + (3.f * step), from + (4.f * step)};
	const Argon<float> gainStep{4.f * step};
	for (std::size_t i = 0; i < left.size(); i += 4) {
		Argon<float>::Load(&left[i]).MultiplySubtract(Argon<float>::Load(&leftBands[i]), gain).StoreTo(&left[i]);
		Argon<float>::Load(&right[i]).MultiplySubtract(Argon<float>::Load(&rightBands[i]), gain).StoreTo(&right[i]);
		gain = gain + gainStep;
	}
}

} // namespace

int32_t TrioFX::tailFor(const Kernel::Settings& settings) {
	namespace trio = deluge::dsp::fp::trio;
	const float lowest = settings.pitch - (settings.spread * trio::kMaxSpreadOctaves)
	                     - (trio::kMaxMovementOctaves * (settings.movement * settings.movement));
	const float hz = 440.f * std::exp2(lowest);
	const float q = trio::kLowestQ * std::exp2(settings.resonance * trio::kResonanceOctaves);
	// A band's ring falls as e^(−π·f·t / Q)
	return deluge::dsp::RingOut::tailFor(44100.f * q / (std::numbers::pi_v<float> * hz));
}

TrioFX::Kernel::Settings TrioFX::settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback, Shape shape) {
	// Rate is exponential (getExp: a doubling per 2^26, ±8 octaves over the knob); 0.65 of an octave per octave puts
	// the centre band half an octave above 440 Hz at the knob's centre and 16 Hz – 20 kHz at its ends
	const float ratio = static_cast<float>(std::max(rate, int32_t{1}))
	                    / static_cast<float>(paramNeutralValues[params::GLOBAL_MOD_FX_RATE]);
	const float pitch = std::clamp(0.5f + (0.65f * std::log2(ratio)), -5.2f, 5.7f);
	// Depth is a parabola (getFinalParameterValueVolume): neutral at the knob's centre, 4× neutral at its top
	const float depthRatio = static_cast<float>(std::max(depth, int32_t{0}))
	                         / (4.f * static_cast<float>(paramNeutralValues[params::GLOBAL_MOD_FX_DEPTH]));
	const float spread = std::min(std::sqrt(depthRatio), 1.f);
	// The notches' knob is their width, which is the resonance the other way up
	const float resonance = shape == Shape::NOTCHES ? (1.f - deluge::dsp::knobToUnit(feedback)) * kNotchResonance
	                                                : deluge::dsp::knobToUnit(feedback);
	return {.pitch = pitch, .spread = spread, .resonance = resonance, .movement = deluge::dsp::knobToUnit(offset)};
}

float TrioFX::notchGain(float resonance) {
	namespace trio = deluge::dsp::fp::trio;
	// The kernel's bands come out √Q · kOutputGain times their level in the input
	return std::exp2(-0.5f * resonance * trio::kResonanceOctaves) / (std::sqrt(trio::kLowestQ) * trio::kOutputGain);
}

void TrioFX::process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
                     Shape shape, bool anySoundComingIn) {
	const Kernel::Settings settings = settingsFor(rate, depth, offset, feedback, shape);
	if (!ringOut_.startBlock(static_cast<int32_t>(buffer.size()), anySoundComingIn, tailFor(settings))) {
		kernel_.silence();
		return;
	}

	const Kernel::Settings from = fresh_ ? settings : last_;
	fresh_ = false;
	last_ = settings;
	float notch = shape == Shape::NOTCHES ? notchGain(from.resonance) : 0.f;
	float peak = 0.f;
	alignas(16) float left[kChunk];
	alignas(16) float right[kChunk];
	alignas(16) float leftBands[kChunk];
	alignas(16) float rightBands[kChunk];
	for (std::size_t at = 0; at < buffer.size(); at += kChunk) {
		const std::span<StereoSample> frames = buffer.subspan(at, std::min(kChunk, buffer.size() - at));
		const std::size_t n = frames.size();
		deluge::dsp::framesToFloat(frames, left, right);

		const float reached = static_cast<float>(at + n) / static_cast<float>(buffer.size());
		const Kernel::Settings here = at + n == buffer.size() ? settings : between(from, settings, reached);
		if (shape == Shape::BANDS) {
			kernel_.render(here, std::span<const float>{left, n}, std::span<const float>{right, n},
			               std::span<float>{left, n}, std::span<float>{right, n});
		}
		else {
			kernel_.render(here, std::span<const float>{left, n}, std::span<const float>{right, n},
			               std::span<float>{leftBands, n}, std::span<float>{rightBands, n});
			const float notchTo = notchGain(here.resonance);
			takeBands({left, n}, {right, n}, leftBands, rightBands, notch, notchTo);
			notch = notchTo;
		}

		ringOut_.fade({left, n}, {right, n}, at);
		peak = std::max(peak, deluge::dsp::floatToFrames(left, right, frames));
	}

	if (ringOut_.endBlock(peak)) {
		kernel_.silence();
	}
}
