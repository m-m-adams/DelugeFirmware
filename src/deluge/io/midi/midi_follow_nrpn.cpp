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

#include "OSLikeStuff/scheduler_api.h"
#include "gui/ui/midi_settings.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/nrpn_map.h"
#include "model/clip/clip.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include <algorithm>

// MIDI Follow over NRPN: docs/dev/midi_follow_nrpn.md
namespace nrpn = deluge::io::midi::nrpn;
namespace midi_settings = deluge::gui::midi_settings;

namespace {

constexpr uint8_t kNoCable = 255;

// A DIN port sends about 90 bytes in this time, and an NRPN is 12
constexpr int32_t kFeedbackInterval = 30; // ms
constexpr int32_t kFeedbackPerInterval = 6;

nrpn::Range rangeOf(ModelStackWithAutoParam* modelStack) {
	ParamCollection* collection = modelStack->paramCollection;
	if (collection->getParamKind() == params::Kind::PATCH_CABLE) {
		return nrpn::Range::CABLE;
	}
	return collection->knobPosToParamValue(-kKnobPosOffset, modelStack) == 0 ? nrpn::Range::UPPER_HALF
	                                                                         : nrpn::Range::BIPOLAR;
}

PatchCableSet* cablesOf(ModelStackWithAutoParam* modelStack) {
	return static_cast<PatchCableSet*>(modelStack->paramCollection);
}

uint8_t indexOfRoute(PatchCableSet* cables, int32_t route) {
	PatchSource source;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(route, &destination, &source);
	return cables->getPatchCableIndex(source, destination);
}

/// The route from source to an item of the cable pages, if the sound can have it
std::optional<int32_t> routeTo(Sound* sound, ParamManager* paramManager, PatchSource source, uint8_t item) {
	nrpn::Param const* param = nrpn::findParam(item);
	if (param == nullptr || param->sound >= params::UNPATCHED_START) {
		return std::nullopt;
	}
	auto to = [&](uint8_t p) -> std::optional<int32_t> {
		if (sound->maySourcePatchToParam(source, p, paramManager) == PatchCableAcceptance::DISALLOWED) {
			return std::nullopt;
		}
		ParamDescriptor destination;
		destination.setToHaveParamOnly(p);
		return PatchCableSet::getParamId(destination, source);
	};
	if (item == nrpn::kVolume) {
		// Cables to volume go to a different one of its parameters by their source
		std::optional<int32_t> route = to(params::GLOBAL_VOLUME_POST_REVERB_SEND);
		return route ? route : to(params::LOCAL_VOLUME);
	}
	return to(param->sound);
}

/// The route from source to the depth of the cable numbered by index
std::optional<int32_t> routeToDepth(PatchCableSet* cables, PatchSource source, uint8_t index) {
	if (index >= cables->numPatchCables) {
		return std::nullopt;
	}
	PatchCable const& cable = cables->patchCables[index];
	if (!cable.destinationParamDescriptor.isJustAParam()) {
		return std::nullopt; // Itself to a cable's depth
	}
	int32_t p = cable.destinationParamDescriptor.getJustTheParam();
	if (source >= kFirstLocalSource && p >= params::FIRST_GLOBAL) {
		return std::nullopt; // As PatchCableStrength::checkPermissionToBeginSession()
	}
	ParamDescriptor destination;
	destination.setToHaveParamAndSource(p, cable.from);
	return PatchCableSet::getParamId(destination, source);
}

std::optional<nrpn::Number> numberOfRoute(PatchCableSet* cables, int32_t route) {
	PatchSource source;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(route, &destination, &source);
	int32_t p = destination.getJustTheParam();
	if (!destination.isJustAParam()) {
		ParamDescriptor param;
		param.setToHaveParamOnly(p);
		uint8_t index = cables->getPatchCableIndex(destination.getTopLevelSource(), param);
		if (index == kNoCable) {
			return std::nullopt;
		}
		return nrpn::Number{static_cast<uint8_t>(nrpn::kFirstDepthPage + nrpn::sourceIndex(source)), index};
	}
	bool volume = p == params::LOCAL_VOLUME || p == params::GLOBAL_VOLUME_POST_REVERB_SEND;
	std::optional<uint8_t> item = volume ? nrpn::kVolume : nrpn::itemOf(p, false);
	if (!item) {
		return std::nullopt;
	}
	return nrpn::Number{static_cast<uint8_t>(nrpn::kFirstCablePage + nrpn::sourceIndex(source)), *item};
}

std::optional<nrpn::Number> numberOf(ModelStackWithAutoParam* modelStack) {
	std::optional<uint8_t> item;
	switch (modelStack->paramCollection->getParamKind()) {
	case params::Kind::PATCH_CABLE:
		return numberOfRoute(cablesOf(modelStack), modelStack->paramId);
	case params::Kind::PATCHED:
		item = nrpn::itemOf(modelStack->paramId, false);
		break;
	case params::Kind::UNPATCHED_SOUND:
		item = nrpn::itemOf(params::UNPATCHED_START + modelStack->paramId, false);
		break;
	case params::Kind::UNPATCHED_GLOBAL:
		item = nrpn::itemOf(modelStack->paramId, true);
		break;
	default:
		break;
	}
	if (!item) {
		return std::nullopt;
	}
	return nrpn::Number{nrpn::kParamPage, *item};
}

/// The value a control shows: of the notes or step held, or of the whole parameter
uint16_t valueToSend(ModelStackWithAutoParam* modelStack) {
	bool step =
	    view.modLength != 0 && modelStack->timelineCounterIsSet()
	    && modelStack->getTimelineCounter() == view.activeModControllableModelStack.getTimelineCounterAllowNull();
	int32_t value = 0;
	if (!step || instrumentClipView.noteLocks.getHeldValue(modelStack, &value) == deluge::gui::HeldNoteLock::NONE) {
		value = modelStack->paramCollection->getValueToShow(modelStack, step ? static_cast<int32_t>(view.modPos) : -1);
	}
	return nrpn::fromParamValue(value, rangeOf(modelStack));
}

void setPolarity(Sound* sound, PatchCable& cable, Polarity polarity) {
	if (PatchCable::hasPolarity(cable.from) && cable.polarity != polarity) {
		cable.polarity = polarity;
		// A unipolar cable can make a level or feedback at 0 audible, which decides which cables are usable
		sound->setupPatchingForAllParamManagers(currentSong);
	}
}

} // namespace

