/*
 * Copyright (c) 2024 Sean Ditny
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
#include "io/midi/nrpn_input.h"
#include "model/global_effectable/global_effectable.h"
#include "modulation/params/param.h"
#include "storage/storage_manager.h"
#include "util/containers.h"
#include <array>
#include <cstdint>
#include <optional>

class AudioClip;
class InstrumentClip;
class Clip;
class Kit;
class Drum;
class ModelStack;
class ModelStackWithThreeMainThings;
class ModelStackWithAutoParam;
enum class Polarity : uint8_t;
enum class MIDIMatchType;

namespace deluge::gui {
class MenuItem;
enum class HeldNoteLock : uint8_t;
} // namespace deluge::gui

namespace params = deluge::modulation::params;

class MidiFollow final {
public:
	MidiFollow();
	void factoryReset(bool showPopup = true);
	/// @return true if the file was actually written to the card.
	bool writeDefaultsToFile();
	void readDefaultsFromFile();

	ModelStackWithAutoParam* getModelStackWithParam(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                                Clip* clip, int32_t soundParamId, int32_t globalParamId,
	                                                bool displayError = true);
	void noteMessageReceived(MIDICable& cable, bool on, int32_t channel, int32_t note, int32_t velocity,
	                         bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack);
	Output* sendNoteToClip(MIDICable& cable, Clip* clip, MIDIMatchType match, bool on, int32_t channel, int32_t note,
	                       int32_t velocity, bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack,
	                       bool updateClipForLastNoteReceived = true);
	void midiCCReceived(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t ccValue, bool* doingMidiThru,
	                    ModelStack* modelStack);
	void pitchBendReceived(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2, bool* doingMidiThru,
	                       ModelStack* modelStack);
	void aftertouchReceived(MIDICable& cable, int32_t channel, int32_t value, int32_t noteCode, bool* doingMidiThru,
	                        ModelStack* modelStack);

	void clearStoredClips();
	void removeClip(Clip* clip);

	// midi CC mappings
	int32_t getCCFromParam(deluge::modulation::params::Kind paramKind, int32_t paramID);
	bool isGlobalEffectableContext();

	std::array<uint8_t, kMaxMIDIValue + 1> ccToSoundParam;
	std::array<uint8_t, kMaxMIDIValue + 1> ccToGlobalParam;
	std::array<uint8_t, params::UNPATCHED_START + params::UNPATCHED_SOUND_MAX_NUM> soundParamToCC;
	std::array<uint8_t, params::UNPATCHED_GLOBAL_MAX_NUM> globalParamToCC;

	int32_t previousKnobPos[kMaxMIDIValue + 1];
	uint32_t timeLastCCSent[kMaxMIDIValue + 1];
	uint32_t timeAutomationFeedbackLastSent;

	// public so it can be called from View::sendMidiFollowFeedback
	bool isFeedbackEnabled();
	// Whether a CC received is the controller's echo of the value feedback just sent it.
	bool isFeedbackEcho(int32_t ccNumber);
	void sendCCWithoutModelStackForMidiFollowFeedback(bool isAutomation = false);
	/// Resolve the configured MIDI Follow feedback targets and send a learned CC value to each one.
	void sendCCForMidiFollowFeedback(int32_t ccNumber, int32_t knobPos);
	/// What the track on each of the Track1-16 channels is doing, for a controller which shows it. Needs a current song
	using TrackStates = std::array<MIDIFollowTrackState, kNumMIDIFollowChannelTrackTypes>;
	[[nodiscard]] TrackStates getTrackStates() const;

	// NRPNs, which reach every parameter, patch cable and setting (midi_follow_nrpn.cpp, docs/dev/midi_follow_nrpn.md)
	void nrpnReceived(MIDICable& cable, uint8_t channel, deluge::io::midi::nrpn::Message message,
	                  ModelStack* modelStack);
	/// Sends the value of a parameter or cable just edited on the Deluge
	void sendNrpnFeedback(ModelStackWithAutoParam* modelStackWithParam);
	void sendNrpnFeedbackForAutomation();
	/// Likewise for a setting, by the menu item which edited it, if it has a number
	void sendNrpnFeedbackForSetting(deluge::gui::MenuItem const* item);
	/// Likewise for the polarity of a cable of the clip being edited, by its index
	void sendNrpnFeedbackForPolarity(uint8_t cable, Polarity polarity);
	/// Starts sending everything there is in the active context, a few values at a time
	void sendAllNrpnFeedback();
	void sendNextNrpnFeedback();
	/// Makes the edits of settings which had to wait, e.g. for the card
	void makeDeferredNrpnEdits();

	void handleReceivedCC(MIDICable& cable, ModelStackWithTimelineCounter& modelStack, Clip* clip, int32_t ccNumber,
	                      int32_t ccValue);

private:
	// initialize
	void init();
	void initState();
	void clearMappings();
	void initDefaultMappings();

	// note recieved
	Output* noteMessageReceivedForSelectedOrActiveClip(MIDICable& cable, bool on, int32_t channel, int32_t note,
	                                                   int32_t velocity, bool* doingMidiThru,
	                                                   bool shouldRecordNotesNowNow, ModelStack* modelStack);
	void noteMessageReceivedForSpecificTrack(MIDICable& cable, bool on, int32_t channel, int32_t note, int32_t velocity,
	                                         bool* doingMidiThru, bool shouldRecordNotesNowNow, ModelStack* modelStack,
	                                         Output* specific_track, int32_t specific_track_index);
	// cc received
	Output* midiCCReceivedForSelectedOrActiveClip(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t ccValue,
	                                              bool* doingMidiThru, ModelStack* modelStack);
	void midiCCReceivedForSpecificTrack(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t ccValue,
	                                    bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                    int32_t specific_track_index);

	// pitch bend received
	Output* pitchBendReceivedForSelectedOrActiveClip(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
	                                                 bool* doingMidiThru, ModelStack* modelStack);
	void pitchBendReceivedForSpecificTrack(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
	                                       bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                       int32_t specific_track_index);

	// after touch received
	Output* aftertouchReceivedForSelectedOrActiveClip(MIDICable& cable, int32_t channel, int32_t value,
	                                                  int32_t noteCode, bool* doingMidiThru, ModelStack* modelStack);
	void aftertouchReceivedForSpecificTrack(MIDICable& cable, int32_t channel, int32_t value, int32_t noteCode,
	                                        bool* doingMidiThru, ModelStack* modelStack, Output* specific_track,
	                                        int32_t specific_track_index);

	Clip* getSelectedOrActiveClip();
	Clip* getSelectedClip();
	Clip* getActiveClip(ModelStack* modelStack);
	using Tracks = std::array<Output*, kNumMIDIFollowChannelTrackTypes>;
	size_t getTracks(Tracks& tracks) const;
	bool anyTrackChannelMatches(MIDICable& cable, int32_t channel);

	// get model stack with auto param for midi follow cc-param control
	ModelStackWithAutoParam* getModelStackWithParamForSong(ModelStackWithThreeMainThings* modelStackWithThreeMainThings,
	                                                       int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam* getModelStackWithParamForClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter,
	                                                       Clip* clip, int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam*
	getModelStackWithParamForSynthClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Clip* clip,
	                                   int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam*
	getModelStackWithParamForKitClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Clip* clip,
	                                 int32_t soundParamId, int32_t globalParamId);
	ModelStackWithAutoParam*
	getModelStackWithParamForAudioClip(ModelStackWithTimelineCounter* modelStackWithTimelineCounter, Clip* clip,
	                                   int32_t soundParamId, int32_t globalParamId);
	void displayParamControlError(int32_t soundParamId, int32_t globalParamId);

	/// How a parameter's edit from MIDI is to be made: on the notes held, on the step held, or on the whole parameter
	struct ReceivedEdit {
		bool step{false};
		int32_t mod_pos{0};
		int32_t mod_length{0};
		uint32_t mod_row_length{0};
		deluge::gui::HeldNoteLock held;
		int32_t current_value{0};
	};
	/// Starts an edit from MIDI, moving clip and modelStack on to the take arrangement recording makes of the clip
	static ReceivedEdit beginReceivedEdit(ModelStackWithTimelineCounter& modelStack, Clip*& clip);
	/// Reads the value the edit starts from. False if there's nothing for it to edit
	static bool readForReceivedEdit(ReceivedEdit& edit, ModelStackWithAutoParam* modelStackWithParam);
	static void makeReceivedEdit(ReceivedEdit const& edit, ModelStackWithAutoParam* modelStackWithParam, Clip* clip,
	                             int32_t newValue, int32_t newKnobPos);

	void handleReceivedNrpn(ModelStackWithTimelineCounter& modelStack, Clip* clip, uint8_t channel,
	                        deluge::io::midi::nrpn::Message message);
	/// The parameter or route a number means for what the clip plays. Null if it has no such thing
	ModelStackWithAutoParam* getModelStackWithNrpn(ModelStackWithTimelineCounter& modelStack, Clip* clip,
	                                               uint8_t channel, deluge::io::midi::nrpn::Number number);
	bool isNrpnEcho(deluge::io::midi::nrpn::Number number);
	void sendNrpn(deluge::io::midi::nrpn::Message message);
	/// What feedback sends of the clip in the active context, by index: every parameter, then its cables and their
	/// polarities, then its settings. False for one it lacks. automated: only one which is automated
	bool getNrpnFeedback(size_t index, bool automated, deluge::io::midi::nrpn::Message& message);
	bool deferNrpn(uint8_t channel, Clip* clip, deluge::io::midi::nrpn::Message message);

	// Feedback is only sent once an NRPN has come, as other controllers have no use for it
	bool nrpn_received_{false};

	// A cable's number changes as cables come and go, so a movement of a depth stays on the route it started on
	struct DepthInUse {
		deluge::io::midi::nrpn::Number number{127, 127};
		uint8_t channel{0};
		Clip const* clip{nullptr};
		void const* sound{nullptr};
		int32_t route{0};
		uint32_t time{0};
	};
	DepthInUse depth_in_use_;

	// A cable at zero is deleted, so its polarity is kept here for when the movement goes on past zero
	struct ZeroedCable {
		void const* sound{nullptr};
		int32_t route{0};
		Polarity polarity{};
	};
	std::array<ZeroedCable, 16> zeroed_cables_{};
	size_t next_zeroed_cable_{0};

	struct SentNrpn {
		deluge::io::midi::nrpn::Number number{127, 127};
		uint32_t time{0};
	};
	std::array<SentNrpn, 16> sent_nrpns_{};
	size_t next_sent_nrpn_{0};

	static constexpr size_t kNoFeedbackLeft = SIZE_MAX;
	size_t next_nrpn_feedback_{kNoFeedbackLeft};
	size_t next_automation_feedback_{0};
	std::array<deluge::io::midi::nrpn::Message, 128> last_automation_feedback_{};

	// Edits of settings which had to wait. The clip is only compared with, as it may have gone by then
	struct DeferredNrpn {
		Clip* clip;
		uint8_t channel;
		deluge::io::midi::nrpn::Message message;
	};
	std::array<DeferredNrpn, 16> deferred_nrpns_{};
	size_t num_deferred_nrpns_{0};

	MIDIMatchType checkMidiFollowMatch(MIDICable& cable, uint8_t channel);
	MIDIMatchType checkMidiFollowMatchForSpecificTrack(MIDICable& cable, uint8_t channel, int32_t specific_track_index);

	static constexpr size_t kMaxMIDIFollowFeedbackTargets = 2;
	using FeedbackChannelTypes = std::array<MIDIFollowChannelType, kMaxMIDIFollowFeedbackTargets>;
	size_t getChannelTypesForFeedback(FeedbackChannelTypes& feedbackChannelTypes);
	MIDIFollowChannelType getChannelTypeForTrackFeedback();
	bool addChannelTypeForFeedback(FeedbackChannelTypes& feedbackChannelTypes, size_t& numChannelTypes,
	                               MIDIFollowChannelType feedbackChannelType);
	/// Send a learned CC value to each already-resolved feedback target.
	void sendCCForMidiFollowFeedback(FeedbackChannelTypes const& feedbackChannelTypes, size_t numChannelTypes,
	                                 int32_t ccNumber, int32_t knobPos);
	/// Send a learned CC value to one feedback target channel.
	void sendCCForMidiFollowFeedback(MIDIFollowChannelType feedbackChannelType, int32_t ccNumber, int32_t knobPos);

	// Saving

	// CC Mappings
	void writeDefaultMappingsToFile(Serializer& writer);

	// Settings
	void writeDefaultSettingsToFile(Serializer& writer);
	void writeChannelSettingsToFile(Serializer& writer);
	void writeSpecificChannelSettingsToFile(Serializer& writer, MIDIFollowChannelType type);
	void writeKitRootNoteSettingToFile(Serializer& writer);
	void writeFeedbackSettingsToFile(Serializer& writer);
	void writeDisplayParamSettingToFile(Serializer& writer);

	// Loading
	bool successfullyReadDefaultsFromFile;

	void completeLegacyFlashMigration(bool defaultsWereWritten);

	// CC Mappings
	void readDefaultMappingsFromFile(Deserializer& reader);

	// Settings
	void readDefaultSettingsFromFile(Deserializer& reader);
	void readChannelSettingsFromFile(Deserializer& reader);
	void readSpecificChannelSettingsFromFile(Deserializer& reader, MIDIFollowChannelType type);
	void readKitRootNoteSettingFromFile(Deserializer& reader);
	void readFeedbackSettingsFromFile(Deserializer& reader);
	void readDisplayParamSettingFromFile(Deserializer& reader);

	// string tags / values
	char const* getNameFromChannelType(MIDIFollowChannelType type);
	MIDIFollowChannelType getChannelTypeFromName(char const* name);

	char const* getNameFromFeedbackChannelType(MIDIFollowFeedbackChannelType type);
	MIDIFollowFeedbackChannelType getFeedbackChannelTypeFromName(char const* name);

	char const* getNameFromFeedbackAutomationMode(MIDIFollowFeedbackAutomationMode mode);
	MIDIFollowFeedbackAutomationMode getFeedbackAutomationModeFromName(char const* name);

	char const* getNameFromBool(bool value);
	bool getBoolFromName(char const* name);
};

extern MidiFollow midiFollow;
