/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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
#include "dsp/convolution/impulse_response_processor.h"
#include "dsp/delay/delay_buffer.h"
#include "dsp/delay/moving_head_delay.h"
#include "model/sync.h"

#include <cstdint>
#include <span>

enum class DelayType : uint8_t {
	DIGITAL,
	ANALOG,
	/// MovingHeadDelay. The others' amount is both the repeats' level and their feedback. This one's is only the level,
	/// as a balance with the input, and the feedback is a param of its own (UNPATCHED_DELAY_FEEDBACK)
	MOVING_HEAD,
};

class Delay {
public:
	struct State {
		bool doDelay;
		int32_t userDelayRate;
		int32_t delayFeedbackAmount;
		int32_t analog_saturation = 8;
		int32_t movingHeadFeedback = 0; ///< Only for MOVING_HEAD: 1 << 30 repeats forever, as for delayFeedbackAmount
		float unit = 4194304.f;         ///< Only for MOVING_HEAD: see MovingHeadDelay::Controls
	};

	Delay() = default;
	Delay(const Delay& other) = delete;

	// was originally cloneFrom
	Delay& operator=(const Delay& rhs) {
		pingPong = rhs.pingPong;
		type = rhs.type;
		syncLevel = rhs.syncLevel;
		syncType = rhs.syncType;
		return *this;
	}

	[[nodiscard]] constexpr bool isActive() const {
		return primaryBuffer.isActive() || secondaryBuffer.isActive() || movingHead.isActive();
	}

	void informWhetherActive(bool newActive, int32_t userDelayRate = 0);
	void copySecondaryToPrimary();
	void copyPrimaryToSecondary();
	void initializeSecondaryBuffer(int32_t newNativeRate, bool makeNativeRatePreciseRelativeToOtherBuffer);
	/// Set workingState's amount and feedback, from the final value of the amount and the value of the feedback param
	void setupAmounts(State& workingState, int32_t amount, int32_t feedbackParam, bool shouldLimitFeedback) const;
	void setupWorkingState(State& workingState, uint32_t timePerInternalTickInverse, bool anySoundComingIn = true);
	void discardBuffers();
	void setTimeToAbandon(const State& workingState, int32_t feedback);
	void hasWrapped();

	DelayBuffer primaryBuffer;
	DelayBuffer secondaryBuffer;
	MovingHeadDelay movingHead;
	ImpulseResponseProcessor ir_processor;

	uint32_t countCyclesWithoutChange;
	int32_t userRateLastTime;
	bool pingPong = true;
	DelayType type = DelayType::DIGITAL;

	SyncType syncType = SYNC_TYPE_EVEN;

	// Basically, 0 is off, max value is 9. Higher numbers are shorter intervals (higher speed).
	SyncLevel syncLevel = SYNC_LEVEL_16TH;

	int32_t sizeLeftUntilBufferSwap;

	int32_t postLPFL;
	int32_t postLPFR;

	int32_t prevFeedback = 0;

	uint8_t repeatsUntilAbandon = 0; // 0 means never abandon

	void process(std::span<StereoSample> buffer, const State& delayWorkingState);

private:
	void setupMovingHead(State& workingState, bool mightDoDelay, bool anySoundComingIn);
	void processMovingHead(std::span<StereoSample> buffer, const State& delayWorkingState);
	// Only for MOVING_HEAD
	int32_t samplesSinceRepeat = 0;
	int32_t samplesTurnedDown = 0; ///< How long the amount's been at 0
	void prepareToBeginWriting();
	[[nodiscard]] constexpr int32_t getAmountToWriteBeforeReadingBegins() const { return secondaryBuffer.size(); }
};
