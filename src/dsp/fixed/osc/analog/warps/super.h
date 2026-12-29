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

#include "dsp/core/neon_estimates.h"
#include "dsp/fixed/osc/analog/cores/saw.h"
#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/cores/square.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/warp.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace deluge::dsp::fixed::analog {

/// Super: a supersaw of whatever its oscillator plays. Six copies of the oscillator's wave, each a little out of tune,
/// around the oscillator itself.
///
/// - Its ratio (WarperSetup::ratio) is the copies' pitch, as FM's: 1 is around the oscillator, 2 a swarm an octave
///   above it, 0.5 one below.
/// - Colour is the mix, ramped across the block: each copy's level against the oscillator's, from none at 0 to the
///   same at 1. The whole is kept at the oscillator's loudness, as waves out of step add up (by their power).
/// - Shape is the detune: the outermost copies kMostDetune · shape² either side of the ratio.
/// - Its phase is where the copies start: each a golden ratio of a cycle on from the last, so a retriggered note always
///   starts the same way and never with all of them in step.
///
/// The copies are detuned by whole multiples (kPlaces) of one small step, so where they've all got to is two phases,
/// the ratio's and the step's, which is what a warper has room for.
///
/// All seven, the oscillator too, are played in 16 bits, 8 samples to a vector, and summed in 16 bits (add_up()), band
/// limited there, 4 crossings at a time (band_limit()), and put into the output once (mix()): a quarter to half
/// the work of seven oscillators of their own (driver.h), for a noise about 70 dB down. So under super an oscillator
/// isn't quite what it is without: its sine has a shorter polynomial (kShaped).
struct SuperWarp {
	static constexpr size_t kCopies = 6;
	/// How far each copy's detuned, in steps: unevenly, as a supersaw's, so that no two beat against each other alike
	static constexpr std::array<int32_t, kCopies> kPlaces{-20, 19, -11, 10, -3, 4};
	/// How far out the outermost go at full shape, as a share of their pitch: about a semitone
	static constexpr float kMostDetune = 0.06f;

	/// The copies' phases and increments for a block
	struct Copies {
		std::array<uint32_t, kCopies> phases;
		std::array<uint32_t, kCopies> increments;
	};
	/// All that sounds in a block: the copies, and the oscillator among them
	struct Voices {
		Copies copies;
		uint32_t phase;        ///< The oscillator's
		uint32_t increment;    ///< And its increment
		int32_t mix;           ///< The copies' level against its own, Q31: where the block starts
		int32_t mix_step;      ///< And how much more each sample
		uint32_t previous;     ///< The phase the oscillator's last sample was read at: its own, unless a warp moved it
		const EdgeList* edges; ///< The wave's, to band limit, or null
	};

	/// The copies around @p pitch for an @p n sample block, and @p state moved on past it. In it `phase` is the ratio's
	/// and read_phase − phase the steps', so none for a warper that's just started
	static Copies copies(const WarperSetup& warper, uint32_t pitch, int32_t n) {
		UnitState& state = *warper.state;
		uint32_t increment = ratio_increment(pitch, warper.ratio.start);
		// The outermost must stay below Nyquist as well
		if (increment >= kHighest) {
			increment /= 2;
		}
		const Argon<float> shape =
		    Argon<float>{warper.params.shape.start}.Max(Argon<float>{0.f}).Min(Argon<float>{1.f});
		Argon<uint32_t> steps = // (not const: GetLane() needs it so)
		    (Argon<uint32_t>{increment}.ConvertTo<float>() * (kMostDetune / 20.f) * (shape * shape))
		        .ConvertTo<uint32_t>();
		const uint32_t step = steps.GetLane<0>();
		const uint32_t apart = state.read_phase - state.phase;
		Copies copies; // all written
		uint32_t start = state.phase;
		for (size_t c = 0; c < kCopies; c++) {
			const auto place = static_cast<uint32_t>(kPlaces[c]);
			start += 0x9E3779B9u;
			copies.phases[c] = start + (place * apart);
			copies.increments[c] = increment + (place * step);
		}
		state.phase += increment * static_cast<uint32_t>(n);
		state.read_phase = state.phase + apart + (step * static_cast<uint32_t>(n));
		return copies;
	}

