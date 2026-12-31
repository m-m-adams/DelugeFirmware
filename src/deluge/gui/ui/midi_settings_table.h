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

#include "gui/menu_item/enumeration.h"
#include "gui/menu_item/number.h"
#include "gui/menu_item/toggle.h"
#include <cstdint>
#include <span>
#include <variant>

namespace deluge::gui::midi_settings {

/// What has a setting
enum class Of : uint8_t {
	SOUND, ///< A synth or a drum
	SYNTH,
	DRUM,
	AUDIO_CLIP,
	SOUND_OR_AUDIO_CLIP,
	EFFECTS, ///< Any of those, or a kit with AFFECT ENTIRE
	ARP,     ///< A synth, a drum of any type or a kit with AFFECT ENTIRE
	INSTRUMENT_CLIP,
};

/// How a setting's value goes on an NRPN's
enum class Encoding : uint8_t {
	PLAIN,       ///< An option's number in the coarse half, or a number spread over the whole
	WITHOUT_DX7, ///< Oscillator 2's type, whose menu leaves out DX7. The others keep oscillator 1's numbers
	LPF_MODE,    ///< Likewise the lowpass filter's, where it has no lowpass gate
	CENTS,       ///< Semitones from 64 in the coarse half, and cents above in the fine half
};

struct Setting {
	Setting(uint8_t number, Of of, auto& menu, Encoding encoding = Encoding::PLAIN, uint8_t source = 0)
	    : number(number), of(of), encoding(encoding), source(source), item(&menu), as(&menu) {}
	uint8_t number;
	Of of;
	Encoding encoding;
	uint8_t source; ///< The oscillator or modulator the menu item is for
	MenuItem* item;
	std::variant<menu_item::Enumeration*, menu_item::Toggle*, menu_item::Number*> as;
};

/// Every setting with a number, with the menu items (menus.cpp)
std::span<Setting const> settings();
/// The oscillator the setting with this number is of, or 0
uint8_t sourceOf(uint8_t number);

} // namespace deluge::gui::midi_settings
