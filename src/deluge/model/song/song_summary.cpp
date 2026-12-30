/*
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

#include "model/song/song_summary.h"
#include "definitions_cxx.hpp"
#include "model/scale/preset_scales.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <array>
#include <cstring>
#include <string_view>

namespace {

// In the order of the Scale enum, ending with USER_SCALE
constexpr std::array<char const*, NUM_ALL_SCALES> kShortScaleNames = {
    "MAJ",  "MIN",  "DOR",  "PHR",  "LYD",  "MIX",  "LOC",  "MELO", "HARM",
    "HUNG", "MARV", "ARAB", "WHOL", "BLUE", "PENT", "HIRA", "USER",
};

} // namespace

void SongSummary::readFromFile(Deserializer& reader) {
	uint32_t timePerTimerTick = 0;
	uint32_t timerTickFraction = 0;
	int32_t magnitude = 0;
	bool gotRootNote = false;
	NoteSet modeNotes;

	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "timePerTimerTick")) {
			timePerTimerTick = reader.readTagOrAttributeValueInt();
			reader.exitTag("timePerTimerTick");
		}
		else if (!strcmp(tagName, "timerTickFraction")) {
			timerTickFraction = reader.readTagOrAttributeValueInt();
			reader.exitTag("timerTickFraction");
		}
		else if (!strcmp(tagName, "inputTickMagnitude")) {
			magnitude = reader.readTagOrAttributeValueInt();
			reader.exitTag("inputTickMagnitude");
		}
		else if (!strcmp(tagName, "rootNote")) {
			key.rootNote = reader.readTagOrAttributeValueInt();
			gotRootNote = true;
			reader.exitTag("rootNote");
		}
		else if (!strcmp(tagName, "modeNotes")) {
			reader.match('[');
			while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "modeNote")) {
					modeNotes.addUntrusted(reader.readTagOrAttributeValueInt());
					reader.exitTag("modeNote", true);
				}
				else {
					reader.exitTag(tagName);
				}
			}
			break; // The last of what we want
		}
		else if (!strcmp(tagName, "instruments") || !strcmp(tagName, "tracks") || !strcmp(tagName, "sessionClips")) {
			break; // The bulk of the song starts here - what we haven't seen yet isn't in the file
		}
		else {
			reader.exitTag(tagName);
		}
	}

	key.modeNotes = gotRootNote ? modeNotes : NoteSet{};

	// A damaged file could hold any magnitude, and it gets used as a shift
	if (timePerTimerTick != 0 && magnitude > -16 && magnitude < 16) {
		bpm = Song::calculateBPM(timePerTimerTick + timerTickFraction / 4294967296.0f, magnitude);
	}
}

void SongSummary::appendWithScaleName(StringBuf& buffer, char const* scaleName) const {
	bool hasBPM = bpm > 0;
	if (hasBPM) {
		if (bpm >= 9999.5f) {
			buffer.append("FAST");
		}
		else {
			buffer.appendInt(static_cast<int32_t>(bpm + 0.5f));
		}
	}

	if (!key.modeNotes.isEmpty()) {
		if (hasBPM) {
			buffer.append(" ");
		}
		char noteName[kNoteCodeStringBufferSize];
		noteCodeToString(key.rootNote, noteName, nullptr, false, !key.prefersFlats());
		buffer.append(noteName);
		buffer.append(" ");
		buffer.append(scaleName);
	}
}

void SongSummary::append(StringBuf& buffer, size_t maxChars) const {
	Scale scale = getScale(key.modeNotes);
	size_t start = buffer.size();
	appendWithScaleName(buffer, getScaleName(scale));
	if (buffer.size() - start > maxChars) {
		buffer.truncate(start);
		appendWithScaleName(buffer, kShortScaleNames[scale]);
	}
}