/// Takes a message to the clips a CC on its channel goes to (see midiCCReceived())
void MidiFollow::nrpnReceived(MIDICable& cable, uint8_t channel, nrpn::Message message, ModelStack* modelStack) {
	auto receive = [&](MIDIMatchType match, Clip* clip) {
		if ((match != MIDIMatchType::MPE_MASTER && match != MIDIMatchType::CHANNEL) || clip == nullptr) {
			return;
		}
		nrpn_received_ = true;
		OutputType type = clip->output->type;
		if (type != OutputType::MIDI_OUT && type != OutputType::CV) {
			handleReceivedNrpn(*modelStack->addTimelineCounter(clip), clip, channel, message);
		}
	};

	Output* selected_track = nullptr;
	if (MIDIMatchType match = checkMidiFollowMatch(cable, channel); match != MIDIMatchType::NO_MATCH) {
		Clip* clip = getSelectedOrActiveClip();
		if (clip != nullptr) {
			selected_track = clip->output;
		}
		receive(match, clip);
	}
	if (!anyTrackChannelMatches(cable, channel)) {
		return;
	}
	Tracks tracks;
	size_t num_tracks = getTracks(tracks);
	for (size_t i = 0; i < num_tracks; i++) {
		if (tracks[i] != selected_track) {
			receive(checkMidiFollowMatchForSpecificTrack(cable, channel, static_cast<int32_t>(i)),
			        tracks[i]->getActiveClip());
		}
	}
}

ModelStackWithAutoParam* MidiFollow::getModelStackWithNrpn(ModelStackWithTimelineCounter& modelStack, Clip* clip,
                                                           uint8_t channel, nrpn::Number number) {
	if (number.page == nrpn::kParamPage) {
		nrpn::Param const* param = nrpn::findParam(number.item);
		return param != nullptr ? getModelStackWithParam(&modelStack, clip, param->sound, param->global, false)
		                        : nullptr;
	}

	// Any of a sound's parameters leads to its cables. A kit with AFFECT ENTIRE, and an audio clip, have none
	ModelStackWithAutoParam* with_param =
	    getModelStackWithParam(&modelStack, clip, params::LOCAL_LPF_FREQ, nrpn::kNoParam, false);
	if (with_param == nullptr || with_param->paramManager == nullptr || number.page >= nrpn::kPolarityPage) {
		return nullptr;
	}
	auto* sound = static_cast<Sound*>(with_param->modControllable);
	PatchCableSet* cables = with_param->paramManager->getPatchCableSet();

	std::optional<int32_t> route;
	if (number.page < nrpn::kFirstDepthPage) {
		route =
		    routeTo(sound, with_param->paramManager, nrpn::kSources[number.page - nrpn::kFirstCablePage], number.item);
	}
	else {
		DepthInUse& in_use = depth_in_use_;
		if (in_use.number == number && in_use.channel == channel && in_use.clip == clip && in_use.sound == sound
		    && AudioEngine::audioSampleTimer - in_use.time < kSampleRate) {
			route = in_use.route;
		}
		else {
			route = routeToDepth(cables, nrpn::kSources[number.page - nrpn::kFirstDepthPage], number.item);
		}
		if (route) {
			in_use = {number, channel, clip, sound, *route, AudioEngine::audioSampleTimer};
		}
	}
	if (!route) {
		return nullptr;
	}
	bool affect_entire = clip->output->type == OutputType::SYNTH;
	return clip->output->getModelStackWithParam(&modelStack, clip, *route, params::Kind::PATCH_CABLE, affect_entire,
	                                            false);
}

