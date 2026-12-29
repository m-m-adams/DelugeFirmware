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
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cmath>
#include <cstdint>

/// @file
/// @brief The sine cores: a sine with its own feedback, as a phase warp rather than a loop.
///
/// A sine fed back into itself with no delay, y = sin(θ + β·y), is a sine read at a warped phase (Kepler's equation,
/// u = θ + β sin u): the warp hurries through the zero crossing and dawdles over the far side, turning the wave toward
/// a saw as β goes to 1. The cores read the sine at a cheap warp of that shape, on a = |t| (t the phase in [−½, ½)):
///
///   W(a) = a (1 + m + 2m·a) / (1 + 4m·a)
///
/// with m fitted to β (Warp::from()) so the harmonics match the exact wave's: within 1.2 dB above −30 dB, across
/// the knob (tests/spec/va_sine_spec.cpp). Per sample: a reciprocal, a few multiply-adds and a short cosine polynomial,
/// the same work at any setting.
namespace deluge::dsp::fixed::analog {

namespace sine_internal {

/// cos(πw) for w in [−½, ½] (place()), an even polynomial of degree 4: (z − ¼) (c z − 4) in z = w². Its
/// factors pin it to 1 at w = 0 and to exactly 0 at w = ±½, the zero crossings, so the wave stays continuous there
/// and is never negative before signed_size() puts t's sign on; c = 3.584131 is then the minimax fit (least worst
/// absolute error). Within 9.2e-4 (−61 dB), its worst harmonic −64 dB below the fundamental: it's the warpers'
/// modulation, which the warp's own distance from the exact wave (about a dB in its harmonics) swamps, and a shorter
/// polynomial is a shorter chain every sample.
///
/// Read as its two factors side by side, then a multiply: by Horner's rule the second multiply-add would wait on the
/// first, and a multiply-add takes 10 cycles on the A9 where a multiply takes 6. Here {¼, c, −4, 0}
alignas(16) inline constexpr std::array<float, 4> kCosine{0.25f, 3.584131002f, -4.f, 0.f};

/// cos(πw) and cos(3πw) for w in [−½, ½], each as (z − ¼) · (q0 + q1 z + q2 z²) in z = w²: an even polynomial of
/// degree 6, exactly 0 at w = ±½, the zero crossings, with the q's the minimax fit (least worst absolute error). Here
/// {q0, q1, q2, 0}. SineCore blends the two (colour: cos³ x = (3 cos x + cos 3x) / 4).
///
/// The first is within 8e-6 (−102 dB), so the plain sine is clean. The second only within 2.9e-2: a cosine through
/// three quarters of a cycle is a lot for a cubic in z. It comes in with colour, at most about 0.3 of it, so at full
/// colour the wave is within 9e-3 of the sine and its cube's blend, as a little more of the fifth and seventh
/// harmonics (tests/spec/va_sine_spec.cpp). Two more terms would bring that to 6e-4, for 10 to 15 more cycles per 8
/// samples of every sine oscillator (llvm-mca): the shape's a matter of taste, and the cycles aren't
alignas(16) inline constexpr std::array<float, 4> kCosine1{-3.9999687671661377f, 3.735456705093384f,
                                                           -1.2178009748458862f, 0.f};
alignas(16) inline constexpr std::array<float, 4> kCosine3{-3.884941816329956f, 146.91464233398438f,
                                                           -409.2262268066406f, 0.f};

/// A block's middles (BlockParams::middles()) as the sines take them, each to 0 to 1: lane 2 is β, its shape's size,
/// and lane 1 SineCore's colour, which goes one way (below 0 the plain sine), so clamped rather than its size. As a
/// vector, not by std::min or std::clamp, which wait on the VFP's flags (vmrs)
[[gnu::always_inline]] inline Argon<float> magnitudes(const BlockParams& params) {
	const Argon<float> middles = params.middles();
	const Argon<uint32_t> colour{0u, ~0u, 0u, 0u};
	return colour.BitwiseSelect(middles, middles.Absolute()).Max(Argon<float>{0.f}).Min(Argon<float>{1.f});
}

/// The warp's m for feedback β is kWarpScale · β / (1 − kWarpPole · β), fitted to Kepler's solution (see the file's
/// comment): for each β, the m whose harmonics' levels in dB come closest to the exact wave's, then this curve through
/// them (least relative error). Near 1.3 β / (1 − β) for most of the knob, falling short of that toward 1, where the
/// exact wave's zero crossing turns vertical and no smooth warp follows it
inline constexpr float kWarpScale = 1.2977f;
inline constexpr float kWarpPole = 0.9274f;

/// kWarpScale, times 2 and 4, as the warp's row needs them
alignas(16) inline constexpr std::array<float, 4> kWarpRow{2.f * kWarpScale, 4.f * kWarpScale, 0.f, 0.f};

/// Where a sine's samples read it (place()), worked out once a block
struct Warp {
	/// {2m, 4m, 0, 0} for the warp's m
	ConstantRows<1> row;
	/// Whether there's no feedback all block, so no warp: place<true>() then does, in a third of the work
	bool none;

