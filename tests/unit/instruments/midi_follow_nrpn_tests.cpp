// MIDI Follow over NRPN (docs/dev/midi_follow_nrpn.md): each message goes in as its CCs, through the firmware's own
// dispatch, to the parameter, patch cable or menu item it's for.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/selection.h"
#include "gui/ui/menus.h"
#include "gui/ui/midi_settings.h"
#include "gui/ui/midi_settings_table.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "instruments.h"
#include "io/midi/nrpn_map.h"
#include "model/sample/sample.h"
#include "processing/engines/audio_engine.h"
#include "storage/multi_range/multisample_range.h"
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace nrpn = deluge::io::midi::nrpn;
namespace midi_settings = deluge::gui::midi_settings;
using deluge::gui::menu_item::Selection;

namespace {
constexpr uint8_t kChannel = 5;
constexpr uint8_t kCutoff = 23;

constexpr uint8_t cablePage(PatchSource source) {
	return nrpn::kFirstCablePage + nrpn::sourceIndex(source);
}
constexpr uint8_t depthPage(PatchSource source) {
	return nrpn::kFirstDepthPage + nrpn::sourceIndex(source);
}

// The instruments, with MIDI Follow's channel A set and the synth's clip open.
class Followed : public Instruments {
public:
	Followed() {
		follow(kFollowA, kChannel);
		song->setCurrentClip(synth_clip);
		setRootUILowLevel(&instrumentClipView);
	}
	~Followed() {
		song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	Followed(const Followed&) = delete;
	Followed& operator=(const Followed&) = delete;
	Followed(Followed&&) = delete;
	Followed& operator=(Followed&&) = delete;

	void send(uint8_t page, uint8_t item, int32_t value, uint8_t channel = kChannel) {
		cc(99, page, channel);
		cc(98, item, channel);
		cc(6, static_cast<uint8_t>(value >> 7), channel);
		cc(38, static_cast<uint8_t>(value & 127), channel);
	}
	// A setting's option, as a controller with only the coarse half sends it.
	void choose(uint8_t number, uint8_t option, uint8_t channel = kChannel) {
		cc(99, nrpn::kSettingPage, channel);
		cc(98, number, channel);
		cc(6, option, channel);
	}
	[[nodiscard]] PatchCableSet& cables() const { return *synth_clip->paramManager.getPatchCableSet(); }
	PatchCable* cable(PatchSource source, int32_t param) const {
		ParamDescriptor to;
		to.setToHaveParamOnly(param);
		return cable(source, to);
	}
	PatchCable* cable(PatchSource source, ParamDescriptor to) const {
		uint8_t c = cables().getPatchCableIndex(source, to);
		return c != 255 ? &cables().patchCables[c] : nullptr;
	}
};

std::vector<std::string> optionsOf(midi_settings::Setting const& setting) {
	auto* const* enumeration = std::get_if<deluge::gui::menu_item::Enumeration*>(&setting.as);
	auto* selection = enumeration != nullptr ? dynamic_cast<Selection*>(*enumeration) : nullptr;
	std::vector<std::string> options;
	if (selection != nullptr) {
		for (std::string_view option : selection->getOptions()) {
			options.emplace_back(option);
		}
	}
	return options;
}
} // namespace

TEST_GROUP(MidiFollowNrpnTests){};

TEST(MidiFollowNrpnTests, AMessageNeedsItsNumberAndActsOnBothHalves) {
	nrpn::Input input;
	CHECK(!input.receive(6, 10)); // Nothing selected
	input.receive(99, 1);
	input.receive(98, 2);
	// The first coarse half acts alone, as nothing says there'll be a fine one
	CHECK(input.receive(6, 64) == (nrpn::Message{{1, 2}, 64 << 7}));
	CHECK(input.receive(38, 3) == (nrpn::Message{{1, 2}, (64 << 7) | 3}));
	// Now there has been one, so it waits for the next
	CHECK(!input.receive(6, 65));
	CHECK(input.receive(38, 4) == (nrpn::Message{{1, 2}, (65 << 7) | 4}));
	// Without one twice, it's back to acting alone, and 127 is the top
	CHECK(!input.receive(6, 66));
	CHECK(input.receive(6, 127) == (nrpn::Message{{1, 2}, nrpn::kMax}));
	// An RPN takes the data after it, and the null number none
	input.receive(101, 0);
	input.receive(100, 0);
	CHECK(!input.receive(6, 12));
	input.receive(99, 127);
	input.receive(98, 127);
	CHECK(!input.receive(6, 12));
}

TEST(MidiFollowNrpnTests, EveryValueComesBackAsItWasSent) {
	for (nrpn::Range range : {nrpn::Range::BIPOLAR, nrpn::Range::UPPER_HALF, nrpn::Range::CABLE}) {
		for (int32_t value = 0; value <= nrpn::kMax; value++) {
			LONGS_EQUAL(value, nrpn::fromParamValue(nrpn::toParamValue(value, range), range));
		}
	}
	LONGS_EQUAL(0, nrpn::toParamValue(nrpn::kCentre, nrpn::Range::BIPOLAR));
	LONGS_EQUAL(0, nrpn::toParamValue(nrpn::kCentre, nrpn::Range::CABLE));
	LONGS_EQUAL(PatchCable::kMaxStrength, nrpn::toParamValue(nrpn::kMax, nrpn::Range::CABLE));
}

// A new parameter fails this until it's given a number.
TEST(MidiFollowNrpnTests, EveryParameterHasOneNumber) {
	std::map<int32_t, int32_t> sound;
	std::map<int32_t, int32_t> global;
	std::set<int32_t> items;
	for (nrpn::Param const& param : nrpn::kParams) {
		sound[param.sound]++;
		global[param.global]++;
		CHECK(items.insert(param.item).second);
		CHECK((param.item < 64) == (param.sound < params::UNPATCHED_START));
	}
	for (int32_t p = 0; p < params::kNumParams; p++) {
		// Volume's others, which only cables reach
		int32_t expected = p == params::LOCAL_VOLUME || p == params::GLOBAL_VOLUME_POST_REVERB_SEND ? 0 : 1;
		LONGS_EQUAL(expected, sound[p]);
	}
	for (int32_t p = 0; p < params::UNPATCHED_SOUND_MAX_NUM; p++) {
		LONGS_EQUAL(1, sound[params::UNPATCHED_START + p]);
	}
	for (int32_t p = 0; p < params::UNPATCHED_GLOBAL_MAX_NUM; p++) {
		LONGS_EQUAL(p == params::UNPATCHED_TEMPO ? 0 : 1, global[p]); // The tempo is the song's
	}
}

// The document's tables are what controllers are set up from, so every number there must stay what it says. Run with
// DELUGE_NRPN_TABLE_DUMP set to a file to write the rows for new ones.
TEST(MidiFollowNrpnTests, TheDocumentsNumbersAreTheFirmwares) {
	Followed world;
	std::ifstream file(DEV_DOCS_DIR "/midi_follow_nrpn.md");
	std::map<std::string, std::string> documented; // By number, within its section
	std::string line;
	std::string section;
	while (std::getline(file, line)) {
		if (line.starts_with("## ")) {
			section = line.substr(3);
		}
		else if (line.starts_with("| ") && line.size() > 2 && std::isdigit(line[2]) != 0) {
			size_t end = line.find(" |", 2);
			CHECK(documented.emplace(section + " " + line.substr(2, end - 2), line).second);
		}
	}
	std::ostringstream dump;
	std::string missing;
	auto row = [&](char const* of, int32_t number, std::string const& last) {
		std::string const& found = documented[std::string(of) + " " + std::to_string(number)];
		if (!found.ends_with("| " + last + " |")) {
			missing += std::string(of) + " " + std::to_string(number) + ": " + last + "\n";
		}
		dump << of << "\n| " << number << " | " << last << " |\n";
	};

	for (nrpn::Param const& param : nrpn::kParams) {
		// As in MIDIFollow.XML
		row("Parameters", param.item,
		    param.sound != nrpn::kNoParam
		        ? params::paramNameForFile(param.sound < params::UNPATCHED_START ? params::Kind::PATCHED
		                                                                         : params::Kind::UNPATCHED_SOUND,
		                                   param.sound, true)
		        : params::paramNameForFile(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_START + param.global,
		                                   true));
	}
	for (size_t i = 0; i < nrpn::kSources.size(); i++) {
		row("Sources", static_cast<int32_t>(nrpn::kFirstCablePage + i), sourceToString(nrpn::kSources[i]));
	}

	soundEditor.currentSound = world.synth;
	soundEditor.currentModControllable = world.synth;
	soundEditor.currentSource = &world.synth->sources[0];
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	soundEditor.currentArpSettings = &world.synth_clip->arpSettings;
	std::set<int32_t> done;
	for (midi_settings::Setting const& setting : midi_settings::settings()) {
		if (!done.insert(setting.number).second) {
			continue; // Another item for the same thing
		}
		std::string takes;
		if (auto* const* enumeration = std::get_if<deluge::gui::menu_item::Enumeration*>(&setting.as)) {
			std::vector<std::string> options = optionsOf(setting);
			for (size_t i = 0; i < options.size(); i++) {
				bool past_dx7 =
				    setting.encoding == midi_settings::Encoding::WITHOUT_DX7 && i >= util::to_underlying(OscType::DX7);
				takes += (i != 0 ? ", " : "") + std::to_string(i + (past_dx7 ? 1 : 0)) + " " + options[i];
			}
			if (options.empty()) {
				takes = "0 to " + std::to_string((*enumeration)->size() - 1);
			}
		}
		else if (std::holds_alternative<deluge::gui::menu_item::Toggle*>(setting.as)) {
			takes = "0 off, 1 on";
		}
		else {
			auto* number = std::get<deluge::gui::menu_item::Number*>(setting.as);
			takes = std::to_string(number->getMinValue()) + " to " + std::to_string(number->getMaxValue())
			        + (setting.encoding == midi_settings::Encoding::CENTS ? " hundredths" : " spread");
		}
		row("Settings", setting.number, takes);
	}
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentSource = nullptr;
	soundEditor.currentParamManager = nullptr;
	soundEditor.currentArpSettings = nullptr;
	if (char const* path = std::getenv("DELUGE_NRPN_TABLE_DUMP")) {
		std::ofstream(path) << dump.str();
	}
	CHECK_TEXT(missing.empty(), missing.c_str());
}

TEST(MidiFollowNrpnTests, AParameterTakesAll14Bits) {
	Followed world;
	world.send(nrpn::kParamPage, kCutoff, 8192 + 1);
	LONGS_EQUAL(1 << 18, world.ofSynth(params::LOCAL_LPF_FREQ));
	world.send(nrpn::kParamPage, kCutoff, nrpn::kMax);
	LONGS_EQUAL(2147483647, world.ofSynth(params::LOCAL_LPF_FREQ));
	world.send(nrpn::kParamPage, kCutoff, 0);
	LONGS_EQUAL(-2147483647 - 1, world.ofSynth(params::LOCAL_LPF_FREQ));
	// Not another channel's, and not an RPN's
	world.send(nrpn::kParamPage, kCutoff, 5000, kChannel + 1);
	world.cc(101, 0, kChannel);
	world.cc(100, 0, kChannel);
	world.cc(6, 2, kChannel);
	LONGS_EQUAL(-2147483647 - 1, world.ofSynth(params::LOCAL_LPF_FREQ));
}

TEST(MidiFollowNrpnTests, AKitsAndAnAudioClipsParametersAreReached) {
	Followed world;
	constexpr uint8_t pan = 11;
	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	world.send(nrpn::kParamPage, pan, 8192 + 100);
	LONGS_EQUAL(100 << 18, world.ofDrum(params::LOCAL_PAN));
	world.kit_clip->affectEntire = true;
	world.send(nrpn::kParamPage, pan, 8192 - 100);
	LONGS_EQUAL(-(100 << 18), world.ofKit(params::UNPATCHED_PAN));
	LONGS_EQUAL(100 << 18, world.ofDrum(params::LOCAL_PAN));
	world.song->setCurrentClip(world.audio_clip);
	world.send(nrpn::kParamPage, pan, 8192 + 50);
	LONGS_EQUAL(50 << 18, world.ofAudio(params::UNPATCHED_PAN));
}

// The number is the pair: the cable is made, turned, and at 0 it goes, coming back with the polarity it had.
TEST(MidiFollowNrpnTests, APatchCableIsMadeAndEditedByItsPair) {
	Followed world;
	const uint8_t page = cablePage(PatchSource::LFO_GLOBAL_1);
	constexpr auto from = PatchSource::LFO_GLOBAL_1;
	constexpr int32_t to = params::LOCAL_LPF_FREQ;
	POINTERS_EQUAL(nullptr, world.cable(from, to));
	world.send(page, kCutoff, 8192 + 4096);
	CHECK(world.cable(from, to) != nullptr);
	LONGS_EQUAL(PatchCable::kMaxStrength / 2, world.cable(from, to)->param.getCurrentValue());

	const auto index = static_cast<uint8_t>(world.cable(from, to) - world.cables().patchCables);
	for (uint8_t unipolar : {1, 0, 127}) {
		world.cc(99, nrpn::kPolarityPage, kChannel);
		world.cc(98, index, kChannel);
		world.cc(6, unipolar, kChannel);
		CHECK((world.cable(from, to)->polarity == Polarity::UNIPOLAR) == (unipolar != 0));
	}
	const Polarity other =
	    PatchCable::getDefaultPolarity(from) == Polarity::UNIPOLAR ? Polarity::BIPOLAR : Polarity::UNIPOLAR;
	world.send(nrpn::kPolarityPage, index, other == Polarity::UNIPOLAR ? 1 << 7 : 0);
	world.send(page, kCutoff, 8192);
	POINTERS_EQUAL(nullptr, world.cable(from, to));
	world.send(page, kCutoff, 8192 - 8192);
	CHECK(world.cable(from, to) != nullptr);
	LONGS_EQUAL(-PatchCable::kMaxStrength, world.cable(from, to)->param.getCurrentValue());
	CHECK(world.cable(from, to)->polarity == other);

	// A pair the menus don't offer: a voice's own envelope to what the voices share
	const int32_t before = world.cables().numPatchCables;
	world.send(cablePage(PatchSource::ENVELOPE_1), nrpn::itemOf(params::GLOBAL_REVERB_AMOUNT, false).value(), 9000);
	LONGS_EQUAL(before, world.cables().numPatchCables);
}

TEST(MidiFollowNrpnTests, ADepthIsReachedByItsCablesNumber) {
	Followed world;
	world.send(cablePage(PatchSource::ENVELOPE_1), kCutoff, 8192 + 2000);
	PatchCable* cable = world.cable(PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ);
	CHECK(cable != nullptr);
	const auto index = static_cast<uint8_t>(cable - world.cables().patchCables);
	ParamDescriptor depth;
	depth.setToHaveParamAndSource(params::LOCAL_LPF_FREQ, PatchSource::ENVELOPE_1);
	auto strength = [&] {
		PatchCable* found = world.cable(PatchSource::VELOCITY, depth);
		return found != nullptr ? found->param.getCurrentValue() : 0;
	};
	world.send(depthPage(PatchSource::VELOCITY), index, 8192 + 1000);
	LONGS_EQUAL(1000 << 17, strength());
	// A controller moving stays with the cable it started on, though making this one can have moved it
	world.send(depthPage(PatchSource::VELOCITY), index, 8192 + 1001);
	LONGS_EQUAL(1001 << 17, strength());
	// A cable there isn't
	const int32_t before = world.cables().numPatchCables;
	world.send(depthPage(PatchSource::VELOCITY), 31, 9000);
	LONGS_EQUAL(before, world.cables().numPatchCables);
}

TEST(MidiFollowNrpnTests, TypesAreChosenByNumber) {
	Followed world;
	world.choose(1, util::to_underlying(OscType::TRIANGLE));
	CHECK(world.synth->sources[0].oscType == OscType::TRIANGLE);
	// The second oscillator's menu has no DX7, but the others keep the first's numbers
	world.choose(2, util::to_underlying(OscType::INPUT_L));
	CHECK(world.synth->sources[1].oscType == OscType::INPUT_L);
	world.choose(2, util::to_underlying(OscType::DX7));
	CHECK(world.synth->sources[1].oscType == OscType::INPUT_L);
	world.choose(2, util::to_underlying(OscType::ANALOG_SAW_2));
	CHECK(world.synth->sources[1].oscType == OscType::ANALOG_SAW_2);
	world.choose(2, 100); // There's no such option
	CHECK(world.synth->sources[1].oscType == OscType::ANALOG_SAW_2);

	// The filters keep their numbers where there's no lowpass gate
	world.choose(44, 3);
	CHECK(world.synth->lpfMode == FilterMode::LPG);
	world.choose(44, 4);
	CHECK(world.synth->lpfMode == FilterMode::SVF_BAND);
	world.song->setCurrentClip(world.audio_clip);
	const FilterMode before = world.audio->lpfMode;
	world.choose(44, 3);
	CHECK(world.audio->lpfMode == before);
	world.choose(44, 4);
	CHECK(world.audio->lpfMode == FilterMode::SVF_BAND);
}

TEST(MidiFollowNrpnTests, TransposeIsInSemitonesAndCents) {
	Followed world;
	world.send(nrpn::kSettingPage, 9, ((64 - 12) << 7) | 50);
	LONGS_EQUAL(-1150, (world.synth->sources[1].transpose * 100) + world.synth->sources[1].cents);
	LONGS_EQUAL(((64 - 12) << 7) | 50, midi_settings::get(world.synth_clip, 9).value());
	LONGS_EQUAL(0, world.synth->sources[0].transpose); // The oscillator the number is for
}

// Each setting, in each context: every value it can have is taken, and read back as the number that set it. Nothing
// else changes what the sound editor was on.
TEST(MidiFollowNrpnTests, EverySettingComesBackAsItWasSet) {
	Followed world;
	world.kit->selectedDrum = world.drum;
	std::set<int32_t> reached;
	auto check = [&](Clip* clip, bool types = true) {
		world.song->setCurrentClip(clip);
		for (midi_settings::Setting const& setting : midi_settings::settings()) {
			std::optional<uint16_t> was = midi_settings::get(clip, setting.number);
			if (!was) {
				continue;
			}
			reached.insert(setting.number);
			if (setting.number == 0 || (!types && setting.number <= 2)) {
				continue; // The synth modes and oscillator types are what this goes through
			}
			if (!types && (setting.number == 21 || setting.number == 29)) {
				continue; // Reversing reads the sample, which has no audio here
			}
			bool number = std::holds_alternative<deluge::gui::menu_item::Number*>(setting.as);
			for (int32_t v = 0; v < 128; v += number ? 21 : 1) {
				if (!number && v > 40) {
					break;
				}
				// DX7, grain and trio take memory in a way the tests' allocator can't give back
				// (menu_hierarchy_tests.cpp)
				if ((setting.number == 1 && v == util::to_underlying(OscType::DX7))
				    || (setting.number == 68 && v >= 5)) {
					continue;
				}
				uint16_t before = midi_settings::get(clip, setting.number).value_or(0);
				midi_settings::set(clip, setting.number, v << 7);
				std::optional<uint16_t> now = midi_settings::get(clip, setting.number);
				CHECK(now.has_value());
				if (number) {
					// What it reads as sets it to what it is
					midi_settings::set(clip, setting.number, *now);
					LONGS_EQUAL(*now, midi_settings::get(clip, setting.number).value());
				}
				else if (*now != v << 7 && *now != before && !(v > 1 && *now == 1 << 7)) {
					FAIL(("setting " + std::to_string(setting.number) + " took " + std::to_string(v) + " as "
					      + std::to_string(*now >> 7))
					         .c_str());
				}
			}
			midi_settings::set(clip, setting.number, *was);
			LONGS_EQUAL_TEXT(*was, midi_settings::get(clip, setting.number).value(),
			                 ("setting " + std::to_string(setting.number)).c_str());
		}
	};
	// What brings out the settings which depend on others: a sample with variants loaded, and these
	Sample sample;
	std::vector<AudioFileHolder*> holders;
	auto prepare = [&](Sound& sound) {
		for (Source& source : sound.sources) {
			auto* range = static_cast<MultisampleRange*>(source.getOrCreateFirstRange());
			CHECK(range != nullptr);
			range->sampleHolder.audioFile = &sample;
			range->rrCount = 1;
			holders.push_back(&range->sampleHolder);
		}
	};
	auto expose = [](Sound& sound) {
		for (auto& envelope : sound.envelopeConfig) {
			envelope.mode = deluge::modulation::EnvelopeMode::MPE;
		}
		sound.distortionMode = DistortionMode::LEGACY;
		sound.stutterConfig.useSongStutter = false;
		if (sound.isDrum()) {
			sound.polyphonic = PolyphonyMode::CHOKE;
		}
	};
	Sound* editing = soundEditor.currentSound;
	for (OscType type : {OscType::SAW, OscType::SAMPLE}) {
		// Samples only play in subtractive
		for (int32_t mode = 0; mode < (type == OscType::SAMPLE ? 1 : kNumSynthModes); mode++) {
			for (Sound* sound : {static_cast<Sound*>(world.synth), static_cast<Sound*>(world.drum)}) {
				sound->synthMode = static_cast<SynthMode>(mode);
				sound->sources[0].setOscType(type);
				sound->sources[1].setOscType(type);
				if (type == OscType::SAMPLE) {
					prepare(*sound);
					expose(*sound);
				}
			}
			check(world.synth_clip, type != OscType::SAMPLE);
			world.kit_clip->affectEntire = false;
			check(world.kit_clip, type != OscType::SAMPLE);
		}
	}
	world.kit_clip->affectEntire = true;
	check(world.kit_clip);
	check(world.audio_clip);
	for (AudioFileHolder* holder : holders) {
		holder->audioFile = nullptr; // It isn't the audio file manager's
	}
	POINTERS_EQUAL(editing, soundEditor.currentSound);

	std::string unreached;
	for (midi_settings::Setting const& setting : midi_settings::settings()) {
		if (!reached.contains(setting.number)) {
			unreached += std::to_string(setting.number) + " ";
		}
	}
	STRCMP_EQUAL("", unreached.c_str());
}

// A Track channel's setting goes to its own track, whatever is open, and a menu open on another goes on showing that.
TEST(MidiFollowNrpnTests, ATrackChannelSetsItsOwnTrack) {
	Followed world;
	for (int32_t t = 0; t < 3; ++t) {
		world.follow(kNumMIDIFollowChannelTypes + t, static_cast<uint8_t>(8 + t));
	}
	world.song->setCurrentClip(world.audio_clip);
	for (uint8_t channel = 8; channel < 11; channel++) {
		world.choose(1, util::to_underlying(OscType::TRIANGLE), channel);
	}
	CHECK(world.synth->sources[0].oscType == OscType::TRIANGLE);
	POINTERS_EQUAL(world.audio_clip, world.song->getCurrentClip());
}

// While a song is written, edits wait, and a setting's then waits for the card.
TEST(MidiFollowNrpnTests, EditsWaitForASongsWrite) {
	Followed world;
	const int32_t cutoff = world.ofSynth(params::LOCAL_LPF_FREQ);
	const OscType type = world.synth->sources[0].oscType;
	firmware_host::OnceTasks tasks;
	{
		Output::SongWrite writing(world.song);
		world.send(nrpn::kParamPage, kCutoff, 8192 + 5);
		world.choose(1, util::to_underlying(OscType::TRIANGLE));
		world.choose(1, util::to_underlying(OscType::SQUARE));
		LONGS_EQUAL(cutoff, world.ofSynth(params::LOCAL_LPF_FREQ));
		CHECK(world.synth->sources[0].oscType == type);
	}
	LONGS_EQUAL(5 << 18, world.ofSynth(params::LOCAL_LPF_FREQ));
	tasks.run();
	CHECK(world.synth->sources[0].oscType == OscType::SQUARE);
}

// What feedback has just sent and the controller sends back isn't an edit.
TEST(MidiFollowNrpnTests, AnEchoOfFeedbackIsIgnored) {
	Followed world;
	const MIDIFollowFeedbackChannelType feedback = midiEngine.midiFollowFeedbackChannelType;
	const bool filter = midiEngine.midiFollowFeedbackFilter;
	const uint32_t start = AudioEngine::audioSampleTimer;
	midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::A;
	midiEngine.midiFollowFeedbackFilter = true;
	world.send(nrpn::kParamPage, kCutoff, 8192 + 5);
	const int32_t received = world.ofSynth(params::LOCAL_LPF_FREQ);

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	midiFollow.sendNrpnFeedback(world.stack(memory)
	                                ->addTimelineCounter(world.synth_clip)
	                                ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
	                                ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ));
	world.send(nrpn::kParamPage, kCutoff, 100);
	const int32_t echoed = world.ofSynth(params::LOCAL_LPF_FREQ);
	AudioEngine::audioSampleTimer += kSampleRate;
	world.send(nrpn::kParamPage, kCutoff, 8192 + 6);
	const int32_t later = world.ofSynth(params::LOCAL_LPF_FREQ);
	midiEngine.midiFollowFeedbackChannelType = feedback;
	midiEngine.midiFollowFeedbackFilter = filter;
	AudioEngine::audioSampleTimer = start;

	LONGS_EQUAL(5 << 18, received);
	LONGS_EQUAL(5 << 18, echoed);
	LONGS_EQUAL(6 << 18, later);
}
