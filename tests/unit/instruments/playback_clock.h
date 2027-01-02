// Playback going on, driven by the song's clock.
#pragma once
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include <algorithm>
#include <cstdint>

namespace {
// Plays on for some ticks of the song's tempo, as the audio engine does: each of the clock's ticks actioned as it falls
// due (AudioEngine::tickSongFinalizeWindows(), which the tests don't build).
void playTicks(int32_t ticks, int32_t samples_per_tick = 2205) {
	const uint32_t end = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(ticks) * samples_per_tick);
	while (true) {
		auto next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
		bool swung = false;
		if (playbackHandler.swungTickScheduled
		    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
			next = playbackHandler.scheduledSwungTickTime;
			swung = true;
		}
		if (static_cast<int32_t>(next - AudioEngine::audioSampleTimer) <= 0) {
			if (swung) {
				playbackHandler.actionSwungTick();
				playbackHandler.scheduleSwungTick();
			}
			else {
				playbackHandler.actionTimerTick();
			}
			continue;
		}
		if (static_cast<int32_t>(end - AudioEngine::audioSampleTimer) <= 0) {
			break;
		}
		AudioEngine::audioSampleTimer += std::min(next, end) - AudioEngine::audioSampleTimer;
	}
}
} // namespace