void MidiFollow::handleReceivedNrpn(ModelStackWithTimelineCounter& modelStack, Clip* clip, uint8_t channel,
                                    nrpn::Message message) {
	if (isNrpnEcho(message.number)) {
		return;
	}
	if (message.number.page == nrpn::kSettingPage) {
		if (!deferNrpn(channel, clip, message)) {
			midi_settings::set(clip, message.number.item, message.value);
		}
		return;
	}
	if (message.number.page > nrpn::kSettingPage) {
		return;
	}
	// While a song is written, the edit waits for it
	if (Output::SongWrite::waitForParameterInput(modelStack.getTimelineCounterAllowNull())) {
		return;
	}

	if (message.number.page == nrpn::kPolarityPage) {
		ModelStackWithAutoParam* with_param =
		    getModelStackWithParam(&modelStack, clip, params::LOCAL_LPF_FREQ, nrpn::kNoParam, false);
		if (with_param == nullptr || with_param->paramManager == nullptr) {
			return;
		}
		PatchCableSet* cables = with_param->paramManager->getPatchCableSet();
		if (message.number.item < cables->numPatchCables) {
			setPolarity(static_cast<Sound*>(with_param->modControllable), cables->patchCables[message.number.item],
			            (message.value >> 7) != 0 ? Polarity::UNIPOLAR : Polarity::BIPOLAR);
			clip->instrumentBeenEdited();
		}
		return;
	}

	ReceivedEdit edit = beginReceivedEdit(modelStack, clip);
	ModelStackWithAutoParam* with_param = getModelStackWithNrpn(modelStack, clip, channel, message.number);
	if (with_param == nullptr) {
		return;
	}
	bool is_cable = with_param->paramCollection->getParamKind() == params::Kind::PATCH_CABLE;
	if ((with_param->autoParam == nullptr && !is_cable) || !readForReceivedEdit(edit, with_param)) {
		return;
	}
	nrpn::Range range = rangeOf(with_param);
	if (nrpn::fromParamValue(edit.current_value, range) == message.value) {
		return;
	}
	int32_t value = nrpn::toParamValue(message.value, range);
	int32_t knob_pos = with_param->paramCollection->paramValueToKnobPos(value, with_param);
	if (!is_cable) {
		makeReceivedEdit(edit, with_param, clip, value, knob_pos);
		return;
	}

	// The edit can delete the cable or create it, moving the others, so it's looked up again after
	auto* sound = static_cast<Sound*>(with_param->modControllable);
	PatchCableSet* cables = cablesOf(with_param);
	int32_t route = with_param->paramId;
	uint8_t before = indexOfRoute(cables, route);
	if (before != kNoCable) {
		Polarity polarity = cables->patchCables[before].polarity;
		makeReceivedEdit(edit, with_param, clip, value, knob_pos);
		if (indexOfRoute(cables, route) == kNoCable) {
			zeroed_cables_[next_zeroed_cable_] = {sound, route, polarity};
			next_zeroed_cable_ = (next_zeroed_cable_ + 1) % zeroed_cables_.size();
		}
		return;
	}

	std::optional<Polarity> polarity;
	std::optional<Output::CreatedRoutePolarity> created;
	for (ZeroedCable& zeroed : zeroed_cables_) {
		if (zeroed.sound == sound && zeroed.route == route) {
			polarity = zeroed.polarity;
			created.emplace(*polarity); // For the other clips of a linked track
			zeroed = {};
			break;
		}
	}
	makeReceivedEdit(edit, with_param, clip, value, knob_pos);
	if (uint8_t after = indexOfRoute(cables, route); polarity && after != kNoCable) {
		setPolarity(sound, cables->patchCables[after], *polarity);
	}
}