	/// What sounds in an @p n sample block: an oscillator at @p phase, @p pitch its increment, and the copies @p warper
	/// has around it, @p mix their level at its two ends
	static Voices voices(const WarperSetup& warper, const UnitState& state, uint32_t pitch, ArgonHalf<float> mix,
	                     int32_t n, float per_n, const EdgeList* edges) {
		const ArgonHalf<float> steps = (mix - Argon<float>{mix, mix}.Reverse64bit().GetLow()) * -per_n;
		alignas(8) std::array<int32_t, 4> ramp;
		Argon<float>{mix, steps}.ConvertTo<int32_t, 31>().StoreTo(ramp.data());
		return {.copies = copies(warper, pitch, n),
		        .phase = state.phase,
		        .increment = pitch,
		        .mix = ramp[0],
		        .mix_step = ramp[2],
		        .previous = state.read_phase,
		        .edges = edges};
	}

	/// All of @p voices, for an oscillator of core @p C, summed over an @p n sample block into @p sum, as shares of
	/// what it returns (kFull), band limited. Not late: mix() is.
	///
	/// Each is the core's wave worked out from the top halves of its phases
	/// @param coeffs The oscillator's, any edge in them on a whole 16 bit phase (align())
	/// @param params The oscillator's, for which of its controls are at 0
	/// @param sum Room for n rounded up to 16. sum[−1] is the sample before the block, which corrections are added to
	template <OscillatorCore C>
	[[gnu::always_inline]] static float render(const typename C::Coeffs& coeffs, const BlockParams& params,
	                                           const Voices& voices, int32_t n, int16_t* sum) {
		if constexpr (std::is_same_v<C, SineCore>) {
			if (!params.colour.is_zero()) {
				return add_up(Sine<Sines::COLOURED>{coeffs, params}, voices, n, sum);
			}
			return params.shape.is_zero() ? add_up(Sine<Sines::PLAIN>{coeffs, params}, voices, n, sum)
			                              : add_up(Sine<Sines::SHAPED>{coeffs, params}, voices, n, sum);
		}
		else if constexpr (std::is_same_v<C, SawCore>) {
			if (params.shape.is_zero()) {
				return coeffs.copied ? add_up(Saw<false, true>{coeffs}, voices, n, sum)
				                     : add_up(Saw<false, false>{coeffs}, voices, n, sum);
			}
			return coeffs.copied ? add_up(Saw<true, true>{coeffs}, voices, n, sum)
			                     : add_up(Saw<true, false>{coeffs}, voices, n, sum);
		}
		else {
			static_assert(std::is_same_v<C, SquareCore>, "a core with a wave in 16 bits");
			return params.colour.is_zero() ? add_up(Square<false>{coeffs}, voices, n, sum)
			                               : add_up(Square<true>{coeffs}, voices, n, sum);
		}
	}

	/// @p coeffs with the edges moved onto whole 16 bit phases, where the waves here and edges() put them alike: a
	/// sample on the wrong side of an edge would be a click
	template <OscillatorCore C>
	[[gnu::always_inline]] static void align(typename C::Coeffs& coeffs) {
		if constexpr (std::is_same_v<C, SawCore>) {
			coeffs.shift &= 0xFFFF0000u;
		}
		else if constexpr (std::is_same_v<C, SquareCore>) {
			coeffs.width &= 0xFFFF0000u;
		}
	}

	/// The copies' level at colour's ends: as near 1 as a ramp to it can come without passing Q15's end
	static constexpr float kMostMix = 1.f - 0x1p-13f;
	/// The levels at colour's ends (lanes 0 and 1)
	struct Levels {
		ArgonHalf<float> centre; ///< The oscillator's, times its gain
		ArgonHalf<float> mix;    ///< Each copy's against it, 0 to 1
	};
	static Levels levels(const BlockParams& params, const BlockParams::Ramp& gain) {
		const ArgonHalf<float> mix =
		    Argon<float>::Load(&params.colour.start).Absolute().GetLow().Min(ArgonHalf<float>{kMostMix});
		const ArgonHalf<float> power = ArgonHalf<float>{1.f}.MultiplyAdd(mix * mix, static_cast<float>(kCopies));
		return {.centre =
		            neon::reciprocal_sqrt<1>(Argon<float>{power, power}).GetLow() * ArgonHalf<float>::Load(&gain.start),
		        .mix = mix};
	}

