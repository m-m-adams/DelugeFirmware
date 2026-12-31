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

#include <cstddef>
#include <cstdint>
#include <optional>

class Clip;
namespace deluge::gui {
class MenuItem;
}

// The settings of the sound menus MIDI Follow sets by NRPN, e.g. oscillator and filter types
// (docs/dev/midi_follow_nrpn.md). They're edited through their menu items, so they're offered, limited and applied just
// as the menus do it.
namespace deluge::gui::midi_settings {

/// Whether menu items can be used now: not while the card is being read or a file chosen
bool available();
/// Sets a setting of what clip plays from an NRPN's 14 bits. Does nothing if it has no such setting now
void set(Clip* clip, uint8_t number, int32_t value);
/// What an NRPN would set a setting to its value with
std::optional<uint16_t> get(Clip* clip, uint8_t number);
/// Called by a menu item the user has edited, to send its new value to the controller
void edited(MenuItem const* item);
/// The numbers in use, by index
std::optional<uint8_t> numberAt(size_t index);
std::optional<uint8_t> numberOf(MenuItem const* item);

} // namespace deluge::gui::midi_settings
