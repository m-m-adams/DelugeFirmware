/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "io/debug/log.h"
#include "model/sync.h"
#include "util/fixedpoint.h"
#include "util/waves.h"

class LFOConfig {
public:
	LFOConfig() : waveType(LFOType::TRIANGLE), syncType(SYNC_TYPE_EVEN), syncLevel(SYNC_LEVEL_NONE) {}
	LFOConfig(LFOType type) : waveType(type), syncType(SYNC_TYPE_EVEN), syncLevel(SYNC_LEVEL_NONE) {}
	LFOType waveType;
	SyncType syncType;
	SyncLevel syncLevel;
};

class LFO {
public:
	LFO() = default;
	uint32_t phase{0};
	int32_t holdValue{0};
	int32_t target{0};
	int32_t speed{0};
	float steadySpeed{0}; // of the warbles after 1.3's, per sample
	void setLocalInitialPhase(const LFOConfig& config);
	void setGlobalInitialPhase(const LFOConfig& config, bool reset_state = false);
	[[gnu::always_inline]] int32_t render(int32_t numSamples, LFOConfig& config, uint32_t phaseIncrement) {
		return render(numSamples, config.waveType, phaseIncrement);
	}
	[[gnu::always_inline]] int32_t render(int32_t numSamples, LFOType waveType, uint32_t phaseIncrement) {
		int32_t value;
		switch (waveType) {
		case LFOType::SAW:
			value = static_cast<int32_t>(phase);
			break;

		case LFOType::SQUARE:
			value = getSquare(phase);
			break;

		case LFOType::SINE:
			value = getSine(phase);
			break;

		case LFOType::TRIANGLE:
			value = getTriangle(phase);
			break;

		case LFOType::SAMPLE_AND_HOLD:
			if ((phase == 0) || (phase + phaseIncrement * numSamples < phase)) {
				value = CONG;
				holdValue = value;
			}
			else {
				value = holdValue;
			}
			break;

		case LFOType::RANDOM_WALK: {
			uint32_t range = 4294967295u / 20;
			if (phase == 0) {
				value = (range / 2) - CONG % range;
				holdValue = value;
			}
			else if (phase + phaseIncrement * numSamples < phase) {
				// (holdValue / -16) adds a slight bias to make the new value move
				// back towards zero modulation the further holdValue has moved away
				// from zero. This is probably best explained by showing the edge
				// cases:
				// holdValue == 8 * range => (holdValue / -16) + (range / 2) == 0 =>
				// next holdValue <= current holdValue
				// holdValue == 0 => (holdValue / -16) + (range / 2) == range / 2 =>
				// equal chance for next holdValue smaller or lager than current
				// holdValue == -8 * range => (holdValue / -16) + (range / 2) ==
				// range => next holdValue >= current holdValuie
				holdValue = add_saturate((holdValue / -16) + (range / 2) - CONG % range, holdValue);
				value = holdValue;
			}
			else {
				value = holdValue;
			}
			break;
		}
		default: { // the warbles
			phaseIncrement *= 2;
			if (waveType == LFOType::WARBLER) {
				warble(numSamples, phaseIncrement);
			}
			else {
				steadyWarble(numSamples, phaseIncrement, waveType);
			}
			value = holdValue;
		}
		}

		phase += phaseIncrement * numSamples;
		return value;
	}
	/// 1.3's warble. Its glide is slower the longer the block is, so it changes with the CPU load
	void warble(int32_t numSamples, uint32_t phaseIncrement) {
		if (phase + phaseIncrement * numSamples < phase) {
			target = CONG;
			speed = 0;
		}
		// this is a second order filter - the rate that the held value approaches the target is filtered instead of
		// the difference. It makes a nice smooth random curve since the derivative is 0 at the start and end
		const auto targetSpeed = static_cast<int32_t>(static_cast<uint32_t>(target) - static_cast<uint32_t>(holdValue));
		speed = speed + numSamples * (multiply_32x32_rshift32(targetSpeed, phaseIncrement >> 8));
		holdValue = add_saturate(holdValue, speed);
	}
	/// What 1.3's does with blocks of 32, whatever the block. Float, as a sample's step at a slow
	/// rate is too small for the fixed point above
	void steadyWarble(int32_t numSamples, uint32_t phaseIncrement, LFOType type) {
		if (phase + phaseIncrement * numSamples < phase) {
			target = CONG;
			steadySpeed = 0;
		}
		const auto increment = static_cast<float>(phaseIncrement);
		float spring = increment * (0x1p-40f / 32);
		if (type != LFOType::WARBLER_A_WRAP) {
			// Nearly A at slow rates. At fast ones the glides speed up as much as the draws do, so it keeps its depth.
			// Halfway between is 0.41 Hz, or 20 on the rate knob
			constexpr float kHalfway = 2 * 0.4123f / 44100 * 0x1p32f;
			spring *= 1 + increment / kHalfway;
		}
		spring = std::min(spring, 1e-4f); // about as tight as a block of 128 samples can follow
		const auto length = static_cast<float>(numSamples);
		// In 1.3 the distance wraps when it's over full scale, which holds it at a limit at times
		const auto distance =
		    type == LFOType::WARBLER_C
		        ? subtract_saturate(target, holdValue)
		        : static_cast<int32_t>(static_cast<uint32_t>(target) - static_cast<uint32_t>(holdValue));
		steadySpeed += length * spring * static_cast<float>(distance);
		const float step = std::clamp(steadySpeed * length, -2147483520.f, 2147483520.f);
		holdValue = add_saturate(holdValue, static_cast<int32_t>(step));
	}

	void tick(int32_t numSamples, uint32_t phaseIncrement) {
		// Note: if this overflows and we're using S&H or RANDOM_WALK, the
		// next render() won't know it has overflown. Probably not an issue.
		phase += phaseIncrement * numSamples;
	}
};