	/// @p values as shares of @p full, Q15
	[[gnu::always_inline]] static Argon<int16_t> shares(Vec8<float> values, float full) {
		const auto whole = (values * (1.f / full)).ConvertTo<int32_t, 31>();
		return {whole.a.ShiftRightRoundSaturateNarrow<16>(), whole.b.ShiftRightRoundSaturateNarrow<16>()};
	}
	/// 8 samples of each of two copies, or 16 of the oscillator, side by side, as each step waits on the one before
	template <class T>
	using Two = Pair<Argon<T>>;
	/// @p same, for all 16 samples, + x (a Two of it is one GCC would keep in memory)
	template <class T>
	[[gnu::always_inline]] static Two<T> plus(Argon<T> same, Two<T> x) {
		return {same + x.a, same + x.b};
	}

	/// @p x, worked out by here and no later. GCC would otherwise work each half through to its end before it started
	/// the other, and every step would wait
	template <class T>
	[[gnu::always_inline]] static Two<T> by_here(Two<T> x) {
#if defined(__arm__)
		auto a = x.a.vec();
		auto b = x.b.vec();
		asm volatile("" : "+w"(a), "+w"(b)); // (volatile: these stay in order)
		return {a, b};
#else
		return x;
#endif
	}
	/// x · y, shares of a whole (Q15, rounded), by here
	template <class Y>
	[[gnu::always_inline]] static Two<int16_t> times(Two<int16_t> x, Y y) {
		return by_here(x.MultiplyRoundFixedQMax(y));
	}

	/// How much of SineCore a sine has here: none of its controls, its shape, or that and its colour
	enum class Sines : uint8_t { PLAIN, SHAPED, COLOURED };
	template <Sines kControls>
	struct Sine {
		/// Where in its cycle it's read from: half way, where its x is 0
		static constexpr uint32_t kStart = 0x80000000u;
		static constexpr bool kEdges = false;
		static constexpr float kFull = 17.f; ///< What a whole one stands for: the sums within it are up to 16
		[[gnu::always_inline]] Sine(const SineCore::Coeffs& coeffs, const BlockParams& params) {
			if constexpr (kControls == Sines::PLAIN) {
				k = shares(Vec8<float>::Load(kPlain.data()), kFull);
			}
			else {
				Argon<float> magnitude = sine_internal::magnitudes(params); // shape in lane 2
				const auto beta = magnitude.GetLane<2>();
				const auto row = [](size_t j) { return Argon<float>::Load(&kShaped[j * 4]); };
				const Argon<float> fitted =
				    row(0).MultiplyAdd(row(1).MultiplyAdd(row(2).MultiplyAdd(row(3), beta), beta), beta);
				// Colour's worked out in y at 16 of its kFull, y' = 16 / 17 · y: (a · y + b · y³) / 17
				const Argon<float> colour = Argon<float>::Load(&coeffs.rows[4])
				                            * Argon<float>{0.f, kFull / 16.f, kFull * kFull * kFull / 4096.f, 0.f};
				k = shares({fitted, colour}, kFull);
				fourth = Argon<int16_t>{k[2]};
				line = Argon<int16_t>{k[5]};
			}
			first = Argon<int16_t>{k[0]};
		}
		Argon<int16_t> k{int16_t{0}};
		Argon<int16_t> first{int16_t{0}};
		Argon<int16_t> fourth{int16_t{0}};
		Argon<int16_t> line{int16_t{0}};
		[[gnu::always_inline]] Two<int16_t> operator()(Two<uint16_t> phase) {
			const Two<int16_t> x = phase.template As<int16_t>();
			const Two<int16_t> z = times(x, x);
			const Two<int16_t> ends = x - times(x, z);
			if constexpr (kControls == Sines::PLAIN) {
				return times(ends, plus(first, times(z, plus(Argon<int16_t>{k[1]}, times(z, k[2])))));
			}
			const Two<int16_t> z2 = times(z, z);
			const Two<int16_t> low = plus(first, times(z, k[1]));
			const Two<int16_t> z4 = times(z2, z2);
			const Two<int16_t> y = times(ends, low + times(z4, plus(fourth, times(z4, k[3]))));
			if constexpr (kControls == Sines::COLOURED) {
				const Two<int16_t> big = y.template ShiftLeftSaturate<4>();
				return times(big, plus(line, times(times(big, big), k[6])));
			}
			return y;
		}
	};
	/// The sine to 16 bits (−71 dB): x (1 − z) (c0 + c1 z + c2 z²), z = x², x running −1 to 1 through its cycle, a sine
	/// upside down in it. This and kShaped are made by contrib/analysis/tables/super_copy_sines.py
	alignas(16) static constexpr std::array<float, 8> kPlain{-3.13950173f, 1.99853099f, -0.43879178f};
	/// The shaped one: x (1 − z) (c0 + c1 z + c2 z⁴ + c3 z⁸), each c a cubic in shape, row j what shape^j multiplies.
	/// The oscillator's polynomial (sine_internal::kFeedback) without its z²: the nearest to it there is, and as near
	/// the exact fed back sine as it is, but for the top at full shape, up to 2.5 dB off
	alignas(16) static constexpr std::array<float, 16> kShaped{
	    -3.125885f,  1.827248f, -0.5604956f, 0.3872681f, 2.277988f,   -8.83902f, 13.20137f, -10.53503f,
	    0.09291488f, 4.252146f, -36.72478f,  46.34206f,  -0.8058765f, 1.063313f, 21.30599f, -46.11689f,
	};

