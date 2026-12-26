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
#include "cppspec.hpp"
#include "dsp/sound_output.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

// The one pass that takes a sound to its output (dsp/sound_output.h) against the passes it stands in for, written out a
// sample at a time.

namespace {

using deluge::dsp::mixSound;
using deluge::dsp::OutputLevels;

constexpr size_t kMaxFrames = 128;

struct Mixed {
	std::vector<StereoSample> out;
	std::vector<int32_t> reverb;
	bool operator==(const Mixed& other) const {
		return reverb == other.reverb && std::ranges::equal(out, other.out, [](const auto& a, const auto& b) {
			       return a.l == b.l && a.r == b.r;
		       });
	}
};

/// Pan, then reverb send and volume, then the add, each on its own
Mixed separately(const std::vector<q31_t>& in, bool stereoIn, bool add, const OutputLevels& levels, Mixed mixed) {
	int32_t volume = levels.volume;
	for (size_t i = 0; i < mixed.out.size(); i++) {
		q31_t l = stereoIn ? in[2 * i] : in[i];
		q31_t r = stereoIn ? in[2 * i + 1] : in[i];
		if (levels.pan) {
			l = multiply_32x32_rshift32(l, levels.panL) << 2;
			r = multiply_32x32_rshift32(r, levels.panR) << 2;
		}
		if (levels.reverbSend != 0) {
			mixed.reverb[i] += multiply_32x32_rshift32(l + r, levels.reverbSend) << 1;
		}
		volume += levels.volumeIncrement;
		l = multiply_32x32_rshift32(l, volume) << 5;
		r = multiply_32x32_rshift32(r, volume) << 5;
		mixed.out[i] = add ? StereoSample{.l = mixed.out[i].l + l, .r = mixed.out[i].r + r} : StereoSample{l, r};
	}
	return mixed;
}

describe sound_output(
    "Sound output", $ {
	    it(
	        "gives what pan, reverb send, volume and the add give one after the other", _ {
		        std::mt19937 random(1);
		        auto sample = [&] { return static_cast<q31_t>(random()) >> 6; };
		        int32_t wrong = 0;
		        for (int32_t options = 0; options < 16; options++) {
			        const bool stereoIn = (options & 1) != 0;
			        const bool add = (options & 2) != 0;
			        for (size_t frames = 1; frames <= kMaxFrames; frames++) {
				        const OutputLevels levels{
				            .volume = static_cast<q31_t>(random() >> 3),
				            .volumeIncrement = static_cast<q31_t>(random() >> 12) - (1 << 19),
				            .reverbSend = (options & 4) != 0 ? static_cast<q31_t>(random() >> 2) : 0,
				            .pan = (options & 8) != 0,
				            .panL = static_cast<int32_t>(random() >> 2),
				            .panR = 1073741823,
				        };
				        std::vector<q31_t> in(frames * (stereoIn ? 2 : 1));
				        std::ranges::generate(in, sample);
				        Mixed before{std::vector<StereoSample>(frames), std::vector<int32_t>(frames)};
				        std::ranges::generate(before.out, [&] { return StereoSample{sample(), sample()}; });
				        std::ranges::generate(before.reverb, sample);

				        Mixed mixed = before;
				        mixSound(in.data(), stereoIn, mixed.out, add, mixed.reverb.data(), levels);
				        wrong += static_cast<int32_t>(!(mixed == separately(in, stereoIn, add, levels, before)));
			        }
		        }
		        expect(wrong).to_equal(0);
	        });

	    it(
	        "can write a mono sound over itself, from the second half of the buffer", _ {
		        std::mt19937 random(2);
		        int32_t wrong = 0;
		        for (size_t frames = 1; frames <= kMaxFrames; frames++) {
			        std::vector<q31_t> in(frames);
			        std::ranges::generate(in, [&] { return static_cast<q31_t>(random()) >> 6; });
			        const OutputLevels levels{.volume = 1 << 26,
			                                  .volumeIncrement = 1000,
			                                  .reverbSend = 0,
			                                  .pan = false,
			                                  .panL = 0,
			                                  .panR = 0};
			        const Mixed nothing{std::vector<StereoSample>(frames), std::vector<int32_t>(frames)};

			        alignas(16) StereoSample buffer[kMaxFrames];
			        auto* const mono = reinterpret_cast<q31_t*>(buffer) + kMaxFrames;
			        const std::span stereo{buffer, frames};
			        auto differs = [&](const std::vector<StereoSample>& expected) {
				        return static_cast<int32_t>(
				            !(Mixed{{stereo.begin(), stereo.end()}, {}} == Mixed{expected, {}}));
			        };

			        std::ranges::copy(in, mono);
			        mixSound(mono, false, stereo, false, nullptr, levels);
			        wrong += differs(separately(in, false, false, levels, nothing).out);

			        std::ranges::copy(in, mono);
			        deluge::dsp::spreadToStereo(mono, stereo);
			        std::vector<StereoSample> expected(frames);
			        std::ranges::transform(in, expected.begin(), StereoSample::fromMono);
			        wrong += differs(expected);

			        std::ranges::copy(in, mono);
			        deluge::dsp::panToStereo(mono, false, stereo, 1 << 29, 1073741823);
			        std::ranges::transform(in, expected.begin(), [](q31_t s) {
				        return StereoSample{.l = multiply_32x32_rshift32(s, 1 << 29) << 2,
				                            .r = multiply_32x32_rshift32(s, 1073741823) << 2};
			        });
			        wrong += differs(expected);
		        }
		        expect(wrong).to_equal(0);
	        });
    });

} // namespace

CPPSPEC_SPEC(sound_output)