// Settings =============================================================================

/// Keeps an edit of a setting for later if it can't be made now. A newer one of the same setting replaces it
bool MidiFollow::deferNrpn(uint8_t channel, Clip* clip, nrpn::Message message) {
	if (num_deferred_nrpns_ == 0 && midi_settings::available()) {
		return false;
	}
	auto end = deferred_nrpns_.begin() + static_cast<ptrdiff_t>(num_deferred_nrpns_);
	auto same = std::find_if(deferred_nrpns_.begin(), end, [&](DeferredNrpn const& deferred) {
		return deferred.clip == clip && deferred.channel == channel && deferred.message.number == message.number;
	});
	if (same != end) {
		same->message.value = message.value;
		return true;
	}
	if (num_deferred_nrpns_ == deferred_nrpns_.size()) {
		return true; // shortcut: any more settings than this at once, while the card is busy, are lost
	}
	if (num_deferred_nrpns_ == 0) {
		addConditionalTask([] { midiFollow.makeDeferredNrpnEdits(); }, 50, midi_settings::available,
		                   "midi follow settings", RESOURCE_SD | RESOURCE_SD_ROUTINE);
	}
	deferred_nrpns_[num_deferred_nrpns_++] = {clip, channel, message};
	return true;
}

void MidiFollow::makeDeferredNrpnEdits() {
	size_t count = std::exchange(num_deferred_nrpns_, 0);
	for (size_t i = 0; i < count; i++) {
		if (deferred_nrpns_[i].clip != nullptr) {
			midi_settings::set(deferred_nrpns_[i].clip, deferred_nrpns_[i].message.number.item,
			                   deferred_nrpns_[i].message.value);
		}
	}
}

// Feedback =============================================================================

bool MidiFollow::isNrpnEcho(nrpn::Number number) {
	bool echo = midiEngine.midiFollowFeedbackFilter && isFeedbackEnabled()
	            && std::ranges::any_of(sent_nrpns_, [&](SentNrpn const& sent) {
		               return sent.number == number && AudioEngine::audioSampleTimer - sent.time < kSampleRate;
	               });
	return Output::SongWrite::feedbackEchoAsReceived(echo);
}

void MidiFollow::sendNrpn(nrpn::Message message) {
	FeedbackChannelTypes types;
	size_t num_types = getChannelTypesForFeedback(types);
	for (size_t i = 0; i < num_types; i++) {
		LearnedMIDI& input = midiEngine.midiFollowChannelType[util::to_underlying(types[i])];
		int32_t channel = input.isForMPEZone() ? input.getMasterChannel() : input.channelOrZone;
		auto send = [&](uint8_t cc, uint8_t value) {
			midiEngine.sendCC(this, channel, cc, value, input.channelOrZone);
		};
		send(99, message.number.page);
		send(98, message.number.item);
		send(6, message.value >> 7);
		send(38, message.value & 127);
	}

	auto same = std::ranges::find(sent_nrpns_, message.number, &SentNrpn::number);
	if (same == sent_nrpns_.end()) {
		same = sent_nrpns_.begin() + static_cast<ptrdiff_t>(next_sent_nrpn_);
		next_sent_nrpn_ = (next_sent_nrpn_ + 1) % sent_nrpns_.size();
	}
	*same = {message.number, AudioEngine::audioSampleTimer};
}

void MidiFollow::sendNrpnFeedback(ModelStackWithAutoParam* modelStackWithParam) {
	if (!nrpn_received_) {
		return;
	}
	if (std::optional<nrpn::Number> number = numberOf(modelStackWithParam)) {
		sendNrpn({*number, valueToSend(modelStackWithParam)});
	}
}

void MidiFollow::sendNrpnFeedbackForSetting(deluge::gui::MenuItem const* item) {
	Clip* clip = getCurrentClip();
	std::optional<uint8_t> number = nrpn_received_ ? midi_settings::numberOf(item) : std::nullopt;
	if (!number || clip == nullptr || !isFeedbackEnabled()) {
		return;
	}
	if (std::optional<uint16_t> value = midi_settings::get(clip, *number)) {
		sendNrpn({{nrpn::kSettingPage, *number}, *value});
	}
}

void MidiFollow::sendNrpnFeedbackForPolarity(uint8_t cable, Polarity polarity) {
	if (nrpn_received_ && isFeedbackEnabled()) {
		sendNrpn({{nrpn::kPolarityPage, cable}, static_cast<uint16_t>(polarity == Polarity::UNIPOLAR ? 1 << 7 : 0)});
	}
}