	/// The saw (SawCore), bent into an S if @p kBent, with timbre's copy of it if @p kCopied
	template <bool kBent, bool kCopied>
	struct Saw {
		/// Where in its cycle it's read from: half way, where its ramp is 0
		static constexpr uint32_t kStart = 0x80000000u;
		static constexpr bool kEdges = true;
		static constexpr float kFull = 12.f; ///< What a whole one stands for: seven are up to 11
		explicit Saw(const SawCore::Coeffs& coeffs) : shift{static_cast<uint16_t>(coeffs.shift >> 16)} {
			// In s = 2t, a ramp from −1 to 1: s · (linear + cubic · s²)
			const Argon<float> bend{coeffs.rows[0] * 0.5f, coeffs.rows[1] * 0.125f, 0.f, 0.f};
			k = shares({bend, bend * coeffs.copy}, kFull);
			linear = Argon<int16_t>{k[0]};
			copy = Argon<int16_t>{k[4]};
		}
		Argon<uint16_t> shift;
		Argon<int16_t> k{int16_t{0}};
		Argon<int16_t> linear{int16_t{0}};
		Argon<int16_t> copy{int16_t{0}};
		[[gnu::always_inline]] Two<int16_t> operator()(Two<uint16_t> phase) {
			const Two<int16_t> s = phase.template As<int16_t>();
			const Two<int16_t> saw = kBent ? times(s, plus(linear, times(times(s, s), k[1]))) : times(s, k[0]);
			if constexpr (kCopied) {
				const Two<int16_t> u = plus(shift, phase).template As<int16_t>();
				return saw + (kBent ? times(u, plus(copy, times(times(u, u), k[5]))) : times(u, k[4]));
			}
			return saw;
		}
	};

	/// The pulse (SquareCore), and its body if @p kBodied
	template <bool kBodied>
	struct Square {
		/// Where in its cycle it's read from
		static constexpr uint32_t kStart = 0;
		static constexpr bool kEdges = true;
		static constexpr float kFull = 20.f; ///< What a whole one stands for: seven narrow pulses are up to 15.4
		explicit Square(const SquareCore::Coeffs& coeffs)
		    : width{static_cast<uint16_t>(coeffs.width >> 16)},
		      bump_offset{static_cast<uint16_t>(coeffs.bump_offset >> 16)} {
			const Argon<float> levels = Argon<float>::Load(coeffs.rows.data());
			k = shares({levels, levels * 0.5f}, kFull);
			high = Argon<int16_t>{k[0]};
			low = Argon<int16_t>{k[1]};
		}
		Argon<uint16_t> width;
		Argon<uint16_t> bump_offset;
		Argon<int16_t> k{int16_t{0}};
		Argon<int16_t> high{int16_t{0}};
		Argon<int16_t> low{int16_t{0}};
		[[gnu::always_inline]] Two<int16_t> operator()(Two<uint16_t> phase) {
			const Two<int16_t> pulse{(phase.a < width).Select(high, low), (phase.b < width).Select(high, low)};
			if constexpr (kBodied) {
				// s (1 − s²)², s the bump's own phase
				const Two<int16_t> s = plus(bump_offset, phase).template As<int16_t>();
				const Two<int16_t> u = plus(Argon<int16_t>{int16_t{-0x7FFF}}, times(s, s)); // (its negative: squared)
				return pulse + times(times(s, times(u, u)), k[6]);
			}
			return pulse;
		}
	};

