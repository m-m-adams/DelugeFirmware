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

#include <cstdint>
#include <optional>

namespace deluge::io::midi::nrpn {

constexpr int32_t kMax = 16383;

/// An NRPN's 14 bits, as the two CCs it's selected with
struct Number {
	uint8_t page; ///< CC 99
	uint8_t item; ///< CC 98
	bool operator==(const Number&) const = default;
};

struct Message {
	Number number;
	uint16_t value;
	bool operator==(const Message&) const = default;
};

/// Puts together one input channel's NRPN messages from its CCs
class Input {
public:
	/// The message this CC finishes, if it does
	std::optional<Message> receive(uint8_t cc, uint8_t value) {
		switch (cc) {
		case 99:
			number_.page = value;
			selected_ = true;
			return std::nullopt;
		case 98:
			number_.item = value;
			selected_ = true;
			return std::nullopt;
		case 100:
		case 101: // The data is an RPN's from here
			selected_ = false;
			return std::nullopt;
		case 6:
			if (!selected_ || number_ == kNull) {
				return std::nullopt;
			}
			msb_ = value;
			// Acting on the coarse half alone would step away from the value and back
			if (number_ == fine_number_ && !awaiting_fine_) {
				awaiting_fine_ = true;
				return std::nullopt;
			}
			fine_number_ = kNull;
			awaiting_fine_ = false;
			// Seven bits still reach both ends
			return Message{number_, static_cast<uint16_t>(value == 127 ? kMax : value << 7)};
		case 38:
			if (!selected_ || number_ == kNull) {
				return std::nullopt;
			}
			fine_number_ = number_;
			awaiting_fine_ = false;
			return Message{number_, static_cast<uint16_t>((msb_ << 7) | value)};
		default:
			return std::nullopt;
		}
	}

private:
	static constexpr Number kNull{127, 127};
	Number number_{kNull};
	Number fine_number_{kNull}; ///< The last to come with a fine half
	uint8_t msb_{0};
	bool selected_{false};
	bool awaiting_fine_{false};
};

} // namespace deluge::io::midi::nrpn
