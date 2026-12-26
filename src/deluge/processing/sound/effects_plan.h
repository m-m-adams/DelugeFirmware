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
#pragma once

#include <cstdint>

// What a sound's render does to its voices' mix, decided once a render, before any of it is done: which effects are on,
// and which of those can work on one channel because both would be the same. Sound::render() makes it and follows it.

/// A sound's effects, in the order they run
enum class EffectStage : uint8_t {
	DISTORTION, ///< bitcrush and decimation
	MOD_FX,
	EQ,
	DELAY,
	STUTTER,
	WIDTH,
};
constexpr int32_t kNumEffectStages = 6;

/// A set of effect stages, one bit each
class EffectStages {
public:
	constexpr EffectStages() = default;
	constexpr void set(EffectStage stage, bool on = true) { bits_ |= static_cast<uint8_t>(on) << bit(stage); }
	constexpr void clear(EffectStage stage) { bits_ &= ~(1u << bit(stage)); }
	[[nodiscard]] constexpr bool has(EffectStage stage) const { return ((bits_ >> bit(stage)) & 1) != 0; }
	[[nodiscard]] constexpr bool any() const { return bits_ != 0; }
	constexpr bool operator==(const EffectStages&) const = default;

private:
	static constexpr uint32_t bit(EffectStage stage) { return static_cast<uint32_t>(stage); }
	uint8_t bits_{0};
};

struct EffectsPlan {
	EffectStages on;     ///< the stages to run
	EffectStages inMono; ///< of those, the ones to run on one channel. They come before any others
	bool panFirst;       ///< pan before the first stage; otherwise any pan is left to the output pass
	bool stereoOut;      ///< whether what reaches the output pass is stereo
};

/// @param on The effects that are on
/// @param monoCapable The ones that would do just the same to two equal channels, and can work on one
/// @param voicesInStereo Whether the voices' mix is stereo
/// @param panning Whether it's still to be panned. The pan comes before the effects, which mostly aren't linear
constexpr EffectsPlan planEffects(EffectStages on, EffectStages monoCapable, bool voicesInStereo, bool panning) {
	EffectsPlan plan{.on = on, .inMono = {}, .panFirst = panning && on.any(), .stereoOut = voicesInStereo};
	if (!on.any()) {
		return plan;
	}
	plan.stereoOut |= plan.panFirst;
	for (int32_t s = 0; s < kNumEffectStages && !plan.stereoOut; s++) {
		const auto stage = static_cast<EffectStage>(s);
		if (!on.has(stage)) {
			continue;
		}
		if (stage == EffectStage::WIDTH) {
			plan.on.clear(stage); // Two equal channels have no side to scale
		}
		else if (monoCapable.has(stage)) {
			plan.inMono.set(stage);
		}
		else {
			plan.stereoOut = true;
		}
	}
	return plan;
}