	/// The phases of two copies or of the oscillator, their top halves: where each has got to, which moves in all 32
	/// bits, so that it's exactly in tune, plus how far on from there each of the 8 is, the same all block
	class Phases {
	public:
		/// Two copies, 8 samples of each at a time, the first @p start into their cycles
		[[gnu::always_inline]] Phases(const Copies& copies, size_t c, uint32_t start)
		    : on_{on(copies.increments[c]), on(copies.increments[c + 1])}, one_{copies.phases[c] + start},
		      other_{copies.phases[c + 1] + start}, step_one_{copies.increments[c] * 8},
		      step_other_{copies.increments[c + 1] * 8} {}
		/// One oscillator, 16 samples of it at a time
		[[gnu::always_inline]] Phases(uint32_t phase, uint32_t increment, uint32_t start)
		    : on_{on(increment), on(increment)}, one_{phase + start}, other_{one_ + (increment * 8)},
		      step_one_{increment * 16}, step_other_{increment * 16} {}
		/// @tparam kExact Whether to add in all 32 bits: for a wave with edges, whose samples must each fall on the
		/// side of them that the band limiting takes it to. A smooth one won't miss the carries, a 65536th of a cycle
		template <bool kExact>
		[[gnu::always_inline]] Two<uint16_t> next() {
			const uint32_t one = one_;
			const uint32_t other = other_;
			one_ += step_one_;
			other_ += step_other_;
			if constexpr (kExact) {
				const Two<uint32_t> at{Argon<uint32_t>{one}, Argon<uint32_t>{other}};
				return {Argon<uint16_t>{at.a.AddNarrow(on_.a.a), at.a.AddNarrow(on_.a.b)},
				        Argon<uint16_t>{at.b.AddNarrow(on_.b.a), at.b.AddNarrow(on_.b.b)}};
			}
			else {
				return {Argon<uint16_t>{static_cast<uint16_t>(one >> 16)} + tops(on_.a),
				        Argon<uint16_t>{static_cast<uint16_t>(other >> 16)} + tops(on_.b)};
			}
		}

	private:
		[[gnu::always_inline]] static Vec8<uint32_t> on(uint32_t increment) {
			const Argon<uint32_t> four = Argon<uint32_t>::Iota(1) * increment;
			return {four, four + Argon<uint32_t>{increment * 4}};
		}
		[[gnu::always_inline]] static Argon<uint16_t> tops(Vec8<uint32_t> x) {
			return {x.a.ShiftRightNarrow<16>(), x.b.ShiftRightNarrow<16>()};
		}
		Pair<Vec8<uint32_t>> on_;
		uint32_t one_;
		uint32_t other_;
		uint32_t step_one_;
		uint32_t step_other_;
	};

	/// A level ramped across a block in 16 bits, 16 samples at a time, as a phase is: @p start and @p step a sample Q31
	class Level {
	public:
		Level(int32_t start, int32_t step)
		    : at_{static_cast<uint32_t>(start)}, step_{static_cast<uint32_t>(step) * 16},
		      on_{on(step, 0), on(step, 8)} {}
		[[gnu::always_inline]] Two<int16_t> next() {
			const Argon<int16_t> at{static_cast<int16_t>(at_ >> 16)};
			at_ += step_;
			return {at + on_.a, at + on_.b};
		}

	private:
		/// The tops of @p from + 1 to @p from + 8 steps
		static Argon<int16_t> on(int32_t step, uint32_t from) {
			const Argon<int32_t> four =
			    Argon<int32_t>{static_cast<int32_t>(from * static_cast<uint32_t>(step))}.MultiplyAdd(
			        Argon<int32_t>{1, 2, 3, 4}, step);
			return {
			    four.ShiftRightNarrow<16>(),
			    (four + Argon<int32_t>{static_cast<int32_t>(static_cast<uint32_t>(step) * 4)}).ShiftRightNarrow<16>()};
		}
		uint32_t at_;
		uint32_t step_;
		Two<int16_t> on_;
	};

