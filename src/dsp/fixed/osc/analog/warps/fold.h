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
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/warp.h"
#include <algorithm>
#include <argon.hpp>
#include <bit>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// A wavefolder: its oscillator's wave driven past a limit, where it turns back on itself instead of clipping, again
/// and again as it's driven harder.
///
/// It has no wave of its own, so no ratio and no phase. The wave x (±1) is driven and moved off centre, u = D·x + B,
/// folded into ±1 by a triangle of u, w (u itself within ±1, then down again, and so on), and w is bent by
/// p(w) = w·(a + b·w² + c·w⁴).
/// - Colour is the drive, ramped across the block: D from kLeastDrive at 0, where the wave's as good as untouched, to
///   kMostDrive at 1, where a full scale wave turns back twice on its way to each peak.
/// - Timbre is the symmetry (−1 to 1), ramped too: B, by up to half a fold, so the two sides of the wave fold
///   at different places. At 0 the folds are even handed, which keeps a sine's harmonics odd; at ±1 they're all even
///   (an octave up), once there's drive enough to fold. Past that the sounds would only repeat, so it goes no
///   further.
/// - Shape is the folds' own shape, p: from round, near enough a sine, at 0, through flat topped, to folds with a
///   ripple of their own at 1, each brighter than the last. p levels off at ±1 at any shape, so a fold is never a sharp
///   corner, which would need band limiting of its own.
///
/// So a plain square, all of it at two levels, is only turned up and down by its folds: it takes some of its colour
/// (its body), or some symmetry with a narrow pulse, to give them anything to work on.
///
/// The folds pass by faster the harder it's driven and the higher the note, so to keep them short of aliasing a high
/// note's drive goes only as far as there's room for, and full shape's ripple, their own harmonics, gives way first.
///
/// Level: at a low drive it's scaled back up to the wave's own level, at a high one to about a sine's.
///
/// It's off centre when it's asymmetrical, so what it puts out has its slow part taken off, as a capacitor would
/// (kSettle, about 10 Hz): a block's average moves the correction on, ramped across the next.
///
/// As it only bends its oscillator's wave, the result's still a wave with edges where the oscillator's are, at other
/// sizes: folded() gives them.
struct FoldWarp {
	static constexpr float kLeastDrive = 0.25f;
	static constexpr float kMostDrive = 5.f;
	/// p's c at shape 0 (as a sine's) and what full shape adds
	static constexpr float kRound = 0.0708f;
	static constexpr float kRipple = 3.f;
	/// The level at a high drive, as a share of a sine's, squared, and the D² at which it's half way there
	static constexpr float kFoldedPower = 0.85f;
	static constexpr float kKnee = 0.83f;
	/// What brings the offset at full symmetry to 1 from a drive of about 2.3 on: below that a wave moved all the way
	/// to where the folds turn would mostly just get quieter
	static constexpr float kMostOffset = 1.15f;
	/// The most drive times pitch, as a share of the sample rate. Driven by D, a sine has harmonics to about the
	/// (1.6·D + 3)rd, so this keeps them below half of it up to a pitch of about 0.08 (3.5 kHz)
	static constexpr float kHighestDriven = 0.19f;
	/// And the share of that which full shape's ripple has room in
	static constexpr float kRippleRoom = 0.2f;
	/// How much of its way the correction for its centre goes each sample: 10 Hz's
	static constexpr float kSettle = 1.f / 702.f;

	/// The folds for a block
	struct Folds {
		Argon<float>
		    drives; ///< D in turns (four to the fold's cycle) at the block's start and end, then B a quarter on
		ArgonHalf<float> levels; ///< What p's scaled by at each end
		ConstantRows<1> bend;    ///< p's a, b and c
	};

