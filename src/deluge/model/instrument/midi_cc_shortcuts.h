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
#include <array>
#include <cstdint>

/// The CCs a MIDI instrument puts on the shortcut pads, e.g. CC 74 on the cutoff pad. Files name each pad by the sound
/// parameter printed on it, as MIDIFollow.XML does.
class MIDICCShortcuts {
public:
	MIDICCShortcuts() { clear(); }

	void clear();
	[[nodiscard]] bool isEmpty() const;

	/// Puts a CC on the pad of the parameter with this name. Returns false, changing nothing, if no assignable pad has
	/// that name or the CC isn't a real one.
	bool set(char const* paramName, int32_t cc);

	/// The CC on this pad as numbered inside a MIDI clip, so the mod wheel is CC_NUMBER_Y_AXIS, or CC_NUMBER_NONE.
	/// Pitch bend, aftertouch and mod wheel always have their usual pads.
	[[nodiscard]] int32_t getCC(int32_t x, int32_t y) const;

	/// The CC assigned to this pad as numbered in files, or CC_NUMBER_NONE.
	[[nodiscard]] int32_t getAssignedCC(int32_t x, int32_t y) const { return ccs_[x][y]; }

	/// Gives each gold knob the CC on the pad of the parameter it controls in a new synth, e.g. the upper knob of the
	/// cutoff / resonance button gets the cutoff pad's CC. Only changes knobs with no CC, or still with the one that
	/// @p previous, the shortcuts these replace, gave them. Knobs are ordered as in MIDIInstrument.
	void applyToModKnobs(std::array<int8_t, kNumModButtons * kNumPhysicalModKnobs>& knobs,
	                     MIDICCShortcuts const& previous) const;

	/// The name files use for this pad, or null if it can't be assigned.
	static char const* getPadName(int32_t x, int32_t y);

private:
	[[nodiscard]] int32_t getCCForModKnob(size_t knob) const;

	std::array<std::array<uint8_t, kDisplayHeight>, kDisplayWidth> ccs_;
};
