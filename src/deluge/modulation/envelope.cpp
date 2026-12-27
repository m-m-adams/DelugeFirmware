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

#include "modulation/envelope.h"
#include "definitions_cxx.hpp"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "util/fixedpoint.h"
#include <cstring>
#include <limits>

namespace params = deluge::modulation::params;
using deluge::modulation::EnvelopeConfig;
using deluge::modulation::EnvelopeMode;
using deluge::modulation::EnvelopeShape;
using deluge::modulation::fastExp2;

Envelope::Envelope() {
}

namespace {
constexpr float kInvStageLength = 1.f / Envelope::kStageLength;

/// Level in [0, 1] -> bipolar q31 patch source value, matching the old integer envelope exactly at the ends
[[gnu::always_inline]] inline int32_t toSourceValue(float level) {
	int32_t q = q31_from_float(level); // saturates at 1
	return (q - 1073741824) << 1;
}

[[gnu::always_inline]] inline float stagePosition(uint32_t pos) {
	return static_cast<float>(pos) * kInvStageLength;
}

/// How far `rate` moves a stage's position in `numSamples`. At most a whole stage, so adding it can't overflow
[[gnu::always_inline]] inline uint32_t stageAdvance(uint32_t rate, uint32_t numSamples, float rateScale) {
	float advance = static_cast<float>(rate) * static_cast<float>(numSamples) * rateScale;
	return static_cast<uint32_t>(std::min(advance, static_cast<float>(Envelope::kStageLength)));
}
} // namespace

int32_t Envelope::render(uint32_t numSamples, uint32_t attack, uint32_t decay, uint32_t sustain, uint32_t release,
                         const EnvelopeConfig& config, int32_t followInput) {
	const auto& shape = config.shape;

	// AHD reuses the ADSR params: hold time from decay, decay time from release, and no sustain
	uint32_t hold = kStageLength; // any rate that finishes the stage in one render
	if (config.mode == EnvelopeMode::AHD) {
		// A decay stage is the time to fall 48 dB, which is long for a flat hold. An eighth of it - about the time the
		// classic decay takes to fall 6 dB - makes the hold knob feel like the decay knob. Capped so it can't overflow
		hold = (decay >= kStageLength / kAhdHoldSpeedup) ? kStageLength : decay * kAhdHoldSpeedup;
		decay = release;
		sustain = 0;
	}
	else if ((config.mode == EnvelopeMode::AR || config.mode == EnvelopeMode::MPE) && state < EnvelopeStage::RELEASE) {
		// AR slews to its level alone; MPE adds an expression input on top
		return follow(numSamples, attack, sustain, release, config,
		              (config.mode == EnvelopeMode::MPE) ? followInput : 0);
	}

	// otherwise modulating sustain with aftertouch causes un smoothed jumps downstream because params don't smooth
	// the envelope value and envelopes are rendered before other params are  calculated (including the envelopes
	// own sustain). To fix this properly we'd first patch and smooth expression to the envelope, then render the
	// envelope, then render everything else, but that seems too complicated right now. This works and doesn't make
	// a huge difference since we'd usually need to smooth it anyway
	auto smoothSustain = [&] {
		float target = q31_to_float(static_cast<int32_t>(sustain));
		float amount = std::min(static_cast<float>(numSamples) * (1.f / 512.f), 1.f);
		smoothedSustain += (target - smoothedSustain) * amount;
	};

considerEnvelopeStage:
	switch (state) {
	case EnvelopeStage::ATTACK:
		// Increment the pos *before* taking a value, so we can skip the attack section entirely with a high posIncrease
		pos += stageAdvance(attack, numSamples, config.rateScale);
		if (pos >= kStageLength) {
			pos = 0;
			setState(config.mode == EnvelopeMode::AHD ? EnvelopeStage::HOLD : EnvelopeStage::DECAY);
			goto considerEnvelopeStage;
		}
		// Never exactly 0 while attacking
		lastValue = std::max(shape.attack.rising(stagePosition(pos)) * peak, 0x1p-31f);
		break;

	case EnvelopeStage::HOLD:
		pos += stageAdvance(hold, numSamples, config.rateScale);
		if (pos >= kStageLength) {
			pos = 0;
			setState(EnvelopeStage::DECAY);
			goto considerEnvelopeStage;
		}
		lastValue = peak;
		break;

	case EnvelopeStage::DECAY:
		smoothSustain();
		lastValue = smoothedSustain + shape.decay.falling(stagePosition(pos)) * (peak - smoothedSustain);

		pos += stageAdvance(decay, numSamples, config.fallRateScale);

		if (pos >= kStageLength && !(config.mode == EnvelopeMode::AHD && startNextLoop(attack, config))) {
			setState(EnvelopeStage::SUSTAIN);
		}

		break;

	case EnvelopeStage::SUSTAIN:
		smoothSustain();
		lastValue = smoothedSustain;
		// If sustain is equal to 0, we may as well be switched off already
		if (sustain == 0) {
			setState(EnvelopeStage::OFF);
		}
		else if (ignoredNoteOff) {
			unconditionalRelease();
		}
		break;

	case EnvelopeStage::RELEASE:
		pos += stageAdvance(release, numSamples, config.fallRateScale);
		if (pos >= kStageLength) {
			setState(EnvelopeStage::OFF);
			lastValue = 0.f;
			return std::numeric_limits<int32_t>::min();
		}
		lastValue = shape.release.falling(stagePosition(pos)) * lastValuePreCurrentStage;
		break;

	case EnvelopeStage::FAST_RELEASE:
		// At least twice as fast as the release would have been
		fastReleaseIncrement = std::max(fastReleaseIncrement, stageAdvance(release, 2, config.fallRateScale));
		pos += fastReleaseIncrement * numSamples;
		if (pos >= kStageLength) {
			setState(EnvelopeStage::OFF);
			return std::numeric_limits<int32_t>::min();
		}

		// Release in a raised-cosine shape. You'd think it would have less high-frequency content than a linear
		// ramp, and it sounds about the same - though a bit better on Kody's deep bass sample
		lastValue = (0.5f + 0.5f * q31_to_float(getSine(pos + (kStageLength >> 1), 24))) * lastValuePreCurrentStage;
		break;

	default: // OFF
		return std::numeric_limits<int32_t>::min();
	}

	return toSourceValue(lastValue); // Centre the range of the envelope around 0
}

