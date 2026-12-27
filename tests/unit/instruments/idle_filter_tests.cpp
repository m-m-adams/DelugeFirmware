// A filter that's wide open is off, and one whose only cables come from expression sources (as every new synth's LPF
// has, from Y) stays off in each note until one of them moves.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/voice/voice.h"
#include <array>
#include <initializer_list>
#include <optional>

namespace {
constexpr uint32_t kX = 1 << 0;
constexpr uint32_t kY = 1 << 1;
constexpr uint32_t kAftertouch = 1 << 2;

struct Cable {
	PatchSource from;
	int32_t param;
	Polarity polarity;
	// Or the depth of its cable to the param
	std::optional<PatchSource> controlled = std::nullopt;
};

// What a synth with just these cables has at the LPF's frequency
std::optional<uint32_t> atLpf(std::initializer_list<Cable> patch) {
	Instruments world;
	ParamManagerForTimeline& manager = world.synth_clip->paramManager;
	PatchCableSet& cables = *manager.getPatchCableSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack =
	    world.stack(memory)->addTimelineCounter(world.synth_clip)->addOtherTwoThingsButNoNoteRow(world.synth, &manager);
	cables.numPatchCables = 0;
	for (Cable const& cable : patch) {
		PatchCable& made = cables.patchCables[cables.numPatchCables++];
		made.setup(cable.from, cable.param, 1 << 28);
		made.polarity = cable.polarity;
		if (cable.controlled) {
			made.destinationParamDescriptor.addSource(*cable.controlled);
		}
	}
	CHECK(cables.setupPatching(stack->addParamCollection(&cables, manager.getPatchCableSetSummary())));
	return cables.expressionIdlingAtParam(params::LOCAL_LPF_FREQ);
}

constexpr Cable kYToLpf{PatchSource::Y, params::LOCAL_LPF_FREQ, Polarity::BIPOLAR};
} // namespace

TEST_GROUP(IdleFilterTests){};

TEST(IdleFilterTests, ExpressionWhichDoesNothingAtRestIdles) {
	CHECK(atLpf({}) == 0U);
	CHECK(atLpf({kYToLpf}) == kY);
	CHECK(atLpf({kYToLpf, {PatchSource::X, params::LOCAL_LPF_FREQ, Polarity::BIPOLAR}}) == (kX | kY));
	CHECK(atLpf({{PatchSource::AFTERTOUCH, params::LOCAL_LPF_FREQ, Polarity::UNIPOLAR}}) == kAftertouch);
	// Cables elsewhere don't count
	CHECK(atLpf({kYToLpf, {PatchSource::ENVELOPE_1, params::LOCAL_HPF_FREQ, Polarity::BIPOLAR}}) == kY);
	// Nor does what controls the depth of a cable which does nothing
	CHECK(atLpf({kYToLpf, {PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ, Polarity::BIPOLAR, PatchSource::Y}}) == kY);
}

TEST(IdleFilterTests, CablesWhichActAtRestDoNotIdle) {
	// Bipolar aftertouch rests at its minimum, and unipolar X at its middle
	CHECK(!atLpf({{PatchSource::AFTERTOUCH, params::LOCAL_LPF_FREQ, Polarity::BIPOLAR}}).has_value());
	CHECK(!atLpf({{PatchSource::X, params::LOCAL_LPF_FREQ, Polarity::UNIPOLAR}}).has_value());
	CHECK(!atLpf({kYToLpf, {PatchSource::ENVELOPE_1, params::LOCAL_LPF_FREQ, Polarity::BIPOLAR}}).has_value());
	CHECK(!atLpf({{PatchSource::VELOCITY, params::LOCAL_LPF_FREQ, Polarity::BIPOLAR}}).has_value());
}

TEST(IdleFilterTests, AFilterIsNeededOnceItsExpressionMoves) {
	FilterNeed need{.always = false, .onceMoved = kY};
	CHECK_FALSE(need.given(0));
	CHECK_FALSE(need.given(kX | kAftertouch));
	CHECK(need.given(kX | kY));
	CHECK((FilterNeed{.always = true, .onceMoved = 0}).given(0));
}
