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
#include <algorithm>
#include <cmath>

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
	// At slow rates a warble's speed changes by only a few units a sample, so it's kept with more bits
	static constexpr int32_t kSpeedBits = 5;
	static constexpr uint32_t kRandomScaleOne = uint32_t{1} << (24 + kSpeedBits);
	int32_t speed{0};
	// of a warble's spring constant: it slides from the last pick to the next by the time of the pick after
	uint32_t lastRandomScale{kRandomScaleOne};
	uint32_t nextRandomScale{kRandomScaleOne};
	float lastOctave{0};
	float nextOctave{0};
	static constexpr double kRampPicksPerSecond = 2;
	uint32_t rampPhase{0};
	float squaredSpeed{0};
	LFOType lastWarble{LFOType::WARBLER};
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
			warble(numSamples, phaseIncrement, waveType);
			value = holdValue;
		}
		}

		phase += phaseIncrement * numSamples;
		return value;
	}
	void warble(int32_t numSamples, uint32_t phaseIncrement, LFOType type = LFOType::WARBLER) {
		if (type != lastWarble) {
			speed = 0; // its units differ
			squaredSpeed = 0;
			lastWarble = type;
		}
		if (type == LFOType::WARBLER_1_3 || type == LFOType::WARBLER_MAIN) {
			oldWarble(numSamples, phaseIncrement, type == LFOType::WARBLER_MAIN);
			return;
		}
		const bool allThree = type == LFOType::WARBLER_ALL_THREE;
		const bool halfSpeedRamp = type == LFOType::WARBLER_HALF_SPEED_RAMP;
		const bool halfSpeed = allThree || halfSpeedRamp || type == LFOType::WARBLER_HALF_SPEED;
		const bool exponential = allThree || type == LFOType::WARBLER_EXPONENTIAL;
		const bool squaredMorePicks = type == LFOType::WARBLER_RATE_SQUARED_MORE_PICKS;
		const bool squared = squaredMorePicks || type == LFOType::WARBLER_RATE_SQUARED;
		const bool morePicks = allThree || squaredMorePicks || type == LFOType::WARBLER_MORE_PICKS;

		const uint32_t nextPhase = phase + phaseIncrement * numSamples;
		const bool draw = nextPhase < phase;
		if (draw) {
			// The glide can swing as far past the target as it started short of it. Halfway between where it is and a
			// random value, even the far end of that swing is in range, so the limits don't flatten it
			target = holdValue / 2 + static_cast<int32_t>(CONG) / 2;
			speed = 0;
			squaredSpeed = 0;
		}

		// How far it is from the last random scale to the next
		bool pick = draw;
		uint32_t pickPhase = nextPhase;
		if (morePicks) {
			constexpr uint32_t kPicksPerTarget = 4;
			pickPhase = nextPhase * kPicksPerTarget;
			pick = pickPhase < phase * kPicksPerTarget;
		}
		else if (halfSpeedRamp || type == LFOType::WARBLER_RAMP) {
			// A fixed number of picks a second on top of one per target. That's many per target at slow rates, and
			// next to nothing at fast ones
			constexpr uint32_t kExtraPicks = kRampPicksPerSecond * 4294967296.0 / 44100;
			pickPhase = rampPhase + (phaseIncrement + kExtraPicks) * numSamples;
			pick = pickPhase < rampPhase;
			rampPhase = pickPhase;
		}
		if (pick) {
			// Without this every sweep takes the same time. A glide's speed goes by the root of its spring constant, so
			// it runs from 4 times slower to twice as fast, or half that
			const float lowestOctave = halfSpeed ? -6 : -4;
			constexpr float kOctaves = 6;
			lastOctave = nextOctave;
			nextOctave = lowestOctave + kOctaves * static_cast<float>(CONG) * 0x1p-32f;
			lastRandomScale = nextRandomScale;
			nextRandomScale = static_cast<uint32_t>(std::exp2(nextOctave) * kRandomScaleOne);
		}
		// sliding varies the length of every sweep, where a jump at each pick leaves those between picks alike
		uint32_t randomScale;
		if (exponential) {
			// 2^x within 0.3%: this runs every sample in the mod FX
			const float x = lastOctave + (nextOctave - lastOctave) * static_cast<float>(pickPhase) * 0x1p-32f + 8;
			const auto whole = static_cast<int32_t>(x);
			const float part = x - static_cast<float>(whole);
			randomScale = static_cast<uint32_t>((1 + part * (0.6565f + 0.3435f * part)) * (kRandomScaleOne >> 8))
			              << whole;
		}
		else {
			const auto scaleChange = static_cast<int32_t>(nextRandomScale - lastRandomScale);
			randomScale = lastRandomScale + (multiply_32x32_rshift32(scaleChange, pickPhase >> 1) << 1);
		}
		if (squared) {
			// Glides then speed up as much as the draws do, so the movement has the same shape at every rate. It's the
			// shape the others have with the rate knob at 25, 1.25 Hz, where the spring constants are the same. Float,
			// as the slowest is too small for the fixed point below
			constexpr float kSameAt = 2 * 1.25f / 44100 * 0x1p32f;
			const auto increment = static_cast<float>(phaseIncrement);
			const float spring = std::min(increment * (increment / kSameAt) * static_cast<float>(randomScale)
			                                  * (0x1p-40f / kRandomScaleOne),
			                              1e-4f);
			squaredSpeed +=
			    static_cast<float>(numSamples) * spring * static_cast<float>(subtract_saturate(target, holdValue));
			const float step = std::clamp(squaredSpeed * static_cast<float>(numSamples), -2147483520.f, 2147483520.f);
			holdValue = add_saturate(holdValue, static_cast<int32_t>(step));
			return;
		}
		// the rate sets the spring constant, and each pick scales it. This is phaseIncrement * randomScale >> 8, with
		// kSpeedBits more bits. The limit, 1/10000, is about as tight as a block of 128 samples can follow
		constexpr uint32_t kMaxSpringConstant = (uint64_t{1} << (32 + kSpeedBits)) / 10000;
		const auto springConstant =
		    static_cast<int32_t>(std::min(multiply_u32xu32_rshift32(phaseIncrement, randomScale), kMaxSpringConstant));
		// this is a second order filter - the rate that the held value approaches the target is filtered instead of
		// the difference. It makes a nice smooth random curve since the derivative is 0 at the start and end
		// The distance can be over full scale. Wrapping it would push a value near a limit further into it, to stick
		// there
		int32_t targetSpeed = subtract_saturate(target, holdValue);
		speed = speed + numSamples * multiply_32x32_rshift32(targetSpeed, springConstant);
		// speed is per sample, so the step covers the whole block. At fast rates that doesn't fit in 32 bits
		holdValue = add_saturate(holdValue, multiply_saturate(speed >> kSpeedBits, numSamples));
	}

	/// 1.3's warble, whose glide was slower the longer the block, or main's
	void oldWarble(int32_t numSamples, uint32_t phaseIncrement, bool main) {
		if (phase + phaseIncrement * numSamples < phase) {
			target = CONG;
			speed = 0;
		}
		const auto targetSpeed = static_cast<int32_t>(static_cast<uint32_t>(target) - static_cast<uint32_t>(holdValue));
		speed = speed + numSamples * (multiply_32x32_rshift32(targetSpeed, phaseIncrement >> 8));
		holdValue = add_saturate(holdValue, main ? multiply_saturate(speed, numSamples) : speed);
	}

	void tick(int32_t numSamples, uint32_t phaseIncrement) {
		// Note: if this overflows and we're using S&H or RANDOM_WALK, the
		// next render() won't know it has overflown. Probably not an issue.
		phase += phaseIncrement * numSamples;
	}
};
