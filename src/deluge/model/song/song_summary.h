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

#pragma once

#include "model/scale/musical_key.h"
#include "util/d_stringbuf.h"

class Deserializer;

/// A song's tempo and key: what a performer wants to know before mixing into it.
struct SongSummary {
	/// 0 if not known.
	float bpm{0};
	/// Has no modeNotes if not known.
	MusicalKey key;

	/// Reads the summary from a song file that has just been opened, stopping as soon as it has everything. Songs keep
	/// these values ahead of their tracks, so this only takes the start of the file.
	void readFromFile(Deserializer& reader);

	/// Appends e.g. "128 F# MINOR", leaving out whatever isn't known. If that would be longer than maxChars, appends
	/// e.g. "128 F# MIN" instead, which is at most 12 characters.
	void append(StringBuf& buffer, size_t maxChars) const;

private:
	void appendWithScaleName(StringBuf& buffer, char const* scaleName) const;
};
