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
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include <algorithm>
#include <array>

namespace deluge::gui::menu_item {
class SynthModeSelection final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override {
		this->setValue(std::ranges::find(kModes, soundEditor.currentSound->synthMode) - kModes.begin());
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		const ::SynthMode current_value = kModes[this->getValue()];
		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();
			InstrumentClip* clip = getCurrentInstrumentClip();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
					if (isRelevant(soundDrum, 0)) {
						// A drum with no row in this clip has no params here, so it gets no model stack
						char modelStackMemory[MODEL_STACK_MAX_SIZE];
						ModelStackWithThreeMainThings* drumStack =
						    clip->getNoteRowForDrum(soundDrum) != nullptr
						        ? getModelStackFromSoundDrum(modelStackMemory, soundDrum)
						        : nullptr;
						soundDrum->changeSynthMode(current_value, currentSong, drumStack);
					}
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			soundEditor.currentSound->changeSynthMode(current_value, currentSong,
			                                          soundEditor.getCurrentModelStack(modelStackMemory));
		}
		view.setKnobIndicatorLevels();
	}

	/// The modes in the order they're listed. The physical mode is last, so leaving it out leaves the others' indices
	/// as they are
	static constexpr std::array kModes{::SynthMode::SUBTRACTIVE,    ::SynthMode::FM,  ::SynthMode::RINGMOD,
	                                   ::SynthMode::VIRTUAL_ANALOG, ::SynthMode::DX7, ::SynthMode::PHYSICAL};
	/// One name per mode in kModes
	static constexpr std::array kOptionNames{
	    l10n::String::STRING_FOR_SUBTRACTIVE,    // SynthMode::SUBTRACTIVE
	    l10n::String::STRING_FOR_FM,             // SynthMode::FM
	    l10n::String::STRING_FOR_RINGMOD,        // SynthMode::RINGMOD
	    l10n::String::STRING_FOR_VIRTUAL_ANALOG, // SynthMode::VIRTUAL_ANALOG
	    l10n::String::STRING_FOR_DX7,            // SynthMode::DX7
	    l10n::String::STRING_FOR_PHYSICAL,       // SynthMode::PHYSICAL
	};
	static_assert(kModes.size() == kNumSynthModes && kOptionNames.size() == kNumSynthModes);

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		deluge::vector<std::string_view> options;
		for (l10n::String name : kOptionNames) {
			options.push_back(l10n::getView(name));
		}
		if (!physicalSelectable()) {
			options.pop_back();
		}
		return options;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		// A DX7 is on oscillator 1 of a DX7-mode sound, or a subtractive one from an older file
		return (sound->sources[0].oscType <= kLastRingmoddableOscType || sound->sources[0].oscType == OscType::DX7)
		       && sound->sources[1].oscType <= kLastRingmoddableOscType;
	}

private:
	/// The physical mode can be chosen once it's turned on in the community features. A sound already in it (loaded
	/// from a file) shows it either way, and can be switched out of it
	[[nodiscard]] static bool physicalSelectable() {
		return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnablePhysicalEngine)
		       || (soundEditor.currentSound != nullptr && soundEditor.currentSound->synthMode == ::SynthMode::PHYSICAL);
	}
};
} // namespace deluge::gui::menu_item