bool MidiFollow::getNrpnFeedback(size_t index, bool automated, nrpn::Message& message) {
	Clip* clip = getSelectedOrActiveClip();
	if (clip == nullptr) {
		return false;
	}
	char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* model_stack = setupModelStackWithSong(memory, currentSong)->addTimelineCounter(clip);

	ModelStackWithAutoParam* with_param = nullptr;
	if (index < nrpn::kParams.size()) {
		nrpn::Param const& param = nrpn::kParams[index];
		message.number = {nrpn::kParamPage, param.item};
		with_param = getModelStackWithParam(model_stack, clip, param.sound, param.global, false);
	}
	else if (index -= nrpn::kParams.size(); index < 2 * kMaxNumPatchCables) {
		with_param = getModelStackWithParam(model_stack, clip, params::LOCAL_LPF_FREQ, nrpn::kNoParam, false);
		if (with_param == nullptr || with_param->paramManager == nullptr) {
			return false;
		}
		PatchCableSet* cables = with_param->paramManager->getPatchCableSet();
		size_t c = index % kMaxNumPatchCables;
		if (c >= cables->numPatchCables) {
			return false;
		}
		PatchCable& cable = cables->patchCables[c];
		if (index >= kMaxNumPatchCables) {
			message = {{nrpn::kPolarityPage, static_cast<uint8_t>(c)},
			           static_cast<uint16_t>(cable.polarity == Polarity::UNIPOLAR ? 1 << 7 : 0)};
			return PatchCable::hasPolarity(cable.from);
		}
		int32_t route = PatchCableSet::getParamId(cable.destinationParamDescriptor, cable.from);
		std::optional<nrpn::Number> number = numberOfRoute(cables, route);
		if (!number) {
			return false;
		}
		message.number = *number;
		with_param = clip->output->getModelStackWithParam(model_stack, clip, route, params::Kind::PATCH_CABLE,
		                                                  clip->output->type == OutputType::SYNTH, false);
	}
	else {
		std::optional<uint8_t> number = midi_settings::numberAt(index - 2 * kMaxNumPatchCables);
		std::optional<uint16_t> value = number ? midi_settings::get(clip, *number) : std::nullopt;
		message = {{nrpn::kSettingPage, number.value_or(0)}, value.value_or(0)};
		return value.has_value();
	}
	if (with_param == nullptr || with_param->autoParam == nullptr
	    || (automated && !with_param->autoParam->isAutomated())) {
		return false;
	}
	message.value = valueToSend(with_param);
	return true;
}

void MidiFollow::sendAllNrpnFeedback() {
	if (nrpn_received_) {
		next_nrpn_feedback_ = 0;
		uiTimerManager.setTimer(TimerName::MIDI_FOLLOW_NRPN, kFeedbackInterval);
	}
}

void MidiFollow::sendNextNrpnFeedback() {
	if (next_nrpn_feedback_ == kNoFeedbackLeft) {
		return;
	}
	if (midi_settings::available()) {
		size_t first_setting = nrpn::kParams.size() + (2 * kMaxNumPatchCables);
		for (int32_t sent = 0; sent < kFeedbackPerInterval; next_nrpn_feedback_++) {
			if (next_nrpn_feedback_ >= first_setting && !midi_settings::numberAt(next_nrpn_feedback_ - first_setting)) {
				next_nrpn_feedback_ = kNoFeedbackLeft;
				return;
			}
			nrpn::Message message;
			if (getNrpnFeedback(next_nrpn_feedback_, false, message)) {
				sendNrpn(message);
				sent++;
			}
		}
	}
	uiTimerManager.setTimer(TimerName::MIDI_FOLLOW_NRPN, kFeedbackInterval);
}

/// Sends what automation has changed since it was last sent, as much at a time as a DIN port can take, in turn
void MidiFollow::sendNrpnFeedbackForAutomation() {
	constexpr size_t count = nrpn::kParams.size() + kMaxNumPatchCables;
	static_assert(count <= std::tuple_size_v<decltype(last_automation_feedback_)>);
	if (!nrpn_received_ || view.modLength != 0) { // As CCs: not while a step is held
		return;
	}
	for (size_t i = 0, sent = 0; i < count && sent < kFeedbackPerInterval; i++) {
		size_t index = next_automation_feedback_;
		next_automation_feedback_ = (next_automation_feedback_ + 1) % count;
		nrpn::Message message;
		if (getNrpnFeedback(index, true, message) && message != last_automation_feedback_[index]) {
			last_automation_feedback_[index] = message;
			sendNrpn(message);
			sent++;
		}
	}
}
