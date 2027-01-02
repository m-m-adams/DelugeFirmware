/*
 * Copyright (c) 2014-2023 Synthstrom Audible Limited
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
#include "gui/l10n/l10n.h"
#include "gui/menu_item/midi/input_channel.h"
#include "gui/menu_item/selection.h"
#include "gui/menu_item/toggle.h"
#include "gui/views/view.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_transpose.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"

namespace deluge::gui::menu_item::midi {
class TransposeChannel final : public InputChannel {
public:
	using InputChannel::InputChannel;

private:
	[[nodiscard]] LearnedMIDI& input() const override {
		return midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)];
	}
};

/// Actions > Transpose in a MIDI clip's menu: whether the clip's notes transpose the other tracks instead of going out
/// on a MIDI channel. The only way to route a clip to transpose (#5356); SELECT never does.
class RouteToTranspose final : public Toggle {
public:
	using Toggle::Toggle;
	void readCurrentValue() override {
		Output* output = getCurrentOutput();
		this->setValue(output->type == OutputType::MIDI_OUT
		               && static_cast<NonAudioInstrument*>(output)->getChannel() == MIDI_CHANNEL_TRANSPOSE);
	}
	void writeCurrentValue() override {
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack = currentSong->setupModelStackWithCurrentClip(modelStackMemory);
		view.setClipRoutedToTranspose(modelStack, this->getValue());
		readCurrentValue(); // Shows where the clip ended up, if the change wasn't allowed
	}
	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return getCurrentOutput()->type == OutputType::MIDI_OUT;
	}
};

/// How new tracks follow the transpose track
class StartingTransposeMode : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override { this->setValue(MIDITranspose::startingMode); }
	void writeCurrentValue() override { MIDITranspose::startingMode = this->getValue<TransposeMode>(); }
	deluge::vector<std::string_view> getOptions(OptType /*optType*/) override {
		using enum l10n::String;
		return {
		    l10n::getView(STRING_FOR_SCALE),
		    l10n::getView(STRING_FOR_CHROMATIC),
		    l10n::getView(STRING_FOR_VOICE_LEAD),
		    l10n::getView(STRING_FOR_OFF),
		};
	}
};

/// Actions > Follow transpose in a synth, MIDI or CV clip's menu: the track's own mode
class FollowTranspose final : public StartingTransposeMode {
public:
	using StartingTransposeMode::StartingTransposeMode;
	void readCurrentValue() override { this->setValue(track()->transposeMode()); }
	void writeCurrentValue() override { track()->setTransposeMode(this->getValue<TransposeMode>()); }
	bool isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const override {
		return track() != nullptr && !track()->needsEarlyPlayback();
	}

private:
	static MelodicInstrument* track() { return MelodicInstrument::from(*getCurrentOutput()); }
};
} // namespace deluge::gui::menu_item::midi
