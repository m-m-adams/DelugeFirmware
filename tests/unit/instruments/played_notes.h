// Notes sent to a synth, a MIDI and a CV track as the sequencer sends them, and what each then has sounding.
#pragma once
#include "RZA1/uart/sio_char.h"
#include "firmware_host.h"
#include "instruments.h"
#include "model/instrument/cv_instrument.h"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "processing/engines/cv_engine.h"
#include "timers_interrupts/timers_interrupts.h"
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {
constexpr std::array<int16_t, kNumExpressionDimensions> kNoExpression{};

// The notes sent from the MIDI DIN port, e.g. "+60 -60 "
class SentMidi {
public:
	std::map<int32_t, int32_t> sounding; // How many note-ons each note has had without a note-off

	SentMidi() { take(); }

	// Every note-on (+), note-off (-) and note's aftertouch (~) sent since last time
	std::string take() {
		{
			CriticalSectionGuard guard;
			midiEngine.flushAllQueuedMIDI(guard);
		}
		std::string sent;
		auto& port = uartItems[UART_ITEM_MIDI];
		for (int32_t i = 0; i + 2 < port.txBufferWritePos; i += 3) {
			const int32_t type = static_cast<uint8_t>(midiTxBuffer[i]) >> 4;
			const int32_t note = midiTxBuffer[i + 1];
			if (type == 9 || type == 8) {
				const bool on = type == 9 && midiTxBuffer[i + 2] != 0;
				sent += (on ? "+" : "-") + std::to_string(note) + " ";
				sounding[note] += on ? 1 : -1;
			}
			else if (type == 10) {
				sent += "~" + std::to_string(note) + " ";
			}
		}
		port.txBufferWritePos = port.txBufferReadPos = 0;
		return sent;
	}

	// The notes left on, or with more note-offs than note-ons
	std::string unpaired() {
		take();
		std::string notes;
		for (auto [note, count] : sounding) {
			if (count != 0) {
				notes += std::to_string(note) + "x" + std::to_string(count) + " ";
			}
		}
		return notes;
	}
};

class PlayedNotes {
public:
	Instruments world;
	InstrumentClip* midi_clip = world.addMidiClip();
	InstrumentClip* cv_clip = world.addCvClip();
	MelodicInstrument* midi = static_cast<MelodicInstrument*>(midi_clip->output);
	MelodicInstrument* cv = static_cast<MelodicInstrument*>(cv_clip->output);
	SoundInstrument* synth = world.synth;
	SentMidi sent;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};

	PlayedNotes() {
		firmware_host::voices_start_at_once = true;
		synth->setupPatchingForAllParamManagers(world.song);
		cvEngine.sendNote(false, 0, ALL_NOTES_OFF);
	}
	~PlayedNotes() {
		firmware_host::voices_start_at_once = false;
		for (MelodicInstrument* track : tracks()) {
			track->arpeggiator.reset();
		}
		synth->killAllVoices();
		AudioEngine::VoicePool::get().clear();
	}
	PlayedNotes(const PlayedNotes&) = delete;
	PlayedNotes& operator=(const PlayedNotes&) = delete;
	PlayedNotes(PlayedNotes&&) = delete;
	PlayedNotes& operator=(PlayedNotes&&) = delete;

	[[nodiscard]] std::array<MelodicInstrument*, 3> tracks() const { return {synth, midi, cv}; }

	ModelStackWithThreeMainThings* stackFor(MelodicInstrument* track) {
		Clip* clip = track->getActiveClip();
		return world.stack(memory)->addTimelineCounter(clip)->addOtherTwoThingsButNoNoteRow(track->toModControllable(),
		                                                                                    &clip->paramManager);
	}
	void on(MelodicInstrument* track, int32_t note) {
		track->sendNote(stackFor(track), true, note, kNoExpression.data());
	}
	void off(MelodicInstrument* track, int32_t note) {
		track->sendNote(stackFor(track), false, note, kNoExpression.data());
	}

	// Moves the note that a held note is sounding to another pitch, as a track that transposes would have played it
	void playAs(MelodicInstrument* track, int32_t note, int32_t pitch) {
		SoundingNote& sounding = *track->arpeggiator.sounding.find(note);
		const SoundingNote before = sounding;
		sounding.played = pitch;
		ArpNote* held = track->arpeggiator.findHeldNote(note);
		if (track == synth) {
			auto* stack = stackFor(track)->addSoundFlags();
			synth->noteOffPostArpeggiator(stack, before.played);
			synth->noteOnPostArpeggiator(stack, note, pitch, 64, held->mpeValues, 0, 0, 0);
		}
		else {
			auto* non_audio = static_cast<NonAudioInstrument*>(track);
			non_audio->noteOffPostArp(before, kDefaultLiftValue);
			non_audio->noteOnPostArp(sounding, held);
		}
	}

	static ArpeggiatorSettings& arpOf(MelodicInstrument* track) {
		return static_cast<InstrumentClip*>(track->getActiveClip())->arpSettings;
	}
	static void setArp(MelodicInstrument* track, bool on) {
		ArpeggiatorSettings& arp = arpOf(track);
		arp.mode = on ? ArpMode::ARP : ArpMode::OFF;
		arp.syncLevel = SYNC_LEVEL_16TH;
		arp.syncType = SYNC_TYPE_EVEN;
		arp.numOctaves = 2;
		arp.octaveMode = ArpOctaveMode::UP;
		arp.noteMode = ArpNoteMode::UP;
	}
	// Steps the track's arp, a period at a time
	void steps(MelodicInstrument* track, int32_t count = 1) {
		for (int32_t s = 0; s < count; s++) {
			step_++;
			track->doTickForwardForArp(world.stack(memory), step_ * arpOf(track).getTicksPerPeriod());
		}
	}

	// The notes of the synth's voices that aren't releasing, lowest first
	[[nodiscard]] std::vector<int32_t> voices() const {
		std::vector<int32_t> notes;
		for (const auto& voice : synth->voices()) {
			if (voice->envelopes[0].state < EnvelopeStage::RELEASE) {
				notes.push_back(voice->noteCodeAfterArpeggiation);
			}
		}
		std::ranges::sort(notes);
		return notes;
	}
	// The notes the track is sounding, lowest first, e.g. "60 64 "
	std::string playing(MelodicInstrument* track) {
		std::vector<int32_t> notes;
		if (track == synth) {
			notes = voices();
		}
		else if (track == cv) {
			if (cvEngine.gateChannels[0].on) {
				notes.push_back(cvEngine.cvChannels[0].noteCurrentlyPlaying);
			}
		}
		else {
			sent.take();
			for (auto [note, count] : sent.sounding) {
				notes.insert(notes.end(), std::max(count, 0), note);
			}
		}
		std::string names;
		for (int32_t note : notes) {
			names += std::to_string(note) + " ";
		}
		return names;
	}

private:
	int32_t step_ = 0;
};
} // namespace
