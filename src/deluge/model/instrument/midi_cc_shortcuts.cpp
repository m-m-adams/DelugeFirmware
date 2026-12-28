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

#include "model/instrument/midi_cc_shortcuts.h"
#include "modulation/params/param.h"
#include <algorithm>
#include <cstring>

namespace params = deluge::modulation::params;

void MIDICCShortcuts::clear() {
	for (auto& column : ccs_) {
		column.fill(CC_NUMBER_NONE);
	}
}

bool MIDICCShortcuts::isEmpty() const {
	return std::ranges::all_of(ccs_, [](auto const& column) {
		return std::ranges::all_of(column, [](uint8_t cc) { return cc == CC_NUMBER_NONE; });
	});
}

bool MIDICCShortcuts::set(char const* paramName, int32_t cc) {
	if (cc < 0 || cc >= kNumRealCCNumbers) {
		return false;
	}
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			char const* padName = getPadName(x, y);
			if (padName != nullptr && strcmp(padName, paramName) == 0) {
				ccs_[x][y] = cc;
				return true;
			}
		}
	}
	return false;
}

int32_t MIDICCShortcuts::getCC(int32_t x, int32_t y) const {
	switch (params::expressionParamFromShortcut(x, y)) {
	case X_PITCH_BEND:
		return CC_NUMBER_PITCH_BEND;
	case Y_SLIDE_TIMBRE:
		return CC_NUMBER_Y_AXIS;
	case Z_PRESSURE:
		return CC_NUMBER_AFTERTOUCH;
	default:
		break;
	}
	int32_t cc = ccs_[x][y];
	return cc == CC_EXTERNAL_MOD_WHEEL ? static_cast<int32_t>(CC_NUMBER_Y_AXIS) : cc;
}

int32_t MIDICCShortcuts::getCCForModKnob(size_t knob) const {
	// A new synth's knobs (Sound's constructor), lower then upper for each button. Sidechain level and vibrato have no
	// pad.
	static constexpr std::array<char const*, kNumModButtons * kNumPhysicalModKnobs> kKnobParams = {
	    "pan",
	    "volumePostFX", //
	    "lpfResonance",
	    "lpfFrequency", //
	    "env1Release",
	    "env1Attack", //
	    "delayFeedback",
	    "delayRate", //
	    "reverbAmount",
	    nullptr, //
	    nullptr,
	    "lfo1Rate", //
	    "portamento",
	    "stutterRate", //
	    "bitcrushAmount",
	    "sampleRateReduction"};

	char const* paramName = kKnobParams[knob];
	if (paramName == nullptr) {
		return CC_NUMBER_NONE;
	}
	for (int32_t x = 0; x < kDisplayWidth; x++) {
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			char const* padName = getPadName(x, y);
			if (padName != nullptr && strcmp(padName, paramName) == 0) {
				return getCC(x, y);
			}
		}
	}
	return CC_NUMBER_NONE;
}

void MIDICCShortcuts::applyToModKnobs(std::array<int8_t, kNumModButtons * kNumPhysicalModKnobs>& knobs,
                                      MIDICCShortcuts const& previous) const {
	for (size_t knob = 0; knob < knobs.size(); knob++) {
		if (knobs[knob] == CC_NUMBER_NONE || knobs[knob] == previous.getCCForModKnob(knob)) {
			knobs[knob] = getCCForModKnob(knob);
		}
	}
}

char const* MIDICCShortcuts::getPadName(int32_t x, int32_t y) {
	uint32_t param = params::patchedParamShortcuts[x][y];
	if (param != params::kNoParamID) {
		return params::paramNameForFile(params::Kind::PATCHED, param, true);
	}
	param = params::unpatchedNonGlobalParamShortcuts[x][y];
	// The velocity spread pad opens the velocity editor in automation view, so a CC there couldn't be reached.
	if (param == params::kNoParamID || param == params::UNPATCHED_SPREAD_VELOCITY) {
		return nullptr;
	}
	return params::paramNameForFile(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_START + param, true);
}
