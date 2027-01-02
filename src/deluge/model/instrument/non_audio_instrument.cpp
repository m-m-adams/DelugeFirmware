/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/instrument/non_audio_instrument.h"
#include "definitions_cxx.hpp"
#include "dsp/stereo_sample.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param.h"
#include "processing/engines/cv_engine.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <cstring>

void NonAudioInstrument::renderOutput(ModelStack* modelStack, std::span<StereoSample> output, int32_t* reverbBuffer,
                                      int32_t reverbAmountAdjust, int32_t sideChainHitPending,
                                      bool shouldLimitDelayFeedback, bool isClipActive) {
	// MIDI / CV arpeggiator
	if (activeClip) {
		InstrumentClip* activeInstrumentClip = (InstrumentClip*)activeClip;

		if (activeInstrumentClip->arpSettings.mode != ArpMode::OFF) {
			uint32_t gateThreshold = (uint32_t)activeInstrumentClip->arpSettings.gate + 2147483648;
			uint32_t phaseIncrement = activeInstrumentClip->arpSettings.getPhaseIncrement(
			    getFinalParameterValueExp(paramNeutralValues[deluge::modulation::params::GLOBAL_ARP_RATE],
			                              cableToExpParamShortcut(activeInstrumentClip->arpSettings.rate)));

			ArpReturnInstruction instruction;

			arpeggiator.render(&activeInstrumentClip->arpSettings, &instruction, output.size(), gateThreshold,
			                   phaseIncrement);

			playArpInstruction(instruction);
		}
	}
}

void NonAudioInstrument::playNote(SoundingNote& note, int16_t pitch, ArpNote* arpNote, int32_t liftVelocity) {
	auto* same_pitch = std::ranges::find(arpeggiator.sounding, pitch, &SoundingNote::played);
	if (same_pitch != arpeggiator.sounding.end()) {
		noteOffPostArp(*same_pitch, liftVelocity);
	}
	note.played = pitch;
	noteOnPostArp(note, arpNote);
	// Whichever of them ends last switches the pitch off, on the MPE channel it's playing on now
	for (SoundingNote& sounding : arpeggiator.sounding) {
		if (sounding.played == pitch) {
			sounding.memberChannel = note.memberChannel;
		}
	}
}

void NonAudioInstrument::moveNote(ModelStackWithThreeMainThings* /*modelStack*/, SoundingNote& note, ArpNote& held,
                                  int16_t pitch) {
	const SoundingNote before = note;
	playNote(note, pitch, &held, kDefaultLiftValue);
	if (!arpeggiator.sounding.isPlaying(before.played)) {
		noteOffPostArp(before, kDefaultLiftValue);
	}
}

void NonAudioInstrument::playArpInstruction(ArpReturnInstruction const& instruction, int32_t liftVelocity) {
	arpeggiator.sounding.forEachToRelease(instruction.notesOff,
	                                      [&](SoundingNote const& note) { noteOffPostArp(note, liftVelocity); });
	for (SoundingNote* sounding : instruction.notesOn) {
		const int16_t pitch = sounding->played == ARP_NOTE_NONE ? pitchToPlay(sounding->pitch) : sounding->played;
		sounding->played = ARP_NOTE_NONE;
		playNote(*sounding, pitch, instruction.arpNoteOn, liftVelocity);
	}
}

void NonAudioInstrument::sendNote(ModelStackWithThreeMainThings* modelStack, bool isOn, int32_t noteCodePreArp,
                                  int16_t const* mpeValues, int32_t fromMIDIChannel, uint8_t velocity,
                                  uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate) {

	ArpeggiatorSettings* arpSettings = nullptr;
	if (activeClip) {
		arpSettings = &((InstrumentClip*)activeClip)->arpSettings;
	}

	ArpReturnInstruction instruction;

	// Note on
	if (isOn) {

		// Run everything by the Arp...
		arpeggiator.noteOn(arpSettings, noteCodePreArp, velocity, &instruction, fromMIDIChannel, mpeValues);

		playArpInstruction(instruction);
	}

	// Note off
	else {

		// Run everything by the Arp...
		arpeggiator.noteOff(arpSettings, noteCodePreArp, &instruction);

		// Only a CV track returns to a note that's still held, like a mono synth
		if (type != OutputType::CV) {
			instruction.notesOn.clear();
		}
		playArpInstruction(instruction, velocity);
	}
}

// Inherit / overrides from both MelodicInstrument and ModControllable
void NonAudioInstrument::polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
                                                                  int32_t channelOrNoteNumber,
                                                                  MIDICharacteristic whichCharacteristic) {
	int32_t n;
	int32_t nEnd;

	// If for note, we can search right to it.
	if (whichCharacteristic == MIDICharacteristic::NOTE) {
		n = arpeggiator.notes.search(channelOrNoteNumber, GREATER_OR_EQUAL);
		if (n < arpeggiator.notes.getNumElements()) {
			nEnd = 0;
			goto lookAtArpNote;
		}
		return;
	}

	nEnd = arpeggiator.notes.getNumElements();

	for (n = 0; n < nEnd; n++) {
lookAtArpNote:
		ArpNote* arpNote = (ArpNote*)arpeggiator.notes.getElementAddress(n);
		if (arpNote->inputCharacteristics[util::to_underlying(whichCharacteristic)] == channelOrNoteNumber) {

			// Update the MPE value in the ArpNote. If arpeggiating, it'll get read from there the next time there's a
			// note-on-post-arp. I realise this is potentially frequent writing when it's only going to be read
			// occasionally, but since we're already this far (the Instrument being notified), it's hardly any extra
			// work.
			arpNote->mpeValues[expressionDimension] = newValue >> 16;

			if (ArpeggiatorBase::arpIsOff(getArpSettings())) {
				for (SoundingNote const& sounding : arpeggiator.sounding) {
					if (sounding.played != ARP_NOTE_NONE
					    && sounding.source
					           == arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)]) {
						polyphonicExpressionEventPostArpeggiator(newValue, expressionDimension, sounding);
					}
				}
			}
		}
	}
}

// Returns num ticks til next arp event
int32_t NonAudioInstrument::doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) {
	if (!activeClip) {
		return 2147483647;
	}

	ArpReturnInstruction instruction;

	int32_t ticksTilNextArpEvent = arpeggiator.doTickForward(&((InstrumentClip*)activeClip)->arpSettings, &instruction,
	                                                         currentPos, activeClip->currentlyPlayingReversed);

	playArpInstruction(instruction);

	return ticksTilNextArpEvent;
}

// Unlike other Outputs, these don't have ParamManagers backed up at the Song level
ParamManager* NonAudioInstrument::getParamManager(Song* song) {

	if (activeClip) {
		return &activeClip->paramManager;
	}
	else {
		return nullptr;
	}
}

bool NonAudioInstrument::readTagFromFile(Deserializer& reader, char const* tagName) {

	char const* slotXMLTag = getSlotXMLTag();

	if (!strcmp(tagName, slotXMLTag)) {
		setChannel(reader.readTagOrAttributeValueInt());
	}

	else {
		return MelodicInstrument::readTagFromFile(reader, tagName);
	}

	reader.exitTag();
	return true;
}

bool NonAudioInstrument::needsEarlyPlayback() const {
	return (type == OutputType::MIDI_OUT && channel == MIDI_CHANNEL_TRANSPOSE);
}