	/// @param params The warper's
	/// @param increment The oscillator's phase increment
	static Folds folds(const BlockParams& params, uint32_t increment) {
		// {timbre's start and end, colour's}, clamped in NEON, not by float compares, which wait on the VFP's flags
		const Argon<float> controls =
		    Argon<float>::Load(&params.timbre.start).Max(Argon<float>{-1.f}).Min(Argon<float>{1.f});
		// The most drive there's room for at this pitch: only the highest notes haven't room for all of it
		const Argon<float> room =
		    neon::reciprocal<1>(Argon<uint32_t>{increment | 1u}.ConvertTo<float>()) * (kHighestDriven * 0x1p32f);
		const ArgonHalf<float> drive =
		    ArgonHalf<float>{kLeastDrive}
		        .MultiplyAdd(controls.Absolute().GetHigh(), ArgonHalf<float>{kMostDrive - kLeastDrive})
		        .Min(room.GetLow());
		const ArgonHalf<float> squares = drive * drive;
		// {1 / D², 1 / (D² + kKnee)}, each at the block's start and end
		const Argon<float> inverses = neon::reciprocal<1>(Argon<float>{squares, squares + ArgonHalf<float>{kKnee}});
		const ArgonHalf<float> driven = squares * inverses.GetHigh(); // from about 0 to about 1
		const ArgonHalf<float> offset = controls.GetLow() * (driven * kMostOffset).Min(ArgonHalf<float>{1.f});
		// The ripple is the folds' own harmonics, so it takes several times the room its drive does: what there is
		const ArgonHalf<float> spare = room.GetLow() * room.GetLow() * inverses.GetLow() * (kRippleRoom * kRippleRoom);
		const Argon<float> shape = params.middles().Max(Argon<float>{0.f}).Min(Argon<float>{1.f})
		                           * Argon<float>{spare, spare}.Min(Argon<float>{1.f});
		const float c = kRound + (scalar_lane<2>(shape) * kRipple);
		// Level at ±1 (p(1) = 1, p′(1) = 0), whatever c is
		const float a = 1.5f + c;
		// The level, squared: 1 / (a·D)², a·D being p's slope at a low drive, and at a high one what brings the folds'
		// power (p's mean square over a fold) to kFoldedPower of a sine's, coming in as D² / (D² + kKnee)
		const float power = 0.4857143f + (c * (0.2031746f + (c * 0.0369408f)));
		const Argon<float> per = neon::reciprocal<1>(Argon<float>{ArgonHalf<float>{a * a}, ArgonHalf<float>{power}});
		const ArgonHalf<float> squared =
		    (inverses.GetLow() * per.GetLow()).MultiplyAdd(per.GetHigh() * (0.5f * kFoldedPower), driven);
		const Argon<float> level =
		    Argon<float>{squared, squared} * neon::reciprocal_sqrt<1>(Argon<float>{squared, squared});
		return {.drives = Argon<float>{drive, offset + ArgonHalf<float>{1.f}} * 0.25f,
		        .levels = level.GetLow(),
		        .bend = {a, -0.5f - (2.f * c), c, 0.f}};
	}

	/// The folds at @p u, D·x + B in turns and a quarter on: p of the triangle there
	template <class V>
	[[gnu::always_inline]] static V fold(V u, Argon<float> bend) {
		using Ints = VecLike<V, int32_t>;
		// Turns as a phase, whole ones wrapping away: within ±8, so it can't saturate
		const Ints turns = u.template ConvertTo<int32_t, 28>().template ShiftLeft<4>();
		// Its size is the triangle, 0 to half a turn: less a quarter, ±¼ as ±1. (Half a turn itself wraps to the lowest
		// integer, and back to a quarter as it's taken off)
		const V w = (turns.Absolute() - Ints{int32_t{1} << 30}).template ConvertTo<float, 30>();
		const V z = w * w;
		return w * V{bend.GetLane<0>()}.MultiplyAdd(z, V{bend.GetLane<1>()}.MultiplyAdd(z, bend.GetLane<2>()));
	}