	/// For @p shape, the block's, whose size at its middle is @p beta. The division by a NEON reciprocal estimate and a
	/// Newton step (within about 1e-5), not the VFP's divide: that takes about 15 cycles, and holds up whatever comes
	/// after it, every block, for every unit
	[[gnu::always_inline]] static Warp from(const BlockParams::Ramp& shape, float beta) {
		const Argon<float> denominator{1.f - (kWarpPole * beta)};
		Argon<float> inverse = reciprocal_estimate(denominator);
		inverse = inverse * reciprocal_step(denominator, inverse);
		Warp warp; // all written
		(Argon<float>::Load(kWarpRow.data()) * (inverse * beta)).StoreTo(warp.row.data());
		warp.none = shape.is_zero();
		return warp;
	}
};

/// @p size with the sign of @p signed_one
template <class V>
[[gnu::always_inline]] inline V signed_size(V signed_one, V size) {
	return UintOf<V>{0x80000000u}.BitwiseSelect(signed_one, size);
}

/// Where a sample reads its sine, as cos πw: w = 2 W(a) − ½, in [−½, ½], for a = |t|, @p t its phase in [−½, ½), and
/// W the warp @p warp. sin 2πW is then cos πw, read where the cosine needs no folding and is never negative.
///
/// Only w's size matters to the cosine, which is even, so in place of its own sign it's given t's: the sine's, which
/// the caller puts back on the cosine (signed_size()). So a place is all there is to keep of a sample between here and
/// its sine: one register, or one float stored (sine_unit.h).
///
/// With d = 1 + 4m·a, 2W − ½ = (2a (1 + 2m·a) − ½) / d, whose numerator is a·d + (a − ½): a multiply-add on d, done
/// while d's reciprocal is. Each step here waits on the one before (a multiply-accumulate takes 9 or 10 cycles on the
/// A9, a multiply 6), so the chain's kept short: after the reciprocal's estimate e, its Newton step r = 2 − d·e and the
/// numerator times e are side by side, and w is a multiply on from them
/// @tparam kPlain Whether there's no warp (Warp::none): W(a) = a, so w is 2a − ½
template <bool kPlain, class V>
[[gnu::always_inline]] inline V place(const Warp& warp, V t) {
	const V a = t.Absolute();
	const V from_middle = a - V{0.5f};
	if constexpr (kPlain) {
		return signed_size(t, a + from_middle);
	}
	else {
		Argon<float> k = load_row_here(warp.row, 0);
		const V denominator = V{1.f}.MultiplyAdd(a, k.GetLane<1>());                 // 1 + 4m·a
		const V numerator = signed_size(t, from_middle.MultiplyAdd(a, denominator)); // a·d + a − ½
		// 1 / d: NEON's estimate is good to about 1 part in 256 (and a staircase: it's a table lookup), and one Newton
		// step squares that relative error, to about 2e-5. w is at most ½, so its error is at most about 1e-5 (5e-6 of
		// a cycle), which moves the cosine (slope π) by about 3e-5: −90 dB, far inside the warp's own distance from the
		// exact wave
		const V estimate = reciprocal_estimate(denominator);
		return (numerator * estimate) * reciprocal_step(denominator, estimate);
	}
}

/// The same, whether there's a warp or not. Not for a render loop, with its branch (sine_unit.h's have one each way)
template <class V>
[[gnu::always_inline]] inline V place(const Warp& warp, V t) {
	return warp.none ? place<true>(warp, t) : place<false>(warp, t);
}

} // namespace sine_internal

/// The warpers' sine (FM's and ring's base shape): the fed back sine, shape its feedback, β = |shape| (0 to 1). Timbre
/// (the warper's own, its modulator's pulse width) and colour (the warp's depth) aren't read. A warper's ratio isn't
/// among its params at all (WarperSetup::ratio).
struct FeedbackSineCore {
	static constexpr bool kSmooth = true; ///< Smooth at any feedback: nothing to band limit

	struct Coeffs {
		sine_internal::Warp warp;
	};

	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		return {.warp = Warp::from(params.shape, scalar_lane<2>(magnitudes(params)))};
	}

