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

#include "dsp/stereo_pan.h"
#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// The last things done to every sound, in one pass over its buffer: the pan, the reverb send, the volume and adding it
// to what it plays into. Each gives exactly what the passes it replaces gave one after the other (pan, then
// ModControllableAudio::processReverbSendAndVolume(), then the add), to the bit.

namespace deluge::dsp {

/// What mixSound() applies
struct OutputLevels {
	q31_t volume;          ///< Q4.27, stepped by the increment before each sample
	q31_t volumeIncrement; ///< a sample
	q31_t reverbSend;      ///< how much goes to the reverb, before the volume; 0 for none
	bool pan;              ///< whether to pan, by these
	int32_t panL;          ///< shouldDoPanning()'s amplitudes
	int32_t panR;
};

namespace detail {

// multiply_32x32_rshift32(x, y), four at a time. MultiplyFixedQMax (vqdmulh) is floor(2xy / 2^32), and halving that
// rounds down to floor(xy / 2^32). It only saturates when both are INT32_MIN, which no level here can be.
[[gnu::always_inline]] inline Argon<int32_t> multiplyHigh(Argon<int32_t> x, Argon<int32_t> y) {
	return x.MultiplyFixedQMax(y).ShiftRight<1>();
}

template <bool kStereoIn, bool kPan, bool kReverb, bool kAdd>
[[gnu::noinline]] void mixSound(const q31_t* in, StereoSample* out, int32_t* reverb, size_t frames,
                                const OutputLevels& levels) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	constexpr size_t kInChannels = kStereoIn ? 2 : 1;
	const auto increment = static_cast<uint32_t>(levels.volumeIncrement);
	auto volume = static_cast<uint32_t>(levels.volume) + increment; // Unsigned, so that wrapping is defined
	const Argon<int32_t> panL{levels.panL};
	const Argon<int32_t> panR{levels.panR};
	const Argon<int32_t> send{levels.reverbSend};
	Argon<uint32_t> volumes{uint32x4_t{volume, volume + increment, volume + 2 * increment, volume + 3 * increment}};
	const Argon<uint32_t> step{4 * increment};

	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		Argon<int32_t> l;
		Argon<int32_t> r;
		if constexpr (kStereoIn) {
			auto [inL, inR] = Argon<int32_t>::LoadInterleaved<2>(in);
			l = inL;
			r = inR;
		}
		else {
			l = r = Argon<int32_t>::Load(in);
		}
		in += kLanes * kInChannels;

		if constexpr (kPan) {
			l = multiplyHigh(l, panL).template ShiftLeft<2>();
			r = multiplyHigh(r, panR).template ShiftLeft<2>();
		}
		if constexpr (kReverb) {
			(Argon<int32_t>::Load(reverb) + multiplyHigh(l + r, send).template ShiftLeft<1>()).StoreTo(reverb);
			reverb += kLanes;
		}

		const auto volumeNow = volumes.template As<int32_t>();
		l = multiplyHigh(l, volumeNow).template ShiftLeft<5>();
		if constexpr (kStereoIn || kPan) {
			r = multiplyHigh(r, volumeNow).template ShiftLeft<5>();
		}
		else {
			r = l;
		}
		volumes = volumes + step;

		auto* const to = &out[i].l;
		if constexpr (kAdd) {
			auto [outL, outR] = Argon<int32_t>::LoadInterleaved<2>(to);
			l = outL + l;
			r = outR + r;
		}
		argon::store_interleaved<2>(to, std::array<Argon<int32_t>, 2>{l, r});
	}

	volume += static_cast<uint32_t>(i) * increment;
	for (; i < frames; i++) {
		q31_t l = in[0];
		q31_t r = in[kInChannels - 1];
		in += kInChannels;
		if constexpr (kPan) {
			l = multiply_32x32_rshift32(l, levels.panL) << 2;
			r = multiply_32x32_rshift32(r, levels.panR) << 2;
		}
		if constexpr (kReverb) {
			*reverb++ += multiply_32x32_rshift32(l + r, levels.reverbSend) << 1;
		}
		l = multiply_32x32_rshift32(l, static_cast<int32_t>(volume)) << 5;
		r = multiply_32x32_rshift32(r, static_cast<int32_t>(volume)) << 5;
		volume += increment;
		if constexpr (kAdd) {
			out[i].addStereo(l, r);
		}
		else {
			out[i] = {.l = l, .r = r};
		}
	}
}