	/// @p sum, whose whole ones stand for @p full, at @p gain (lanes 0 and 1 its ends) onto @p onto, into @p out, one
	/// sample late: @p held, the last block's last, first, plus what's in sum[−1], its corrections. Returns this one's
	/// last. @p per_n is 1 / @p n, and @p out has room for n rounded up to 4
	///
	/// The gain's in 16 bits too, scaled up by a power of 2 to use them all: so its steps are 2^-15 of its larger end
	[[gnu::noinline]] static float mix(int16_t* sum, float full, int32_t n, ArgonHalf<float> gain, float per_n,
	                                   float held, int32_t* out, const int32_t* onto) {
		alignas(8) std::array<float, 2> ends;
		(gain * full).StoreTo(ends.data());
		// 2^bits the power of 2 above both ends, with 2^-12 to spare: a ramp's last step can round up
		const float larger = std::max({std::abs(ends[0]), std::abs(ends[1]), 0.5f}) * (1.f + 0x1p-12f);
		const int32_t bits = static_cast<int32_t>(std::bit_cast<uint32_t>(larger) >> 23) - 126;
		const float scale = std::bit_cast<float>(static_cast<uint32_t>(127 - bits) << 23);
		alignas(16) std::array<int32_t, 4> ramp;
		(Argon<float>{ends[0], (ends[1] - ends[0]) * per_n, 0.f, 0.f} * scale)
		    .ConvertTo<int32_t, 31>()
		    .StoreTo(ramp.data());
		Level level{ramp[0], ramp[1]};
		const Argon<int32_t> up{bits - 31}; // from Q31 to what it stands for: down, but at the highest gains

		sum[-1] = static_cast<int16_t>(sum[-1] + static_cast<int32_t>(held * (0x1p15f / full)));
		const auto levelled = [&](ArgonHalf<int16_t> x, ArgonHalf<int16_t> y) __attribute__((always_inline)) {
			return x.MultiplyDoubleSaturateLong(y).ShiftLeftSaturate(up);
		};
		int32_t i = 0;
		for (; i + 16 <= n; i += 16) {
			const Two<int16_t> late{Argon<int16_t>::Load(sum + i - 1), Argon<int16_t>::Load(sum + i + 7)};
			const Two<int16_t> at = level.next();
			(levelled(late.a.GetLow(), at.a.GetLow()) + Argon<int32_t>::Load(onto + i)).StoreTo(out + i);
			(levelled(late.a.GetHigh(), at.a.GetHigh()) + Argon<int32_t>::Load(onto + i + 4)).StoreTo(out + i + 4);
			(levelled(late.b.GetLow(), at.b.GetLow()) + Argon<int32_t>::Load(onto + i + 8)).StoreTo(out + i + 8);
			(levelled(late.b.GetHigh(), at.b.GetHigh()) + Argon<int32_t>::Load(onto + i + 12)).StoreTo(out + i + 12);
		}
		if (i < n) {
			alignas(16) std::array<int16_t, 16> levels;
			const Two<int16_t> at = level.next();
			at.a.StoreTo(&levels[0]);
			at.b.StoreTo(&levels[8]);
			for (const int16_t* four = levels.data(); i < n; i += 4, four += 4) {
				(levelled(ArgonHalf<int16_t>::Load(sum + i - 1), ArgonHalf<int16_t>::Load(four))
				 + Argon<int32_t>::Load(onto + i))
				    .StoreTo(out + i);
			}
		}
		return static_cast<float>(sum[n - 1]) * (full * 0x1p-15f);
	}