/// Starts an AHD envelope again from its attack, at the level its loop setting gives. Returns false if it's finished
bool Envelope::startNextLoop(uint32_t attack, const EnvelopeConfig& config) {
	peak *= config.loopGain();
	if (peak < kQuietestLoop) {
		return false;
	}
	pos = 0;
	setState(attack > kNoAttackRate ? EnvelopeStage::HOLD : EnvelopeStage::ATTACK);
	return true;
}

int32_t Envelope::follow(uint32_t numSamples, uint32_t attack, uint32_t sustain, uint32_t release,
                         const EnvelopeConfig& config, int32_t followInput) {
	// While the note is held we sit in SUSTAIN, whatever the level is doing, so culling treats us as a held note
	if (state != EnvelopeStage::SUSTAIN) {
		setState(EnvelopeStage::SUSTAIN);
	}

	// The input is read as stored: 0 to 1 for pressure and mod wheel, -1 to 1 for per-note MPE Y, which below centre
	// pulls the target under the level
	float level = q31_to_float(static_cast<int32_t>(sustain));
	float input = q31_to_float(followInput);
	float target = std::clamp(level + (1.f - level) * input, 0.f, 1.f);

	// How far through a full-scale stage this render takes us, at the rate for the direction we're going. Both
	// directions follow the decay's curve, so both take its scale
	uint32_t rate = (target > lastValue) ? attack : release;
	float distance = static_cast<float>(rate) * static_cast<float>(numSamples) * config.fallRateScale * kInvStageLength;

	float k = config.shape.decay.k();
	if (k > 0.f) {
		// Exponential approach: covering a full-scale stage leaves 2^-k of the gap
		lastValue = target + (lastValue - target) * fastExp2(-k * distance);
	}
	else {
		// Straight line at full scale per stage time
		float gap = target - lastValue;
		lastValue += std::clamp(gap, -distance, distance);
	}

	// The voice is freed when envelope 0 sits at exactly 0 outside attack or decay, and a level of 0 must not mean that
	lastValue = std::max(lastValue, 0x1p-31f);
	return toSourceValue(lastValue);
}

int32_t Envelope::noteOn(bool directlyToDecay, int32_t sustain, EnvelopeMode mode) {
	smoothedSustain = (mode == EnvelopeMode::AHD) ? 0.f : q31_to_float(sustain);
	ignoredNoteOff = false;
	peak = 1.f;
	pos = 0;
	lastValue = 0.f;
	// The followers (AR, MPE) get to their target on the first render even without an attack stage, since the attack
	// rate is then huge
	if (!directlyToDecay || mode == EnvelopeMode::AR || mode == EnvelopeMode::MPE) {
		setState(EnvelopeStage::ATTACK);
	}
	else {
		setState(mode == EnvelopeMode::AHD ? EnvelopeStage::HOLD : EnvelopeStage::DECAY);
		lastValue = 1.f;
	}

	return toSourceValue(lastValue); // Centre the range of the envelope around 0
}