	/// @p edges, the oscillator's, @p after its wave just after each, as they are once folded (at the block's middle)
	static EdgeList folded(const Folds& folds, const EdgeList& edges, Argon<float> after) {
		alignas(16) std::array<float, EdgeList::kMax> jumps{};
		for (size_t e = 0; e < edges.count; e++) {
			jumps[e] = edges.edges[e].jump;
		}
		Argon<float> middles = // (not const: GetLane() needs it so)
		    Argon<float>{folds.drives.GetLow().PairwiseAdd(folds.drives.GetHigh()), ArgonHalf<float>{0.f}} * 0.5f;
		Argon<float> bend = Argon<float>::Load(folds.bend.data());
		const Argon<float> offset{middles.GetLane<1>()};
		const Argon<float> before = after - Argon<float>::Load(jumps.data());
		(fold(offset.MultiplyAdd(after, middles.GetLane<0>()), bend)
		 - fold(offset.MultiplyAdd(before, middles.GetLane<0>()), bend))
		    .StoreTo(jumps.data());
		EdgeList result; // not `{}`, which zeroes its array
		for (size_t e = 0; e < edges.count; e++) {
			result.add({.phase = edges.edges[e].phase, .jump = jumps[e]});
		}
		return result;
	}

	/// Folds an @p n sample block of an oscillator's wave, @p wave (room for n rounded up to 8), into @p out, added
	/// onto @p onto, one sample late: @p held, the last block's last, first. Returns this one's last
	/// @param levels The block's level (folds.levels times the oscillator's gain), at its start and end
	/// @param state The warper's, which has nothing else to keep: `held` is the correction for the centre, and
	///        read_phase − phase how far it's to go this block (so none for a warper that's just started)
	/// @param per_n 1 / @p n
	[[gnu::noinline]] static float render(const Folds& folds, ArgonHalf<float> levels, const float* wave, int32_t n,
	                                      float per_n, float held, UnitState& state, int32_t* out,
	                                      const int32_t* onto) {
		const float centre = state.held;
		const float centre_end =
		    centre + (static_cast<float>(static_cast<int32_t>(state.read_phase - state.phase)) * 0x1p-30f);
		StreamedRamp drive{folds.drives, per_n};
		StreamedRamp offset{Argon<float>{folds.drives.GetHigh(), folds.drives.GetHigh()}, per_n};
		StreamedRamp level{Argon<float>{levels, levels}, per_n};
		StreamedRamp off_centre{Argon<float>{centre, centre_end, 0.f, 0.f}, per_n};
		Argon<float> before{held};
		Argon<float> sum{0.f};
		const auto pass = [&]<class V>(int32_t i) __attribute__((always_inline)) {
			Argon<float> bend = load_row_here(folds.bend, 0);
			const V now =
			    fold(offset.template next<V>().MultiplyAdd(V::Load(wave + i), drive.template next<V>()), bend);
			V late = now;
			if constexpr (std::is_same_v<V, Argon<float>>) {
				late = before.Extract<3>(now);
				before = now;
				sum = sum + late;
			}
			else {
				late = {before.Extract<3>(now.a), now.a.template Extract<3>(now.b)};
				before = now.b;
				sum = sum + late.a + late.b;
			}
			const V centred = (late - off_centre.template next<V>()) * level.template next<V>();
			(centred.template ConvertTo<int32_t>() + VecLike<V, int32_t>::Load(onto + i)).StoreTo(out + i);
		};
		int32_t i = 0;
		for (; i + 4 < n; i += 8) {
			pass.template operator()<Vec8<float>>(i);
		}
		if (i < n) {
			pass.template operator()<Vec4<float>>(i);
		}
		// The block's average (over whole vectors: a sample or three past its end make no odds), and the way there
		const ArgonHalf<float> halves = sum.GetLow().PairwiseAdd(sum.GetHigh());
		const float total = scalar_lane<0>(halves.PairwiseAdd(halves));
		const float average = total * kPerRounded[(n + 3) / 4];
		const float move = (average - centre_end) * (static_cast<float>(n) * kSettle);
		state.held = centre_end;
		state.read_phase = state.phase + static_cast<uint32_t>(static_cast<int32_t>(move * 0x1p30f));
		alignas(16) std::array<float, 4> last;
		before.StoreTo(last.data());
		return last[(n - 1) & 3];
	}

private:
	/// 1 / (4v) for v vectors: a load, not a divide
	static constexpr std::array<float, (kMaxBlock / 4) + 1> kPerRounded = [] {
		std::array<float, (kMaxBlock / 4) + 1> per{};
		for (size_t v = 1; v < per.size(); v++) {
			per[v] = 1.f / static_cast<float>(4 * v);
		}
		return per;
	}();
};

} // namespace deluge::dsp::fixed::analog