	/// The oscillator and its copies, all playing @p wave, summed into @p sum. The copies two at a time, 8 samples of
	/// each, then the oscillator, 16 of its own: side by side, as each step waits on the one before
	template <class Wave>
	[[gnu::noinline]] static float add_up(Wave wave, const Voices& voices, int32_t n, int16_t* sum) {
		const int16_t* onto = reinterpret_cast<const int16_t*>(silence()); // (0 is 0 as either)
		for (size_t c = 0; c < kCopies; c += 2) {
			Phases phases{voices.copies, c, Wave::kStart};
			if constexpr (Wave::kEdges) {
				for (int32_t i = 0; i < n; i += 8) {
					const Two<int16_t> waves = wave(phases.next<true>());
					(Argon<int16_t>::Load(onto + i) + waves.a + waves.b).StoreTo(sum + i);
				}
			}
			else {
				Two<uint16_t> at = phases.next<false>();
				for (int32_t i = 0; i < n; i += 8) {
					const Argon<int16_t> before = Argon<int16_t>::Load(onto + i);
					const Two<int16_t> waves = wave(at);
					at = by_here(phases.next<false>()); // the next pass's, while this one's last multiplies finish
					(before + waves.a + waves.b).StoreTo(sum + i);
				}
			}
			onto = sum;
		}
		if constexpr (Wave::kEdges) {
			if (voices.edges != nullptr) {
				band_limit(voices.copies.phases, voices.copies.increments, *voices.edges, Wave::kFull, 0, n, sum);
				sum[-1] = static_cast<int16_t>((sum[-1] * (voices.mix >> 16)) >> 15); // onto a sample at their level
			}
		}
		Phases phases{voices.phase, voices.increment, Wave::kStart};
		Level mix{voices.mix, voices.mix_step};
		for (int32_t i = 0; i < n; i += 16) {
			const Two<int16_t> own = wave(phases.next<Wave::kEdges>());
			const Two<int16_t> copies{Argon<int16_t>::Load(sum + i), Argon<int16_t>::Load(sum + i + 8)};
			const Two<int16_t> all = own + times(copies, mix.next());
			all.a.StoreTo(sum + i);
			all.b.StoreTo(sum + i + 8);
		}
		if constexpr (Wave::kEdges) {
			if (voices.edges != nullptr) {
				band_limit_own(voices, Wave::kFull, n, sum);
			}
		}
		return Wave::kFull;
	}

	/// Corrections to make to a sum, worked out 4 crossings at a time: one at a time each step waits on the last
	class Corrections {
	public:
		Corrections(int16_t* sum, float full) : sum_{sum}, half_{(0.5f * 0x1p31f) / full} {}
		~Corrections() { flush(); }
		/// Sample @p k was read @p past beyond an edge of @p jump, an increment whose reciprocal is @p per. (Both
		/// floats as their bits: they stay in the core's registers)
		[[gnu::always_inline]] void add(int32_t k, uint32_t past, uint32_t per, uint32_t jump) {
			samples_[count_] = k;
			past_[count_] = past;
			per_[count_] = per;
			jumps_[count_] = jump;
			if (++count_ == kMost) {
				flush();
			}
		}

	private:
		/// The polyBLEP: with t how far past the edge the sample after it is, of a step, half the jump times t² onto
		/// the sample before and times −(1 − t)² onto the one after
		[[gnu::noinline]] void flush() {
			alignas(16) std::array<int32_t, kMost> before;
			alignas(16) std::array<int32_t, kMost> after;
			for (size_t i = 0; i < count_; i += 4) { // (whole vectors: past the count, whatever's there, not used)
				const Argon<float> t =
				    Argon<uint32_t>::Load(&past_[i]).ConvertTo<float>() * Argon<uint32_t>::Load(&per_[i]).As<float>();
				const Argon<float> half = Argon<uint32_t>::Load(&jumps_[i]).As<float>() * half_;
				const Argon<float> u = Argon<float>{1.f} - t;
				((t * t) * half).ConvertTo<int32_t>().StoreTo(&before[i]);
				((u * u) * half).ConvertTo<int32_t>().StoreTo(&after[i]);
			}
			for (size_t i = 0; i < count_; i++) {
				int16_t* at = sum_ + samples_[i];
				at[-1] = static_cast<int16_t>(at[-1] + (before[i] >> 16));
				at[0] = static_cast<int16_t>(at[0] - (after[i] >> 16));
			}
			count_ = 0;
		}

		static constexpr size_t kMost = 16;
		int16_t* sum_;
		float half_;
		size_t count_ = 0;
		alignas(16) std::array<int32_t, kMost> samples_;
		alignas(16) std::array<uint32_t, kMost> past_;
		alignas(16) std::array<uint32_t, kMost> per_;
		alignas(16) std::array<uint32_t, kMost> jumps_;
	};

