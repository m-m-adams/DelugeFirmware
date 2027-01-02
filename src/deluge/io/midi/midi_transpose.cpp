#include "midi_transpose.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "util/functions.h"

namespace MIDITranspose {

TransposeMode startingMode;
HeldTransposeNotes held;

void noteOn(int32_t note, bool hasRelease) {
	held.press(note, hasRelease);
}

void noteOff(int32_t note) {
	held.release(note);
}

int32_t referenceNote(MusicalKey const& key) {
	const int32_t pitchClass = mod(key.rootNote, 12);
	return pitchClass < 6 ? 60 + pitchClass : 48 + pitchClass;
}

int32_t shiftNote(TransposeMode mode, int32_t note, int32_t transposeNote, MusicalKey const& key) {
	if (mode == TransposeMode::OFF) {
		return note;
	}
	const int32_t semitones = transposeNote - referenceNote(key);
	int32_t shifted = note;
	if (mode == TransposeMode::CHROMATIC) {
		shifted += semitones;
	}
	else {
		const int32_t degree = key.degreeOf(transposeNote);
		if (degree < 0) {
			return note;
		}
		const int32_t octaves = (semitones - key.intervalOf(transposeNote)) / 12;
		const int32_t steps = octaves * key.modeNotes.count() + degree;

		// An accidental keeps its distance from the note it's displayed on, as when the screen's notes are transposed
		const int32_t anchor = key.accidentalAnchor(note, key.prefersFlats());
		shifted = anchor;
		for (int32_t i = 0; i < std::abs(steps); i++) {
			shifted = Song::incrementYNoteInKey(shifted, steps, mode == TransposeMode::VOICE_LEAD, key);
		}
		shifted += note - anchor;
	}
	while (shifted < 0) {
		shifted += 12;
	}
	while (shifted > 127) {
		shifted -= 12;
	}
	return shifted;
}

int32_t shift(TransposeMode mode, int32_t note) {
	const MusicalKey& key = currentSong->key;
	const std::optional<int16_t> transposeNote =
	    held.newest([&](int16_t heldNote) { return mode == TransposeMode::CHROMATIC || key.isInKey(heldNote); });
	return transposeNote ? shiftNote(mode, note, *transposeNote, key) : note;
}

void exitScaleModeForMIDITransposeClips() {
	if (currentUIMode == UI_MODE_NONE && getRootUI()->getUIContextType() == UIType::INSTRUMENT_CLIP) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		if (clip != nullptr) {
			if (clip->output->type == OutputType::MIDI_OUT && startingMode == TransposeMode::CHROMATIC
			    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
				instrumentClipView.exitScaleMode();
				clip->inScaleMode = false;
			}
		}
	}
}

} // namespace MIDITranspose
