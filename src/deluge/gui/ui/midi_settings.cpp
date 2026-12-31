/*
 * Copyright © 2026 Mark Adams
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

#include "gui/ui/midi_settings.h"
#include "gui/menu_item/enumeration.h"
#include "gui/menu_item/number.h"
#include "gui/menu_item/toggle.h"
#include "gui/ui/midi_settings_table.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/nrpn_input.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include <algorithm>

extern "C" uint8_t currentlyAccessingCard;

namespace deluge::gui::midi_settings {

namespace nrpn = deluge::io::midi::nrpn;

/// Points the sound editor at what a clip plays while it lives, so menu items can be used on it without opening a menu,
/// then puts back what it was editing. As SoundEditor::setup() does it, but for the menus themselves
class BorrowSoundEditor {
public:
	BorrowSoundEditor(Clip* clip, int32_t source_index);
	~BorrowSoundEditor();
	BorrowSoundEditor(BorrowSoundEditor const&) = delete;
	BorrowSoundEditor& operator=(BorrowSoundEditor const&) = delete;
	/// Whether there was anything to point it at
	[[nodiscard]] explicit operator bool() const { return valid_; }
	/// Whether a menu is open on the same thing
	[[nodiscard]] bool menuIsOpen() const { return menu_is_open_; }

private:
	struct Context {
		Sound* sound{nullptr};
		bool allows_note_tails{true};
		ModControllableAudio* mod_controllable{nullptr};
		int8_t source_index{0};
		Source* source{nullptr};
		ParamManagerForTimeline* param_manager{nullptr};
		SideChain* sidechain{nullptr};
		ArpeggiatorSettings* arp_settings{nullptr};
		::MultiRange* range{nullptr};
		SampleControls* sample_controls{nullptr};
		VoicePriority* priority{nullptr};
		int16_t range_index{0};
		uint8_t navigation_depth{0};
		bool selected_note_row{false};
		bool kit_global_fx{false};
	};
	static Context get();
	static void set(Context const& context);
	static bool contextOf(Clip* clip, Context& context);

	Song::BorrowCurrentClip clip_;
	Context own_;
	int32_t own_range_{-1}; ///< Where in its source the range being edited is, as an edit can move them
	bool valid_{false};
	bool menu_is_open_{false};
};

BorrowSoundEditor::Context BorrowSoundEditor::get() {
	SoundEditor& editor = soundEditor;
	return {editor.currentSound,          editor.allowsNoteTails,    editor.currentModControllable,
	        editor.currentSourceIndex,    editor.currentSource,      editor.currentParamManager,
	        editor.currentSidechain,      editor.currentArpSettings, editor.currentMultiRange,
	        editor.currentSampleControls, editor.currentPriority,    editor.currentMultiRangeIndex,
	        editor.navigationDepth,       editor.selectedNoteRow,    editor.setupKitGlobalFXMenu};
}

void BorrowSoundEditor::set(Context const& context) {
	SoundEditor& editor = soundEditor;
	editor.currentSound = context.sound;
	editor.allowsNoteTails = context.allows_note_tails;
	editor.currentModControllable = context.mod_controllable;
	editor.currentSourceIndex = context.source_index;
	editor.currentSource = context.source;
	editor.currentParamManager = context.param_manager;
	editor.currentSidechain = context.sidechain;
	editor.currentArpSettings = context.arp_settings;
	editor.currentMultiRange = context.range;
	editor.currentSampleControls = context.sample_controls;
	editor.currentPriority = context.priority;
	editor.currentMultiRangeIndex = context.range_index;
	editor.navigationDepth = context.navigation_depth;
	editor.selectedNoteRow = context.selected_note_row;
	editor.setupKitGlobalFXMenu = context.kit_global_fx;
}

bool BorrowSoundEditor::contextOf(Clip* clip, Context& context) {
	Output* output = clip->output;
	context.navigation_depth = 1; // As in a submenu
	if (clip->type == ClipType::AUDIO) {
		auto* audio_clip = static_cast<AudioClip*>(clip);
		context.mod_controllable = static_cast<ModControllableAudio*>(output->toModControllable());
		context.param_manager = &clip->paramManager;
		context.sample_controls = &audio_clip->sampleControls;
		context.priority = &audio_clip->voicePriority;
	}
	else if (auto* instrument_clip = static_cast<InstrumentClip*>(clip); output->type == OutputType::SYNTH) {
		context.sound = static_cast<SoundInstrument*>(output);
		context.param_manager = &clip->paramManager;
		context.arp_settings = &instrument_clip->arpSettings;
	}
	else if (output->type == OutputType::KIT && instrument_clip->affectEntire) {
		context.mod_controllable = static_cast<ModControllableAudio*>(output->toModControllable());
		context.param_manager = &clip->paramManager;
		context.arp_settings = &instrument_clip->arpSettings;
		context.kit_global_fx = true;
	}
	else if (output->type == OutputType::KIT) {
		Drum* drum = static_cast<Kit*>(output)->selectedDrum;
		NoteRow* note_row = drum != nullptr ? instrument_clip->getNoteRowForDrum(drum) : nullptr;
		if (note_row == nullptr) {
			return false;
		}
		context.arp_settings = &drum->arpSettings;
		if (drum->type == DrumType::SOUND) {
			context.sound = static_cast<SoundDrum*>(drum);
			context.param_manager = &note_row->paramManager;
		}
	}
	else {
		return false;
	}
	if (context.sound != nullptr) {
		context.mod_controllable = context.sound;
		context.source = &context.sound->sources[context.source_index];
		context.sample_controls = &context.source->sampleControls;
		context.priority = &context.sound->voicePriority;
	}
	if (context.mod_controllable != nullptr) {
		context.sidechain = &context.mod_controllable->sidechain;
	}
	return true;
}

BorrowSoundEditor::BorrowSoundEditor(Clip* clip, int32_t source_index) : clip_(*currentSong, clip), own_(get()) {
	Context context{.source_index = static_cast<int8_t>(source_index)};
	valid_ = contextOf(clip, context);
	if (!valid_) {
		return;
	}
	menu_is_open_ = getCurrentUI() == &soundEditor && own_.mod_controllable == context.mod_controllable
	                && own_.arp_settings == context.arp_settings && own_.param_manager == context.param_manager;
	if (getCurrentUI() == &soundEditor && own_.sound != nullptr && own_.range != nullptr) {
		auto& ranges = own_.source->ranges;
		for (int32_t i = 0; i < ranges.getNumElements(); i++) {
			if (ranges.getElement(i) == own_.range) {
				own_range_ = i;
			}
		}
	}
	set(context);
	soundEditor.borrowed_for_clip_ = true;
	if (context.sound != nullptr) {
		char memory[MODEL_STACK_MAX_SIZE];
		soundEditor.allowsNoteTails =
		    context.sound->allowNoteTails(soundEditor.getCurrentModelStack(memory)->addSoundFlags(), true);
	}
}

BorrowSoundEditor::~BorrowSoundEditor() {
	if (!valid_) {
		return;
	}
	if (own_range_ >= 0) {
		auto& ranges = own_.source->ranges;
		own_.range = own_range_ < ranges.getNumElements() ? ranges.getElement(own_range_) : nullptr;
	}
	set(own_);
	soundEditor.borrowed_for_clip_ = false;
}

namespace {

template <class... Fs>
struct Overloaded : Fs... {
	using Fs::operator()...;
};

/// Whether what the sound editor is pointed at can have the setting, before asking its menu item, which takes that for
/// granted
bool applies(Setting const& setting) {
	switch (setting.of) {
	case Of::SOUND:
		return soundEditor.currentSound != nullptr;
	case Of::SYNTH:
		return soundEditor.currentSound != nullptr && !SoundEditor::editingKit();
	case Of::DRUM:
		return soundEditor.currentSound != nullptr && SoundEditor::editingKit();
	case Of::AUDIO_CLIP:
		return getCurrentClip()->type == ClipType::AUDIO;
	case Of::SOUND_OR_AUDIO_CLIP:
		return soundEditor.currentSound != nullptr || getCurrentClip()->type == ClipType::AUDIO;
	case Of::EFFECTS:
		return soundEditor.currentModControllable != nullptr;
	case Of::ARP:
		return soundEditor.currentArpSettings != nullptr;
	case Of::INSTRUMENT_CLIP:
		return getCurrentClip()->type == ClipType::INSTRUMENT;
	}
	return false;
}

/// The setting with this number which applies to what the sound editor is pointed at. A number can be of more than one
/// menu item, e.g. a synth's and a drum's
Setting const* find(uint8_t number) {
	for (Setting const& setting : settings()) {
		if (setting.number != number || !applies(setting)) {
			continue;
		}
		::MultiRange* range = nullptr;
		// Not one for each of a multisample's zones, unless there's only one
		if (setting.item->checkPermissionToBeginSession(soundEditor.currentModControllable, setting.source, &range)
		    == MenuPermission::YES) {
			soundEditor.currentMultiRange = range;
			soundEditor.selectedNoteRow = false;
			return &setting;
		}
	}
	return nullptr;
}

/// The option some sounds aren't offered, which their menu leaves out. It keeps its number, so the others' don't depend
/// on the sound
int32_t missingOption(Setting const& setting) {
	switch (setting.encoding) {
	case Encoding::WITHOUT_DX7:
		return util::to_underlying(OscType::DX7);
	case Encoding::LPF_MODE:
		return soundEditor.currentModControllable->offersLowpassGate() ? INT32_MAX
		                                                               : util::to_underlying(FilterMode::LPG);
	default:
		return INT32_MAX;
	}
}

std::optional<int32_t> optionFrom(Setting const& setting, int32_t number, int32_t size) {
	int32_t missing = missingOption(setting);
	if (number == missing) {
		return std::nullopt;
	}
	int32_t option = number > missing ? number - 1 : number;
	if (size == 2) {
		option = std::min<int32_t>(option, 1); // So a controller's button can send 127 for on
	}
	return option < size ? std::optional(option) : std::nullopt;
}

int32_t numberFrom(Setting const& setting, int32_t option) {
	return option >= missingOption(setting) ? option + 1 : option;
}

int32_t valueFrom(Setting const& setting, int32_t message, int32_t min, int32_t max) {
	if (setting.encoding == Encoding::CENTS) {
		int32_t fine = std::min<int32_t>(message & 127, 99);
		int32_t whole = message >> 7;
		// A modulator's ratio, in hundredths, isn't centred
		return std::clamp<int32_t>((min > 0 ? whole : whole - 64) * 100 + fine, min, max);
	}
	return min + (message * (max - min) + nrpn::kMax / 2) / nrpn::kMax;
}

int32_t messageFrom(Setting const& setting, int32_t value, int32_t min, int32_t max) {
	if (setting.encoding == Encoding::CENTS) {
		int32_t cents = std::clamp<int32_t>(min > 0 ? value : value + 6400, 0, 12799);
		return ((cents / 100) << 7) | (cents % 100);
	}
	int32_t range = max - min;
	return std::clamp<int32_t>(((value - min) * nrpn::kMax + range / 2) / range, 0, nrpn::kMax);
}

/// Shows the setting and its new value, as a parameter's edit does
void showPopup(MenuItem* item) {
	DEF_STACK_STRING_BUF(popup, 60);
	if (display->haveOLED()) {
		popup.append(item->getTitle());
		popup.append(": ");
	}
	item->getNotificationValue(popup);
	display->displayPopup(popup.c_str());
}

} // namespace

bool available() {
	return !sdRoutineLock && !currentlyAccessingCard && !Output::SongWrite::writing()
	       && (getCurrentUI() == getRootUI() || getCurrentUI() == &soundEditor);
}

void set(Clip* clip, uint8_t number, int32_t message) {
	bool menu_is_open = false;
	{
		BorrowSoundEditor borrow(clip, sourceOf(number));
		Setting const* setting = borrow ? find(number) : nullptr;
		if (setting == nullptr) {
			return;
		}
		menu_is_open = borrow.menuIsOpen();
		auto change = [&](auto* item, auto value) {
			auto shown = item->getValue();
			item->readCurrentValue();
			bool changes = value != item->getValue();
			if (changes) {
				item->setValue(value);
				item->writeCurrentValue();
				if (midiEngine.midiFollowDisplayParam) {
					showPopup(item);
				}
			}
			if (!menu_is_open) {
				item->setValue(shown); // A menu open on something else goes on showing that
			}
			return changes;
		};
		bool changed = std::visit(
		    Overloaded{
		        [&](menu_item::Enumeration* item) {
			        auto option = optionFrom(*setting, message >> 7, static_cast<int32_t>(item->size()));
			        return option && change(item, *option);
		        },
		        [&](menu_item::Toggle* item) { return change(item, (message >> 7) != 0); },
		        [&](menu_item::Number* item) {
			        return change(item, valueFrom(*setting, message, item->getMinValue(), item->getMaxValue()));
		        },
		    },
		    setting->as);
		if (!changed) {
			return;
		}
		clip->instrumentBeenEdited();
	}

	// Some settings decide whether notes have tails
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
	if (menu_is_open) {
		MenuItem* open = soundEditor.getCurrentMenuItem();
		if (open->isRelevant(soundEditor.currentModControllable, soundEditor.currentSourceIndex)) {
			open->readValueAgain();
		}
		else {
			soundEditor.exitCompletely();
		}
	}
}

std::optional<uint16_t> get(Clip* clip, uint8_t number) {
	BorrowSoundEditor borrow(clip, sourceOf(number));
	Setting const* setting = borrow ? find(number) : nullptr;
	if (setting == nullptr) {
		return std::nullopt;
	}
	auto read = [&](auto* item) {
		auto shown = item->getValue();
		item->readCurrentValue();
		auto value = item->getValue();
		if (!borrow.menuIsOpen()) {
			item->setValue(shown); // As in set()
		}
		return value;
	};
	return std::visit(
	    Overloaded{
	        [&](menu_item::Enumeration* item) { return static_cast<uint16_t>(numberFrom(*setting, read(item)) << 7); },
	        [&](menu_item::Toggle* item) { return static_cast<uint16_t>(read(item) ? 1 << 7 : 0); },
	        [&](menu_item::Number* item) {
		        return static_cast<uint16_t>(
		            messageFrom(*setting, read(item), item->getMinValue(), item->getMaxValue()));
	        },
	    },
	    setting->as);
}

void edited(MenuItem const* item) {
	midiFollow.sendNrpnFeedbackForSetting(item);
}

std::optional<uint8_t> numberAt(size_t index) {
	std::span<Setting const> all = settings();
	return index < all.size() ? std::optional(all[index].number) : std::nullopt;
}

std::optional<uint8_t> numberOf(MenuItem const* item) {
	std::span<Setting const> all = settings();
	auto found = std::ranges::find(all, item, &Setting::item);
	return found != all.end() ? std::optional(found->number) : std::nullopt;
}

} // namespace deluge::gui::midi_settings
