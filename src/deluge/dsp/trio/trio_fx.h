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

#include "dsp/float/filter/bandpass_trio_neon.h"
#include "dsp/ring_out.h"
#include "dsp/stereo_sample.h"

#include <cstdint>
#include <span>

/// @brief The Trio mod FX: next's deluge.fx.trio slot kind (three resonant band-passes, spread and warbled) as one of
/// main's mod FX types. A shim: the DSP is the shared kernel (dsp/float/filter/bandpass_trio.h); this maps main's
/// mod FX params onto its four knobs and carries main's q31 buffer through it in float.
/// @details The params, as next's kind names them:
/// - frequency: mod FX rate (patched in a sound), its ±8 octaves of knob mapped to the centre band's 16 Hz – 20 kHz.
/// - spread: mod FX depth (patched in a sound), its knob 0 to full.
/// - resonance: mod FX feedback, its knob 0 to full.
/// - movement: mod FX offset, its knob 0 to full.
/// Rate and depth are the patched pair, so frequency and spread are the gold knobs' and take patch cables. Fully
/// wet: next's kind has a dry/wet, main's mod FX have none.
///
/// Trio inverted is main's own: the same bands taken away from the input, so each leaves a notch. It's the phase
/// reversed side of the QUALITY knob on Whimsical Raps' Three Sisters, where what the filters reject comes back at the
/// opposite phase to what they pass and the two cancel at each filter's frequency. The bands sum as they do there, so
/// how they overlap matters: wide or close together, where they add up to more than the input, the sum comes out
/// louder and upside down between the notches. Its knobs are the trio's, but for the resonance:
/// - width: mod FX feedback. 0 leaves thin notches in an otherwise dry sound, full takes out most of it.
class TrioFX {
public:
	using Kernel = deluge::dsp::fp::BandpassTrio;

	enum class Shape : uint8_t {
		BANDS,   ///< The trio: only the three bands.
		NOTCHES, ///< Trio inverted: the input less the three bands.
	};

	/// The resonance the narrowest notches have, a Q of 8: any thinner and they can't be heard.
	static constexpr float kNotchResonance = 4.f / deluge::dsp::fp::trio::kResonanceOctaves;

	TrioFX() { kernel_.configure(44100.f); }

	/// Silences the filters and restarts the movement.
	void reset() {
		kernel_.reset();
		ringOut_.reset();
		fresh_ = true;
	}

	/// The kernel's settings for main's mod FX values: @p rate (frequency) and @p depth (spread) their final (patched)
	/// values, @p offset (movement) and @p feedback (resonance) the unpatched knobs.
	[[nodiscard]] static Kernel::Settings settingsFor(int32_t rate, int32_t depth, q31_t offset, q31_t feedback,
	                                                  Shape shape = Shape::BANDS);

	/// How long the trio rings once its input stops, at @p settings: its lowest band (at the bottom of its movement)
	/// ringing down from above full scale to about −120 dB, then the fade; at most RingOut::kMaxSamples.
	[[nodiscard]] static int32_t tailFor(const Kernel::Settings& settings);

	/// One block, in place. A knob change glides across the whole block.
	void process(std::span<StereoSample> buffer, int32_t rate, int32_t depth, q31_t offset, q31_t feedback, Shape shape,
	             bool anySoundComingIn);

	/// @return How long the trio may still ring, from now: 0 once it has gone quiet.
	[[nodiscard]] int32_t getSamplesToShutdown() const { return ringOut_.getSamplesToShutdown(); }

private:
	/// What the kernel's output is scaled by to bring each band back to its level in the input.
	[[nodiscard]] static float notchGain(float resonance);

	Kernel kernel_;
	Kernel::Settings last_{}; ///< The last block's settings, which the next block glides from.
	bool fresh_ = true;       ///< No block yet since a reset: the next takes its settings at once.
	deluge::dsp::RingOut ringOut_;
};