	/// The sine read at @p place (sine_internal::place()): the place's sign on cos πw, the cosine as its two factors in
	/// z = w² (kCosine)
	template <class V>
	[[gnu::always_inline]] static V read(const Coeffs& /*coeffs*/, V place) {
		using namespace sine_internal;
		const V z = place * place;
		Argon<float> c = load_here(kCosine.data());
		const V near = z - V{c.GetLane<0>()};                           // z − ¼
		const V far = V{c.GetLane<2>()}.MultiplyAdd(z, c.GetLane<1>()); // c z − 4
		return signed_size(place, near * far);
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		return read(coeffs, sine_internal::place(coeffs.warp, signed_turns(x.phase)));
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<FeedbackSineCore>);

/// The sine oscillator: the fed back sine (FeedbackSineCore), shape its feedback, with colour moving it toward its
/// cube. Timbre isn't used.
///
/// Colour (0 to 1: its menu goes one way, voice_virtual_analog.cpp) moves it toward y³, colour of the way:
/// (1 − c)·y + c·y³. On the plain sine that's sin³ = (3 sin x − sin 3x) / 4, a third harmonic coming in against the
/// fundamental: the peaks narrow and the wave flattens through its zero crossings. Below 0, where a patch cable can
/// take it, it's the plain sine (not a mirror of the positive side), and above 1 full colour. Scaled back to the plain
/// sine's loudness (RMS), so colour changes the tone, not the level: exactly at no feedback, near enough with it.
///
/// In one polynomial, worked out once a block: the warped sine's size is cos πw (sine_internal::place()), and
/// keep · cos + cube · cos³ = (keep + ¾ cube) cos πw + ¼ cube cos 3πw, a blend of two polynomials in w² (kCosine1,
/// kCosine3) that's one polynomial in w², its coefficients blended. So colour costs nothing per sample, and is the
/// same work at any setting.
struct SineCore {
	static constexpr bool kSmooth = true; ///< No edges at any setting: nothing to band limit

	struct Coeffs {
		sine_internal::Warp warp;
		ConstantRows<1> blend; ///< Its {q0, q1, q2}, and the ¼ of its (z − ¼)
	};

	/// Once a block, for every carrier of every voice, so without a divide or a square root: the VFP's take about 15
	/// cycles each and hold up what comes after
	static Coeffs coeffs(const BlockParams& params) {
		using namespace sine_internal;
		const Argon<float> magnitude = magnitudes(params);
		const float c = scalar_lane<1>(magnitude);
		// The level, back to the plain sine's RMS: E[((1 − c) sin + c sin³)²] is ½ − c/4 + c²/16 (from the ½, ⅜ and
		// 5/16 of sin², sin⁴ and sin⁶), so the scale is (1 − c/2 + c²/8)^−½: here as 1 + c·S(c), S fitted (within
		// 1e-4, and exact at c = 0)
		const float scale = 1.f + (c * (0.2481257766f + (c * (0.0423749126f + (c * -0.0254738610f)))));
		// keep · cos + cube · cos³ = (keep + ¾ cube) cos + ¼ cube cos 3x, with keep = (1 − c) · scale, cube = c · scale
		const float third = 0.25f * c * scale;
		const float first = scale - third;
		Coeffs coeffs; // all written
		coeffs.warp = Warp::from(params.shape, scalar_lane<2>(magnitude));
		(Argon<float>::Load(kCosine1.data()) * first)
		    .MultiplyAdd(Argon<float>::Load(kCosine3.data()), third)
		    .StoreTo(coeffs.blend.data());
		coeffs.blend[3] = 0.25f;
		return coeffs;
	}

	/// The wave read at @p place (sine_internal::place()): the place's sign on the blend, (z − ¼) times its other
	/// factor (by Horner's rule), in z = w²
	template <class V>
	[[gnu::always_inline]] static V read(const Coeffs& coeffs, V place) {
		using namespace sine_internal;
		const V z = place * place;
		Argon<float> q = load_row_here(coeffs.blend, 0);
		const V factor = V{q.GetLane<0>()}.MultiplyAdd(z, V{q.GetLane<1>()}.MultiplyAdd(z, q.GetLane<2>()));
		return signed_size(place, (z - V{q.GetLane<3>()}) * factor);
	}

	template <class V>
	[[gnu::always_inline]] static V evaluate(const Coeffs& coeffs, const Lanes<V>& x) {
		return read(coeffs, sine_internal::place(coeffs.warp, signed_turns(x.phase)));
	}

	static EdgeList edges(const Coeffs& /*coeffs*/) {
		EdgeList none; // not `{}`, which zeroes its array: a memset every block
		return none;
	}
};
static_assert(OscillatorCore<SineCore>);

} // namespace deluge::dsp::fixed::analog
