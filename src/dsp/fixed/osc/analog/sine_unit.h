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

#include "dsp/fixed/osc/analog/core.h"
#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/state.h"
#include <argon.hpp>
#include <cstdint>

/// @file
/// @brief The sine units, the oscillators and the warpers alike: a block in two passes, 16 samples at a time.
///
/// A sine is a long chain of steps, each waiting on the last, so 8 samples at a time (as stream_unit() renders the
/// other cores) the A9 still spends half its cycles waiting. 16 fill the waits, but the whole chain at once needs more
/// than NEON's 16 registers. So it's cut where the least crosses it, at the sine's place (sine_internal::place()), one
/// float a sample:
///  1. place_sines(): the phases, moved as the unit's phase source says, to places. The same for every sine, and all of
///     the warp's work, so a sine with no feedback skips it with one test a block.
///  2. read_sines(): the places to samples, one sample late, each vector straight to whatever takes it.
///
/// Sines have no edges, so there's nothing to band limit but a sync's restarts.
namespace deluge::dsp::fixed::analog {

/// Where an @p n sample block of a sine is read, into @p places (floats' bits: room for n rounded up to 16), its phases
/// where @p source says (a phase source, driver.h: its offsets may be in @p places). Moves @p state's phases on
template <class Source>
[[gnu::always_inline]] inline void place_sines(const sine_internal::Warp& warp, int32_t n, uint32_t increment,
                                               Source& source, UnitState& state, uint32_t* places) {
	const uint32_t phase = state.phase;
	// (Before the passes: they may write over what the source reads)
	const uint32_t ramp_end = phase + (increment * static_cast<uint32_t>(n));
	const uint32_t last_read = source.last_read(ramp_end, n);
	state.read_phase = last_read;
	state.phase = source.phase_after(ramp_end, last_read);

	const auto pass = [&]<bool kPlain>() __attribute__((always_inline)) {
		Argon<uint32_t> ramp = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment);
		const Argon<uint32_t> step{increment * 4};
		const auto put = [&](int32_t i, auto phases) __attribute__((always_inline)) {
			source.read(i, phases);
			sine_internal::place<kPlain>(warp, signed_turns(phases)).template As<uint32_t>().StoreTo(places + i);
		};
		if constexpr (kPlain) {
			for (int32_t i = 0; i < n; i += 16) {
				const Argon<uint32_t> second = ramp + step;
				const Argon<uint32_t> third = second + step;
				const Argon<uint32_t> fourth = third + step;
				put(i, Vec16<uint32_t>{{ramp, second}, {third, fourth}});
				ramp = fourth + step;
			}
		}
		else {
			// The warp's chain spills with 16 going at once, which costs more than the waits it fills
			for (int32_t i = 0; i < n; i += 8) {
				const Argon<uint32_t> second = ramp + step;
				put(i, Vec8<uint32_t>{ramp, second});
				ramp = second + step;
			}
		}
	};
	if (warp.none) {
		pass.template operator()<true>();
	}
	else {
		pass.template operator()<false>();
	}
}

/// place_sines() on a plain ramp, out of line: the warpers' and the unwarped oscillators'
[[gnu::noinline]] inline void place_sines_on_ramp(const sine_internal::Warp& warp, int32_t n, uint32_t increment,
                                                  UnitState& state, uint32_t* places) {
	PlainRamp ramp;
	place_sines(warp, n, increment, ramp, state, places);
}
/// And FM'd, by the offsets in @p places
[[gnu::noinline]] inline void place_sines_offset(const sine_internal::Warp& warp, int32_t n, uint32_t increment,
                                                 UnitState& state, uint32_t* places) {
	StoredOffsets offsets{places};
	place_sines(warp, n, increment, offsets, state, places);
}

/// The sine core @p C read at an @p n sample block's @p places, one sample late: the output samples to
/// @p consume(i, samples), the block's samples i to i + 3, in order. @p held is the last block's last sample; returns
/// this one's, for the caller to hold. @p consume may write over the places it's given the samples of.
/// @tparam kWhole Whether to go 16 at a time to the end, past n with whatever's there (room for n rounded up to 16).
/// Otherwise the last few go 4 at a time (n rounded up to 4)
template <class C, bool kWhole, class Consume>
[[gnu::always_inline]] inline float read_sines(const typename C::Coeffs& coeffs, int32_t n, const uint32_t* places,
                                               float held, Consume&& consume) {
	const uint32_t last = places[n - 1];
	Argon<float> before{held}; // the last vector rendered (only its lane 3 is read)
	int32_t i = 0;
	for (; i + (kWhole ? 0 : 12) < n; i += 16) {
		const Vec16<float> now = C::read(coeffs, Vec16<uint32_t>::Load(places + i).template As<float>());
		consume(i, Vec8<float>{before.Extract<3>(now.a.a), now.a.a.template Extract<3>(now.a.b)});
		consume(i + 8, Vec8<float>{now.a.b.template Extract<3>(now.b.a), now.b.a.template Extract<3>(now.b.b)});
		before = now.b.b;
	}
	if constexpr (!kWhole) {
		for (; i < n; i += 4) {
			const Argon<float> now = C::read(coeffs, Argon<uint32_t>::Load(places + i).As<float>());
			consume(i, before.Extract<3>(now));
			before = now;
		}
	}
	Argon<float> end = C::read(coeffs, Argon<uint32_t>{last}.As<float>());
	return end.GetLane<0>();
}

/// Sine oscillator samples into an output, as render_unit_into()'s: @p places read, at @p gain (and, with
/// @p kMultiplied, times @p multipliers: a ring warper's), onto @p onto. Returns the sample to hold
template <class C, bool kMultiplied>
[[gnu::noinline]] float write_sines(int32_t* out, int32_t n, const typename C::Coeffs& coeffs, const uint32_t* places,
                                    float held, OutputGain gain, const float* multipliers, const int32_t* onto) {
	StreamedRamp levels{gain};
	return read_sines<C, false>(
	    coeffs, n, places, held, [&]<class V>(int32_t i, V samples) __attribute__((always_inline)) {
		    V level = levels.next<V>();
		    if constexpr (kMultiplied) {
			    level = level * V::Load(multipliers + i);
		    }
		    using Q = VecLike<V, int32_t>;
		    ((samples * level).template ConvertTo<int32_t>() + Q::Load(onto + i)).StoreTo(out + i);
	    });
}

} // namespace deluge::dsp::fixed::analog
