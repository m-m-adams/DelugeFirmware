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

#include "dsp/stereo_sample.h"
#include <cstddef>
#include <cstdint>
#include <span>

/// @brief A delay with a fixed buffer, written at the sample rate, and a read head that moves along it.
/// @details Changing the delay time only moves the head, so modulating it costs an interpolated read and nothing else:
/// the buffer never changes size or speed, unlike DelayBuffer's. The pitch bends while the head moves, and is back to
/// normal as soon as it stops.
///
/// The head chases the time it's asked for. It glides there for as long as that sounds like a glide, and crossfades
/// for anything further (a new sync setting, a square LFO), which would otherwise be a loud chirp.
class MovingHeadDelay {
public:
	/// The buffer is a power of two long, so that positions, held as 17.15 fixed point, wrap by themselves.
	static constexpr uint32_t kSizeMagnitude = 17;
	static constexpr uint32_t kSize = 1 << kSizeMagnitude; ///< 2.97 seconds: 1MB

	/// The interpolation reads two samples either side of the head, all of which must have been written.
	static constexpr float kMinDelay = 4;
	static constexpr float kMaxDelay = kSize - 4;

	/// How quickly the head closes in on a new delay time. Short enough for vibrato to get through, long enough to
	/// smooth out a param's steps
	static constexpr int32_t kGlideSamples = 441;
	/// The fastest the head moves, in samples per sample: speeds playback up to 4x, or runs it backwards at 2x
	static constexpr int32_t kMaxHeadSpeed = 3;
	/// Any further than this and the head crossfades to its new position (50ms at full speed)
	static constexpr int32_t kLongestGlide = kMaxHeadSpeed * 2205;
	static constexpr int32_t kCrossfadeSamples = 512;
	/// Once the time has been still for this long, the head stops on a whole sample, where there's no need to
	/// interpolate and so repeats lose no treble
	static constexpr int32_t kSettleSamples = 2048;

	struct Controls {
		float delay;    ///< In samples. Limited to kMinDelay to kMaxDelay
		float feedback; ///< 1 repeats forever
		float mix;      ///< 0 is only the input, 1 only the delay, and at 0.5 both are at full level
		/// The level normal signals peak at. Feedback is gently limited 12dB above it, so more than 1 is safe
		float unit;
		bool pingPong;
	};

	MovingHeadDelay() = default;
	~MovingHeadDelay() { discard(); }
	MovingHeadDelay(const MovingHeadDelay&) = delete;
	MovingHeadDelay& operator=(const MovingHeadDelay&) = delete;

	/// Gets the buffer, and starts from silence. @return false if there's no memory for it
	bool init();
	void discard();
	[[nodiscard]] constexpr bool isActive() const { return buffer_ != nullptr; }

	/// Render in place. Does nothing unless active
	void process(std::span<StereoSample> audio, const Controls& controls);

	/// Where the head is now, in samples behind the input
	[[nodiscard]] constexpr float currentDelay() const { return static_cast<float>(head_) / kOne; }

private:
	static constexpr uint32_t kFractionBits = 32 - kSizeMagnitude;
	static constexpr uint32_t kOne = 1 << kFractionBits; ///< One sample, as a position
	/// The first and last few samples are repeated at the other end, so that a read never has to wrap part way
	static constexpr uint32_t kNumGuardSamples = 3;

	/// How the gains move over a block: dry, wet and feedback, then one unused
	struct Gains {
		float now[4];
		float step[4];
	};

	int32_t moveHead(float delay, int32_t numSamples);

	template <bool pingPong, bool interpolating>
	void render(StereoSample* audio, int32_t numSamples, uint32_t headStep, Gains& gains, float limit);
	template <bool pingPong>
	void renderCarefully(StereoSample* audio, int32_t numSamples, uint32_t headStep, Gains& gains, float limit);
	template <bool pingPong>
	void renderBlock(std::span<StereoSample> audio, uint32_t headStep, Gains& gains, float limit);

	/// Interleaved floats. Sample n is at n + 1, as the guards go one before and two after
	float* buffer_ = nullptr;
	uint32_t writePos_ = 0;
	uint32_t numWritten_ = 0; ///< Stops at kSize. The buffer isn't cleared, so anything older than this is junk

	uint32_t head_ = 0;    ///< How far behind writePos_ the head is, as a position
	uint32_t oldHead_ = 0; ///< The one being faded out
	int32_t fadeSamplesLeft_ = 0;

	float lastDelay_ = 0;
	int32_t samplesSinceDelayChanged_ = 0;

	bool gainsValid_ = false;
	float lastGains_[3]{};
	float lowpass_[2]{};
};