template <bool kStereoIn, bool kAdd>
[[gnu::always_inline]] inline void mixSound(const q31_t* in, StereoSample* out, int32_t* reverb, size_t frames,
                                            const OutputLevels& levels) {
	if (levels.pan) {
		levels.reverbSend != 0 ? mixSound<kStereoIn, true, true, kAdd>(in, out, reverb, frames, levels)
		                       : mixSound<kStereoIn, true, false, kAdd>(in, out, reverb, frames, levels);
	}
	else {
		levels.reverbSend != 0 ? mixSound<kStereoIn, false, true, kAdd>(in, out, reverb, frames, levels)
		                       : mixSound<kStereoIn, false, false, kAdd>(in, out, reverb, frames, levels);
	}
}

} // namespace detail

/// Mixes a sound, mono or interleaved stereo, into the output: pan, reverb send, volume, then added to what's there
/// (add) or written over it. A stereo input may be the output itself; a mono one may lie in the second half of a stereo
/// output (from out[frames / 2] or later), as each sample is read before it's written over.
inline void mixSound(const q31_t* in, bool stereoIn, std::span<StereoSample> out, bool add, int32_t* reverb,
                     const OutputLevels& levels) {
	const size_t frames = out.size();
	if (stereoIn) {
		add ? detail::mixSound<true, true>(in, out.data(), reverb, frames, levels)
		    : detail::mixSound<true, false>(in, out.data(), reverb, frames, levels);
	}
	else {
		add ? detail::mixSound<false, true>(in, out.data(), reverb, frames, levels)
		    : detail::mixSound<false, false>(in, out.data(), reverb, frames, levels);
	}
}

/// Spreads a mono buffer to stereo, for effects that need it so. The mono one may lie in the second half of the
/// stereo one, as for mixSound()
[[gnu::noinline]] inline void spreadToStereo(const q31_t* mono, std::span<StereoSample> stereo) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const size_t frames = stereo.size();
	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		const auto in = Argon<int32_t>::Load(mono + i);
		argon::store_interleaved<2>(&stereo[i].l, std::array<Argon<int32_t>, 2>{in, in});
	}
	for (; i < frames; i++) {
		stereo[i] = StereoSample::fromMono(mono[i]);
	}
}

/// Pans a buffer, mono or interleaved stereo, into a stereo one: itself, or as for spreadToStereo()
[[gnu::noinline]] inline void panToStereo(const q31_t* in, bool stereoIn, std::span<StereoSample> stereo,
                                          int32_t amplitudeL, int32_t amplitudeR) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const Argon<int32_t> panL{amplitudeL};
	const Argon<int32_t> panR{amplitudeR};
	const size_t frames = stereo.size();
	const size_t channels = stereoIn ? 2 : 1;
	size_t i = 0;
	for (; i + kLanes <= frames; i += kLanes) {
		Argon<int32_t> l;
		Argon<int32_t> r;
		if (stereoIn) {
			auto [inL, inR] = Argon<int32_t>::LoadInterleaved<2>(in + 2 * i);
			l = inL;
			r = inR;
		}
		else {
			l = r = Argon<int32_t>::Load(in + i);
		}
		l = detail::multiplyHigh(l, panL).ShiftLeft<2>();
		r = detail::multiplyHigh(r, panR).ShiftLeft<2>();
		argon::store_interleaved<2>(&stereo[i].l, std::array<Argon<int32_t>, 2>{l, r});
	}
	for (; i < frames; i++) {
		const q31_t l = in[channels * i];
		const q31_t r = in[channels * i + channels - 1];
		stereo[i] = {.l = multiply_32x32_rshift32(l, amplitudeL) << 2,
		             .r = multiply_32x32_rshift32(r, amplitudeR) << 2};
	}
}

} // namespace deluge::dsp