	/// Band limits voices summed into @p sum, each from @p phases by @p increments, from sample @p first on: before
	/// they're a sample late (mix()), so a crossing between the last block and this one corrects sample −1
	[[gnu::noinline]] static void band_limit(std::span<const uint32_t> phases, std::span<const uint32_t> increments,
	                                         const EdgeList& edges, float full, int32_t first, int32_t n,
	                                         int16_t* sum) {
		const size_t voices = phases.size();
		// 1 / each increment, and the same a little under (driver_internal::per_increment_estimate())
		constexpr size_t kRoom = (kCopies + 3) & ~size_t{3};
		alignas(16) std::array<uint32_t, kRoom> steps{};
		std::copy(increments.begin(), increments.end(), steps.begin());
		alignas(16) std::array<uint32_t, kRoom> per;
		alignas(16) std::array<uint32_t, kRoom> estimates;
		for (size_t v = 0; v < voices; v += 4) {
			const Argon<float> reciprocal = neon::reciprocal<2>(Argon<uint32_t>::Load(&steps[v]).ConvertTo<float>());
			reciprocal.As<uint32_t>().StoreTo(&per[v]);
			(reciprocal * (0x1p32f * 0.99999f))
			    .Min(Argon<float>{0x1p32f - 256.f})
			    .ConvertTo<uint32_t>()
			    .StoreTo(&estimates[v]);
		}
		Corrections corrections{sum, full};
		for (size_t v = 0; v < voices; v++) {
			const uint32_t increment = increments[v];
			if (increment == 0) {
				continue;
			}
			const uint32_t estimate = estimates[v];
			// y / increment, rounded down, and what's left
			const auto divide = [&](uint32_t y, uint32_t& left) __attribute__((always_inline)) {
				uint32_t quotient = multiply_u32xu32_rshift32(y, estimate);
				left = y - (quotient * increment);
				while (left >= increment) {
					quotient++;
					left -= increment;
				}
				return static_cast<int32_t>(quotient);
			};
			for (const Edge& edge : edges) {
				uint32_t left;
				const uint32_t y = ~(phases[v] - edge.phase); // how far to the edge, less 1
				if (static_cast<int32_t>(multiply_u32xu32_rshift32(y, estimate) >> 1) > n / 2) {
					continue; // not in this block
				}
				int32_t k = first + divide(y, left);
				if (k >= n) {
					continue;
				}
				uint32_t past = increment - 1 - left;
				const uint32_t jump = std::bit_cast<uint32_t>(edge.jump);
				corrections.add(k, past, per[v], jump);
				if (estimate > static_cast<uint32_t>(n)) {
					continue; // a cycle's longer than the block
				}
				// From one crossing to the next is a whole number of samples or one more, by whether what a cycle has
				// over the whole number is within how far past this one is
				uint32_t over;
				const int32_t whole = divide(~uint32_t{0}, over) + (over + 1 == increment ? 1 : 0);
				over = over + 1 == increment ? 0 : over + 1;
				while (true) {
					k += whole;
					if (past < over) {
						k++;
						past += increment;
					}
					past -= over;
					if (k >= n) {
						break;
					}
					corrections.add(k, past, per[v], jump);
				}
			}
		}
	}

	/// The same for the oscillator, whose last sample may have been read elsewhere than on its ramp, under another
	/// warp: then its first step is by itself
	[[gnu::always_inline]] static void band_limit_own(const Voices& voices, float full, int32_t n, int16_t* sum) {
		if (voices.previous == voices.phase) {
			band_limit({&voices.phase, 1}, {&voices.increment, 1}, *voices.edges, full, 0, n, sum);
			return;
		}
		band_limit_moved(voices, full, n, sum);
	}
	[[gnu::noinline]] static void band_limit_moved(const Voices& voices, float full, int32_t n, int16_t* sum) {
		const uint32_t now = voices.phase + voices.increment;
		const auto step = static_cast<int32_t>(now - voices.previous);
		const float distance = std::abs(static_cast<float>(step));
		for (const Edge& edge : *voices.edges) {
			const driver_internal::Crossing crossing =
			    driver_internal::crossing(voices.previous, now, edge.phase, 1.f / distance);
			if (crossing.crossed) {
				const float half = (0.5f * 0x1p15f) * (crossing.forward ? edge.jump : -edge.jump) / full;
				const float u = 1.f - crossing.t;
				sum[-1] = static_cast<int16_t>(sum[-1] + static_cast<int32_t>(half * crossing.t * crossing.t));
				sum[0] = static_cast<int16_t>(sum[0] - static_cast<int32_t>(half * u * u));
			}
		}
		band_limit({&now, 1}, {&voices.increment, 1}, *voices.edges, full, 1, n, sum);
	}

	/// The highest pitch whose outermost copy is still below Nyquist
	static constexpr auto kHighest = static_cast<uint32_t>(0x1p31f / (1.f + kMostDetune));
};

} // namespace deluge::dsp::fixed::analog
