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
#include <algorithm>
#include <cstdint>
#include <etl/vector.h>

constexpr uint32_t ARP_MAX_INSTRUCTION_NOTES = 4;
constexpr int16_t ARP_NOTE_NONE = 32767;

/// A note an arpeggiator has started and not yet ended. What it's playing on is between it and its track: the arp says
/// which pitch it wants, the track which pitch and MIDI channel it played.
struct SoundingNote {
	int16_t source; ///< The held note it came from
	int16_t pitch;  ///< The pitch the arp asked for
	/// The pitch the track played, which is the one to switch off. ARP_NOTE_NONE until the track plays it, so that
	/// it isn't taken for a note on the pitch that the arp asked for
	int16_t played{ARP_NOTE_NONE};
	uint8_t memberChannel{MIDI_CHANNEL_NONE}; ///< The MIDI channel the track played it on
	bool gliding{false};                      ///< The arp is gliding from it: it ends after the next note starts
};

/// Notes which have ended, for the track to switch off. Room for a chord and the chord it was glided from
using EndedNotes = etl::vector<SoundingNote, ARP_MAX_INSTRUCTION_NOTES * 2>;

/// The notes an arpeggiator has sounding, oldest first. Any arp that starts its notes here gets each one's note-off on
/// the pitch and channel it was played on, whatever has changed since.
class SoundingNotes {
public:
	/// The storage is the owner's, so each kind of arp can have as much as it needs. It's fixed: this is used while
	/// rendering audio, which mustn't allocate
	explicit SoundingNotes(etl::ivector<SoundingNote>& storage) : notes_(storage) {}

	/// Returns null if there's no room, and then the note mustn't be played, as nothing could switch it off. Starting a
	/// note again returns its entry, so that notes which never get a note-off (one-shot samples) don't pile up. Valid
	/// until a note next ends
	SoundingNote* start(int16_t source, int16_t pitch) {
		auto* existing = std::ranges::find_if(notes_, [&](SoundingNote const& note) {
			return note.source == source && note.pitch == pitch && !note.gliding;
		});
		if (existing != notes_.end()) {
			return existing;
		}
		if (notes_.full()) {
			return nullptr;
		}
		notes_.push_back({.source = source, .pitch = pitch});
		return &notes_.back();
	}

	/// Moves the notes that match to `ended`, as many as fit
	template <typename Matches>
	void end(EndedNotes& ended, Matches matches) {
		for (auto* note = notes_.begin(); note != notes_.end() && !ended.full();) {
			if (matches(*note)) {
				ended.push_back(*note);
				note = notes_.erase(note);
			}
			else {
				++note;
			}
		}
	}

	/// The note a held note is sounding, or null
	SoundingNote* find(int16_t source) {
		auto* found = std::ranges::find_if(
		    notes_, [&](SoundingNote const& note) { return note.source == source && !note.gliding; });
		return found == notes_.end() ? nullptr : found;
	}

	/// Whether any note is on this pitch, as the track played it
	[[nodiscard]] bool isPlaying(int16_t played) const {
		return std::ranges::any_of(notes_, [&](SoundingNote const& note) { return note.played == played; });
	}

	void clear() { notes_.clear(); }

	SoundingNote* begin() { return notes_.begin(); }
	SoundingNote* end() { return notes_.end(); }

private:
	etl::ivector<SoundingNote>& notes_;
};
