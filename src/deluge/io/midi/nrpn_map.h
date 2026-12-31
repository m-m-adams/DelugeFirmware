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

#include "io/midi/nrpn_input.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable_set.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

// The NRPN numbers MIDI Follow takes. See docs/dev/midi_follow_nrpn.md. The numbers
// are what controllers are set up with, so they never change: a new parameter takes a free one.
namespace deluge::io::midi::nrpn {

constexpr uint8_t kNoParam = 255;
constexpr int32_t kCentre = 8192;

// The pages
constexpr uint8_t kParamPage = 0;
constexpr uint8_t kFirstCablePage = 1;  ///< One for each source, in kSources' order
constexpr uint8_t kFirstDepthPage = 16; ///< Likewise: from this source to the depth of the cable numbered by the item
constexpr uint8_t kPolarityPage = 31;   ///< The cable numbered by the item's: 0 bipolar, otherwise unipolar
constexpr uint8_t kSettingPage = 32;

constexpr std::array kSources{
    PatchSource::LFO_GLOBAL_1,
    PatchSource::LFO_GLOBAL_2,
    PatchSource::SIDECHAIN,
    PatchSource::ENVELOPE_0,
    PatchSource::ENVELOPE_1,
    PatchSource::ENVELOPE_2,
    PatchSource::ENVELOPE_3,
    PatchSource::LFO_LOCAL_1,
    PatchSource::LFO_LOCAL_2,
    PatchSource::X,
    PatchSource::Y,
    PatchSource::AFTERTOUCH,
    PatchSource::VELOCITY,
    PatchSource::NOTE,
    PatchSource::RANDOM,
};
static_assert(kSources.size() == kNumPatchSources, "a new source needs a page of each kind");
static_assert(kFirstCablePage + kSources.size() == kFirstDepthPage
              && kFirstDepthPage + kSources.size() == kPolarityPage);

/// A parameter's item number on the parameter and cable pages, and what it is in a sound, offset by UNPATCHED_START if
/// it's unpatched, and in a kit with AFFECT ENTIRE or an audio clip
struct Param {
	uint8_t item;
	uint8_t sound;
	uint8_t global;
};

constexpr uint8_t kVolume = 0;

namespace detail {
namespace p = modulation::params;
constexpr uint8_t unpatched(uint8_t param) {
	return p::UNPATCHED_START + param;
}
/// An unpatched parameter sounds, kits and audio clips all have
constexpr Param shared(uint8_t item, uint8_t param) {
	return {item, unpatched(param), param};
}
} // namespace detail

inline constexpr std::array kParams{
    // Patched parameters, 0 to 63: these can be a cable's destination
    Param{kVolume, detail::p::GLOBAL_VOLUME_POST_FX, detail::p::UNPATCHED_VOLUME},
    Param{1, detail::p::LOCAL_OSC_A_VOLUME, kNoParam},
    Param{2, detail::p::LOCAL_OSC_B_VOLUME, kNoParam},
    Param{3, detail::p::LOCAL_NOISE_VOLUME, kNoParam},
    Param{4, detail::p::LOCAL_MODULATOR_0_VOLUME, kNoParam},
    Param{5, detail::p::LOCAL_MODULATOR_1_VOLUME, kNoParam},
    Param{6, detail::p::LOCAL_FOLD, kNoParam},
    Param{7, detail::p::LOCAL_MODULATOR_0_FEEDBACK, kNoParam},
    Param{8, detail::p::LOCAL_MODULATOR_1_FEEDBACK, kNoParam},
    Param{9, detail::p::LOCAL_CARRIER_0_FEEDBACK, kNoParam},
    Param{10, detail::p::LOCAL_CARRIER_1_FEEDBACK, kNoParam},
    Param{11, detail::p::LOCAL_PAN, detail::p::UNPATCHED_PAN},
    Param{12, detail::p::LOCAL_PITCH_ADJUST, detail::p::UNPATCHED_PITCH_ADJUST},
    Param{13, detail::p::LOCAL_OSC_A_PITCH_ADJUST, kNoParam},
    Param{14, detail::p::LOCAL_OSC_B_PITCH_ADJUST, kNoParam},
    Param{15, detail::p::LOCAL_MODULATOR_0_PITCH_ADJUST, kNoParam},
    Param{16, detail::p::LOCAL_MODULATOR_1_PITCH_ADJUST, kNoParam},
    Param{17, detail::p::LOCAL_OSC_A_PHASE_WIDTH, kNoParam},
    Param{18, detail::p::LOCAL_OSC_B_PHASE_WIDTH, kNoParam},
    Param{19, detail::p::LOCAL_OSC_A_WAVE_INDEX, kNoParam},
    Param{20, detail::p::LOCAL_OSC_B_WAVE_INDEX, kNoParam},
    Param{21, detail::p::LOCAL_MODULATOR_0_PHASE_WIDTH, kNoParam},
    Param{22, detail::p::LOCAL_MODULATOR_1_PHASE_WIDTH, kNoParam},
    Param{23, detail::p::LOCAL_LPF_FREQ, detail::p::UNPATCHED_LPF_FREQ},
    Param{24, detail::p::LOCAL_LPF_RESONANCE, detail::p::UNPATCHED_LPF_RES},
    Param{25, detail::p::LOCAL_LPF_MORPH, detail::p::UNPATCHED_LPF_MORPH},
    Param{26, detail::p::LOCAL_HPF_FREQ, detail::p::UNPATCHED_HPF_FREQ},
    Param{27, detail::p::LOCAL_HPF_RESONANCE, detail::p::UNPATCHED_HPF_RES},
    Param{28, detail::p::LOCAL_HPF_MORPH, detail::p::UNPATCHED_HPF_MORPH},
    Param{29, detail::p::LOCAL_ENV_0_ATTACK, kNoParam},
    Param{30, detail::p::LOCAL_ENV_0_DECAY, kNoParam},
    Param{31, detail::p::LOCAL_ENV_0_SUSTAIN, kNoParam},
    Param{32, detail::p::LOCAL_ENV_0_RELEASE, kNoParam},
    Param{33, detail::p::LOCAL_ENV_1_ATTACK, kNoParam},
    Param{34, detail::p::LOCAL_ENV_1_DECAY, kNoParam},
    Param{35, detail::p::LOCAL_ENV_1_SUSTAIN, kNoParam},
    Param{36, detail::p::LOCAL_ENV_1_RELEASE, kNoParam},
    Param{37, detail::p::LOCAL_ENV_2_ATTACK, kNoParam},
    Param{38, detail::p::LOCAL_ENV_2_DECAY, kNoParam},
    Param{39, detail::p::LOCAL_ENV_2_SUSTAIN, kNoParam},
    Param{40, detail::p::LOCAL_ENV_2_RELEASE, kNoParam},
    Param{41, detail::p::LOCAL_ENV_3_ATTACK, kNoParam},
    Param{42, detail::p::LOCAL_ENV_3_DECAY, kNoParam},
    Param{43, detail::p::LOCAL_ENV_3_SUSTAIN, kNoParam},
    Param{44, detail::p::LOCAL_ENV_3_RELEASE, kNoParam},
    Param{45, detail::p::GLOBAL_LFO_FREQ_1, kNoParam},
    Param{46, detail::p::LOCAL_LFO_LOCAL_FREQ_1, kNoParam},
    Param{47, detail::p::GLOBAL_LFO_FREQ_2, kNoParam},
    Param{48, detail::p::LOCAL_LFO_LOCAL_FREQ_2, kNoParam},
    Param{49, detail::p::GLOBAL_ARP_RATE, detail::p::UNPATCHED_ARP_RATE},
    Param{50, detail::p::GLOBAL_MOD_FX_RATE, detail::p::UNPATCHED_MOD_FX_RATE},
    Param{51, detail::p::GLOBAL_MOD_FX_DEPTH, detail::p::UNPATCHED_MOD_FX_DEPTH},
    Param{52, detail::p::GLOBAL_DELAY_RATE, detail::p::UNPATCHED_DELAY_RATE},
    Param{53, detail::p::GLOBAL_DELAY_FEEDBACK, detail::p::UNPATCHED_DELAY_AMOUNT},
    Param{54, detail::p::GLOBAL_REVERB_AMOUNT, detail::p::UNPATCHED_REVERB_SEND_AMOUNT},
    // Unpatched parameters, 64 to 127
    detail::shared(64, detail::p::UNPATCHED_STUTTER_RATE),
    detail::shared(65, detail::p::UNPATCHED_BASS),
    detail::shared(66, detail::p::UNPATCHED_TREBLE),
    detail::shared(67, detail::p::UNPATCHED_BASS_FREQ),
    detail::shared(68, detail::p::UNPATCHED_TREBLE_FREQ),
    detail::shared(69, detail::p::UNPATCHED_SAMPLE_RATE_REDUCTION),
    detail::shared(70, detail::p::UNPATCHED_BITCRUSHING),
    detail::shared(71, detail::p::UNPATCHED_MOD_FX_OFFSET),
    detail::shared(72, detail::p::UNPATCHED_MOD_FX_FEEDBACK),
    detail::shared(73, detail::p::UNPATCHED_SIDECHAIN_SHAPE),
    detail::shared(74, detail::p::UNPATCHED_COMPRESSOR_THRESHOLD),
    detail::shared(75, detail::p::UNPATCHED_SATURATION),
    detail::shared(76, detail::p::UNPATCHED_ARP_GATE),
    detail::shared(77, detail::p::UNPATCHED_ARP_RHYTHM),
    detail::shared(78, detail::p::UNPATCHED_ARP_SEQUENCE_LENGTH),
    detail::shared(79, detail::p::UNPATCHED_ARP_CHORD_POLYPHONY),
    detail::shared(80, detail::p::UNPATCHED_ARP_RATCHET_AMOUNT),
    detail::shared(81, detail::p::UNPATCHED_NOTE_PROBABILITY),
    detail::shared(82, detail::p::UNPATCHED_REVERSE_PROBABILITY),
    detail::shared(83, detail::p::UNPATCHED_ARP_BASS_PROBABILITY),
    detail::shared(84, detail::p::UNPATCHED_ARP_SWAP_PROBABILITY),
    detail::shared(85, detail::p::UNPATCHED_ARP_GLIDE_PROBABILITY),
    detail::shared(86, detail::p::UNPATCHED_ARP_CHORD_PROBABILITY),
    detail::shared(87, detail::p::UNPATCHED_ARP_RATCHET_PROBABILITY),
    detail::shared(88, detail::p::UNPATCHED_ARP_SPREAD_GATE),
    detail::shared(89, detail::p::UNPATCHED_ARP_SPREAD_OCTAVE),
    detail::shared(90, detail::p::UNPATCHED_SPREAD_VELOCITY),
    Param{91, detail::unpatched(detail::p::UNPATCHED_PORTAMENTO), kNoParam},
    Param{92, kNoParam, detail::p::UNPATCHED_SIDECHAIN_VOLUME},
};

constexpr const Param* findParam(uint8_t item) {
	const auto* found = std::ranges::find(kParams, item, &Param::item);
	return found != kParams.end() ? found : nullptr;
}

/// The item of the parameter with this ID in a sound, or in a kit with AFFECT ENTIRE or an audio clip
constexpr std::optional<uint8_t> itemOf(uint8_t param, bool global) {
	const auto* found = std::ranges::find(kParams, param, global ? &Param::global : &Param::sound);
	return found != kParams.end() ? std::optional{found->item} : std::nullopt;
}

/// The page of a source, counted from the first of its kind of page
constexpr uint8_t sourceIndex(PatchSource source) {
	return static_cast<uint8_t>(std::ranges::find(kSources, source) - kSources.begin());
}

/// How a parameter's 32-bit value goes on the 14 bits of an NRPN's
enum class Range : uint8_t {
	BIPOLAR,    ///< All of it, 0 in the centre
	UPPER_HALF, ///< 0 up, for parameters which only use that
	CABLE,      ///< A cable's strength, 0 in the centre and full at 2^30
};

constexpr int32_t toParamValue(int32_t value, Range range) {
	if (range == Range::CABLE) {
		return value == kMax ? PatchCable::kMaxStrength : (value - kCentre) * (1 << 17);
	}
	if (value == kMax) {
		return 2147483647;
	}
	return range == Range::UPPER_HALF ? value << 17 : (value - kCentre) * (1 << 18);
}

constexpr int32_t fromParamValue(int32_t value, Range range) {
	switch (range) {
	case Range::CABLE:
		return std::clamp<int32_t>((value >> 17) + kCentre, 0, kMax);
	case Range::UPPER_HALF:
		return std::max<int32_t>(value, 0) >> 17;
	default:
		return (value >> 18) + kCentre;
	}
}

} // namespace deluge::io::midi::nrpn
