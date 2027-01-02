/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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
#include <cstdint>
#include <etl/vector.h>
#include <optional>
#include <ranges>

class MusicalKey;

/// The notes held on the transpose track, oldest first. The newest decides the shift
class HeldTransposeNotes {
public:
	/// A note without a release (a CC or program change) lasts until the next press
	void press(int16_t note, bool hasRelease) {
		etl::erase_if(notes_, [](Held const& held) { return !held.hasRelease; });
		if (notes_.full()) {
			notes_.erase(notes_.begin());
		}
		notes_.push_back({note, hasRelease});
	}

	/// The track and a keyboard can hold the same note, so this releases one of them
	void release(int16_t note) {
		auto* held = std::ranges::find(notes_, note, &Held::note);
		if (held != notes_.end()) {
			notes_.erase(held);
		}
	}

	void clear() { notes_.clear(); }

	/// The newest note that's accepted
	template <typename Accepts>
	std::optional<int16_t> newest(Accepts accepts) const {
		for (Held const& held : std::views::reverse(notes_)) {
			if (accepts(held.note)) {
				return held.note;
			}
		}
		return std::nullopt;
	}

private:
	struct Held {
		int16_t note;
		bool hasRelease;
	};
	etl::vector<Held, 16> notes_;
};

/// The transpose track (and the learned MIDI channel that works like it) shifts the notes of the tracks that follow it
/// as they're played. It never changes the song's key, or a clip.
namespace MIDITranspose {
extern TransposeMode startingMode; ///< For tracks that don't have their own yet
extern HeldTransposeNotes held;

void noteOn(int32_t note, bool hasRelease);
void noteOff(int32_t note);

/// The transpose note which doesn't shift: the key's root note nearest middle C
int32_t referenceNote(MusicalKey const& key);
/// Where a transpose note moves a note to
int32_t shiftNote(TransposeMode mode, int32_t note, int32_t transposeNote, MusicalKey const& key);
/// Where the held transpose notes move a note to, in the song's key
int32_t shift(TransposeMode mode, int32_t note);

void exitScaleModeForMIDITransposeClips();
}; // namespace MIDITranspose
