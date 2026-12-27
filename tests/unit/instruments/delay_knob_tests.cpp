// The delay's lower gold knob: the moving head type has an amount and a feedback, which a press switches it between,
// while the other types have only the amount, and a press switches those between digital and analog.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/settings/runtime_feature_settings.h"

namespace {

constexpr int32_t kLower = 0;
constexpr int32_t kUnity = 1 << 30; // the feedback that repeats forever

/// A mod controllable with its delay's gold knobs selected
struct DelayKnobs {
	DelayKnobs(Instruments& world, Clip* clip, ModControllableAudio* controls, ParamManager& manager)
	    : controls(controls),
	      stack(world.stack(memory)->addTimelineCounter(clip)->addOtherTwoThingsButNoNoteRow(controls, &manager)) {
		*controls->getModKnobMode() = 3;
	}
	void press() const {
		controls->modEncoderButtonAction(kLower, true, stack);
		controls->modEncoderButtonAction(kLower, false, stack);
	}
	/// Whether the lower knob is on the param @p p of @p kind
	[[nodiscard]] bool isOn(params::Kind kind, int32_t p) const {
		std::array<char, MODEL_STACK_MAX_SIZE> copy{};
		copyModelStack(copy.data(), stack, sizeof(ModelStackWithThreeMainThings));
		ModelStackWithAutoParam* param = controls->getParamFromModEncoder(
		    kLower, reinterpret_cast<ModelStackWithThreeMainThings*>(copy.data()), true);
		return param->autoParam != nullptr && param->paramCollection->getParamKind() == kind && param->paramId == p;
	}

	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModControllableAudio* controls;
	ModelStackWithThreeMainThings* stack;
};

} // namespace

TEST_GROUP(DelayKnobTests){};

TEST(DelayKnobTests, APressSwitchesASynthsMovingHeadBetweenAmountAndFeedback) {
	Instruments world;
	const DelayKnobs knobs(world, world.synth_clip, world.synth, world.synth_clip->paramManager);
	world.synth->delay.type = DelayType::MOVING_HEAD;
	CHECK_TRUE(knobs.isOn(params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK));
	knobs.press();
	CHECK_TRUE(knobs.isOn(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_DELAY_FEEDBACK));
	CHECK_TRUE(world.synth->delay.type == DelayType::MOVING_HEAD);
	knobs.press();
	CHECK_TRUE(knobs.isOn(params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK));
}

TEST(DelayKnobTests, APressSwitchesAKitsMovingHeadBetweenAmountAndFeedback) {
	Instruments world;
	const DelayKnobs knobs(world, world.kit_clip, world.kit, world.kit_clip->paramManager);
	world.kit->delay.type = DelayType::MOVING_HEAD;
	CHECK_TRUE(knobs.isOn(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_AMOUNT));
	knobs.press();
	CHECK_TRUE(knobs.isOn(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_FEEDBACK));
	knobs.press();
	CHECK_TRUE(knobs.isOn(params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_DELAY_AMOUNT));
}

// Otherwise the feedback would be out of the gold knob's reach
TEST(DelayKnobTests, TheMovingHeadsPressIsTheSameWithTheAlternativeKnobParams) {
	Instruments world;
	const DelayKnobs knobs(world, world.synth_clip, world.synth, world.synth_clip->paramManager);
	world.synth->delay.type = DelayType::MOVING_HEAD;
	const SyncLevel sync = world.synth->delay.syncLevel;
	const uint32_t setting = runtimeFeatureSettings.get(RuntimeFeatureSettingType::AltGoldenKnobDelayParams);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::AltGoldenKnobDelayParams, RuntimeFeatureStateToggle::On);
	knobs.press();
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::AltGoldenKnobDelayParams, setting);
	CHECK_TRUE(knobs.isOn(params::Kind::UNPATCHED_SOUND, params::UNPATCHED_DELAY_FEEDBACK));
	CHECK_TRUE(world.synth->delay.syncLevel == sync);
}

// The other types don't use the feedback, so the knob goes back to the amount for them
TEST(DelayKnobTests, TheOtherTypesKnobIsAlwaysTheAmount) {
	Instruments world;
	const DelayKnobs knobs(world, world.synth_clip, world.synth, world.synth_clip->paramManager);
	world.synth->delay.type = DelayType::MOVING_HEAD;
	knobs.press();
	world.synth->delay.type = DelayType::DIGITAL;
	CHECK_TRUE(knobs.isOn(params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK));
	knobs.press();
	CHECK_TRUE(world.synth->delay.type == DelayType::ANALOG);
	CHECK_TRUE(knobs.isOn(params::Kind::PATCHED, params::GLOBAL_DELAY_FEEDBACK));
	knobs.press();
	CHECK_TRUE(world.synth->delay.type == DelayType::DIGITAL);
}

// The moving head's amount can go all the way to only the repeats, even where the feedback has to stay below 1
TEST(DelayKnobTests, OnlyTheFeedbackIsLimited) {
	Delay delay;
	Delay::State state{};
	delay.type = DelayType::MOVING_HEAD;
	delay.setupAmounts(state, INT32_MAX, 0, false);
	LONGS_EQUAL(INT32_MAX, state.delayFeedbackAmount);
	LONGS_EQUAL(kUnity, state.movingHeadFeedback);
	delay.setupAmounts(state, INT32_MAX, INT32_MIN, false);
	LONGS_EQUAL(0, state.movingHeadFeedback);
	delay.setupAmounts(state, INT32_MAX, INT32_MAX, true);
	LONGS_EQUAL(INT32_MAX, state.delayFeedbackAmount);
	CHECK_TRUE(state.movingHeadFeedback < kUnity);

	delay.type = DelayType::DIGITAL;
	delay.setupAmounts(state, INT32_MAX, INT32_MAX, true);
	CHECK_TRUE(state.delayFeedbackAmount < kUnity);
}
