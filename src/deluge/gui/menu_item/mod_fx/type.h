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
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"

namespace deluge::gui::menu_item::mod_fx {

class Type : public Selection {
	static constexpr int32_t kFirstTestWarble = util::to_underlying(LFOType::WARBLER_1_3);

public:
	using Selection::Selection;

	void readCurrentValue() override {
		ModControllableAudio const& sound = *soundEditor.currentModControllable;
		int32_t value = util::to_underlying(sound.modFXType_);
		if (sound.modFXType_ == ModFXType::WARBLE && sound.modfx.warbleType != LFOType::WARBLER) {
			value = kNumModFXTypes + util::to_underlying(sound.modfx.warbleType) - kFirstTestWarble;
		}
		this->setValue(value);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		// The entries past the real types are warbles to compare
		const int32_t value = this->getValue();
		const bool testWarble = value >= kNumModFXTypes;
		const auto current_value = testWarble ? ModFXType::WARBLE : static_cast<ModFXType>(value);
		const auto warbleType =
		    testWarble ? static_cast<LFOType>(value - kNumModFXTypes + kFirstTestWarble) : LFOType::WARBLER;
		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();

			bool some_error = false;
			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
					soundDrum->modfx.warbleType = warbleType;
					if (!soundDrum->setModFXType(current_value)) {
						some_error = true;
					}
				}
			}
			if (some_error) {
				display->displayError(Error::INSUFFICIENT_RAM);
			}
		}
		// Or, the normal case of just one sound
		else {
			soundEditor.currentModControllable->modfx.warbleType = warbleType;
			if (!soundEditor.currentModControllable->setModFXType(current_value)) {
				display->displayError(Error::INSUFFICIENT_RAM);
			}
		}
	}

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		auto names = modfx::getModNames();
		for (std::string_view name : std::initializer_list<std::string_view>{
		         "Warble 1.3", "Warble main", "Warble half", "Warble expo", "Warble 4x", "Warble all 3", "Warble ramp",
		         "Warble half+ramp", "Warble squared", "Warble sq+4x"}) {
			names.push_back(name);
		}
		return names;
	}

	[[nodiscard]] int32_t getOccupiedSlots() const override {
		// Occupy the whole page in the horizontal menu
		return 4;
	}

	[[nodiscard]] bool showNotification() const override { return false; }
	[[nodiscard]] bool showColumnLabel() const override { return false; }

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		OLED::main.drawHorizontalLine(kScreenTitleSeparatorY, 0, OLED_MAIN_WIDTH_PIXELS - 1);
		drawPixelsForOled();
	}
};
} // namespace deluge::gui::menu_item::mod_fx