int32_t Envelope::noteOn(uint8_t envelopeIndex, Sound* sound, Voice* voice) {
	int32_t attack = voice->paramFinalValues[params::LOCAL_ENV_0_ATTACK + envelopeIndex];
	int32_t sustain = voice->paramFinalValues[params::LOCAL_ENV_0_SUSTAIN + envelopeIndex];
	bool directlyToDecay = (attack > kNoAttackRate);

	return noteOn(directlyToDecay, sustain, sound->envelopeConfig[envelopeIndex].mode);
}

void Envelope::noteOff(uint8_t envelopeIndex, Sound* sound, ParamManagerForTimeline* paramManager, const Voice* voice) {

	if (!sound->envelopeHasSustainCurrently(envelopeIndex, paramManager, &voice->noteLocks)) {
		ignoredNoteOff = true;
	}
	else if (state < EnvelopeStage::RELEASE) { // Could we ever have already been in release state? Probably not, but
		                                       // just in case
		unconditionalRelease();
	}
}
/// resets time to give drone notes a lower likelihood of being culled, since they'll stay in sustain as they loop
void Envelope::resetTimeEntered() {
	if (state == EnvelopeStage::SUSTAIN) {
		timeEnteredState = AudioEngine::nextVoiceState++;
	}
}

void Envelope::setState(EnvelopeStage newState) {
	state = newState;
	timeEnteredState = AudioEngine::nextVoiceState++;
	if (newState == EnvelopeStage::FAST_RELEASE) {
		if (fastReleaseIncrement < 65536) {
			D_PRINTLN("fast releasing slowly");
		}
	}
}

void Envelope::unconditionalOff() {
	lastValuePreCurrentStage = lastValue;
	setState(EnvelopeStage::OFF);
}

void Envelope::unconditionalRelease(EnvelopeStage typeOfRelease, uint32_t newFastReleaseIncrement) {

	fastReleaseIncrement = newFastReleaseIncrement;

	if (state != typeOfRelease) {
		setState(typeOfRelease);
		pos = 0;
		lastValuePreCurrentStage = lastValue;
	}
}

void Envelope::resumeAttack(float oldLastValue, const EnvelopeConfig& config) {
	if (state == EnvelopeStage::ATTACK) {
		if (config.mode == EnvelopeMode::AR || config.mode == EnvelopeMode::MPE) {
			lastValue = oldLastValue; // carry on following from where the old note was
		}
		else {
			pos = static_cast<uint32_t>(config.shape.attack.risingInverse(oldLastValue) * kStageLength);
		}
	}
}

namespace deluge::modulation {
char const* envelopeModeToString(EnvelopeMode mode) {
	switch (mode) {
	case EnvelopeMode::AHD:
		return "ahd";
	case EnvelopeMode::AR:
		return "ar";
	case EnvelopeMode::MPE:
		return "mpe";
	default:
		return "adsr";
	}
}

EnvelopeMode stringToEnvelopeMode(char const* string) {
	if (!strcmp(string, "ahd")) {
		return EnvelopeMode::AHD;
	}
	if (!strcmp(string, "ar")) {
		return EnvelopeMode::AR;
	}
	if (!strcmp(string, "mpe")) {
		return EnvelopeMode::MPE;
	}
	return EnvelopeMode::ADSR;
}

char const* envelopeFollowToString(EnvelopeFollow follow) {
	return (follow == EnvelopeFollow::Y) ? "y" : "z";
}

EnvelopeFollow stringToEnvelopeFollow(char const* string) {
	return !strcmp(string, "y") ? EnvelopeFollow::Y : EnvelopeFollow::Z;
}

char const* envelopeSpeedToString(EnvelopeSpeed speed) {
	switch (speed) {
	case EnvelopeSpeed::SHORT:
		return "short";
	case EnvelopeSpeed::LONG:
		return "long";
	default:
		return "medium";
	}
}

EnvelopeSpeed stringToEnvelopeSpeed(char const* string) {
	if (!strcmp(string, "short")) {
		return EnvelopeSpeed::SHORT;
	}
	if (!strcmp(string, "long")) {
		return EnvelopeSpeed::LONG;
	}
	return EnvelopeSpeed::MEDIUM;
}
} // namespace deluge::modulation
