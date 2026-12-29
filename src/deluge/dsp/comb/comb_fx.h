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

#include "definitions_cxx.hpp"
#include "dsp/ring_out.h"
#include "dsp/stereo_sample.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// @brief The Comb mod FX: a resonant, tuned comb filter, in stereo. The input goes round a loop a period long, so
/// what it holds at the comb's frequency and its harmonics builds up and rings, as a string would.
/// @details An adaptation of the physical engine's string (dsp/fixed/osc/physical/string.h): the same float delay line,
/// read through four cubic Lagrange taps and played four samples at a time, with the input's lows kept out of the loop
/// by a high pass ahead of it rather than one inside. What's different is that everything glides: the delay, the
/// feedback and the input's level each move every sample, so sweeping or automating them doesn't step. A string settles
/// on taps for a block; a comb works them out for each sample while its delay is moving.
///
/// The params:
/// - frequency: mod FX rate (patched in a sound). A step of the menu is a whole tone, its centre is 440 Hz, and it runs
///   from 24 Hz to 7.9 kHz.
/// - feedback: mod FX depth (patched in a sound), its knob 0 (no effect: what comes in goes out) to ringing for
/// seconds.
/// - damping: mod FX feedback, its knob 0 (bright) to full (little rings but the first few harmonics).
/// - spread: mod FX offset. At its centre both channels are tuned alike. Either way from there tunes one up and the
///   other down, by up to 6 semitones each.
/// Rate and depth are the patched pair, so frequency and feedback are the gold knobs' and take patch cables.
class CombFX {
public:
	/// What the knobs ask for.
	struct Settings {
		float pitch = 0.f;    ///< The comb's frequency, octaves from 440 Hz.
		float feedback = 0.f; ///< [0, 1]: the feedback knob. The loop's gain is loopGain() of it.
		float damping = 0.f;  ///< [0, 1].
		float spread = 0.f;   ///< [−1, 1]: how far apart the channels are tuned, the right the higher above 0.
		bool operator==(const Settings&) const = default;
	};

	static constexpr float kLowestPitch = -25.f / 6.f; ///< 24.5 Hz
	static constexpr float kHighestPitch = 25.f / 6.f; ///< 7.9 kHz
	/// The most the loop's gain gets to: a 440 Hz comb then takes about 8 s to fall by 60 dB.
	static constexpr float kMostLoopGain = 0.998f;

	/// The settings for main's mod FX values: @p rate (frequency) and @p depth (feedback) their final (patched) values,
	/// @p offset (spread) and @p feedback (damping) the unpatched knobs.
	[[nodiscard]] static Settings settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback);

	/// The loop's gain at a feedback knob of @p feedback. It rises fast at first, so the ring lengthens evenly.
	[[nodiscard]] static float loopGain(float feedback);

	/// Silences the loop. The next block takes its settings at once.
	void reset();

	/// One block, in place.
	void process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
	             bool anySoundComingIn);

	/// @return How long the comb may still ring, from now: 0 once it has gone quiet.
	[[nodiscard]] int32_t getSamplesToShutdown() const { return ringOut_.getSamplesToShutdown(); }

private:
	/// A block is carried through the loop this many samples at a time (two float buffers of it on the stack).
	static constexpr std::size_t kChunk = 64;
	/// Each channel's delay line is a ring of this many samples. The taps, which are contiguous, can run off its end,
	/// and a store of four can start anywhere, so copies of its ends are kept past them.
	static constexpr uint32_t kLength = 2048;
	static constexpr uint32_t kFront = 4;
	static constexpr uint32_t kBack = 12;
	/// The delays the taps can play: four samples are worked out at once, so the nearest tap has to be 4 back.
	static constexpr float kShortestDelay = 5.f;
	static constexpr float kLongestDelay = static_cast<float>(kLength - 16);

	/// What the loop runs on.
	struct Coefficients {
		std::array<float, 2> delay; ///< Each channel's, in samples: its period less what the damping's filter adds.
		float gain;                 ///< The loop's.
		float input;                ///< What the input's turned down by, so a ringing comb stays near its level.
		float damping;              ///< The one pole of the low pass in the loop.
		float highPass;             ///< The one pole of the high pass ahead of it.
	};

	/// A channel's memory, but for its line.
	struct Channel {
		float damped = 0.f; ///< The damping's low pass.
		float lows = 0.f;   ///< The input's lows, which the high pass takes off.
	};

	[[nodiscard]] static Coefficients coefficientsFor(const Settings& settings);

	/// Runs one channel over @p samples, going from @p from's coefficients towards @p to's, reaching them in
	/// 1 / @p perSample samples. @p write is where in the line the samples go.
	template <bool kMoving>
	void render(std::span<float> samples, std::size_t channel, const Coefficients& from, const Coefficients& to,
	            float at, float perSample, uint32_t write);

	void silence();

	alignas(16) std::array<std::array<float, kFront + kLength + kBack>, 2> lines_{};
	std::array<Channel, 2> channels_{};
	Settings now_{};              ///< Where the knobs have been followed to.
	Coefficients coefficients_{}; ///< For now_.
	uint32_t write_ = 0;          ///< Where the next sample goes in the ring.
	bool fresh_ = true;           ///< No block yet since a reset.
	bool silent_ = true;          ///< The lines and channels are all 0.
	deluge::dsp::RingOut ringOut_;
};
