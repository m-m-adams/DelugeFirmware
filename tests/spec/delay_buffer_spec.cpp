#include "dsp/delay/delay_buffer.h"
#include "memory/memory_allocator_interface.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <span>
#include <vector>

// The delay reads and writes a resampling buffer a block at a time. Here that's held to what the per-sample functions
// (advance(), clearAndMoveOn(), writeResampled()) do with the same input, for buffers from tiny to normal and for the
// rate moving about on either side of the native one.

void* allocLowSpeed(uint32_t requiredSize, void*) {
	return calloc(1, requiredSize);
}
extern "C" void delugeDealloc(void* address) {
	free(address);
}

namespace {

constexpr int32_t kInputPeakBits = 27;
// Weights are only good to 15 or so bits. So right at the edge of a triangle, where the weight should reach zero, one
// version may write a trace of the input where the other writes nothing. A misplaced write is out by thousands of times
// more than this
constexpr int64_t kWriteTolerance = 1 << (kInputPeakBits - 12);

int64_t largestDifference(std::span<const StereoSample> a, std::span<const StereoSample> b) {
	int64_t largest = 0;
	for (size_t i = 0; i < a.size(); i++) {
		largest = std::max(largest, std::abs((int64_t)a[i].l - b[i].l));
		largest = std::max(largest, std::abs((int64_t)a[i].r - b[i].r));
	}
	return largest;
}

struct Results {
	int64_t readDifference = 0;
	int64_t bufferDifference = 0;
	int32_t positionMismatches = 0;
	int32_t wrapMismatches = 0;
	int32_t moveMismatches = 0;
	int32_t wraps = 0;
};

/// Run a pair of buffers alongside each other, one by blocks and one by samples. If reading, the read is done and then
/// the write from the same place, as for the delay's primary buffer; otherwise just a clearing write, as for its
/// secondary one
Results compare(size_t size, double lowestSpeed, double highestSpeed, bool reading) {
	std::mt19937 random{1};
	auto between = [&](double low, double high) { return std::uniform_real_distribution<double>{low, high}(random); };

	uint32_t nativeRate = (uint64_t)DelayBuffer::kNeutralSize * kMaxSampleValue / size;
	DelayBuffer blocks;
	DelayBuffer samples;
	blocks.init(nativeRate);
	samples.init(nativeRate);
	for (DelayBuffer* buffer : {&blocks, &samples}) {
		std::fill(buffer->begin(), buffer->end(), StereoSample{0, 0});
	}

	Results results;
	for (int32_t block = 0; block < 750; block++) {
		std::vector<StereoSample> input(1 + random() % 128);
		for (StereoSample& sample : input) {
			sample = {(int32_t)random() >> (31 - kInputPeakBits), (int32_t)random() >> (31 - kInputPeakBits)};
		}
		int32_t rate = nativeRate * between(lowestSpeed, highestSpeed);
		blocks.setupForRender(rate);
		samples.setupForRender(rate);
		if (blocks.isNative()) {
			continue;
		}

		bool blocksWrapped = false;
		bool samplesWrapped = false;
		if (reading) {
			struct Position {
				StereoSample* current;
				uint32_t longPos;
				uint8_t lastShortPos;
			};
			auto save = [](DelayBuffer& b) { return Position{&b.current(), b.longPos, b.lastShortPos}; };
			auto restore = [](DelayBuffer& b, Position position) {
				b.setCurrent(position.current);
				b.longPos = position.longPos;
				b.lastShortPos = position.lastShortPos;
			};
			Position blocksStart = save(blocks);
			Position samplesStart = save(samples);

			std::vector<StereoSample> blocksRead(input.size());
			std::vector<StereoSample> samplesRead(input.size());
			// Compare the reads alone, from identical contents
			std::copy(samples.begin(), samples.end(), blocks.begin());
			blocksWrapped = blocks.clearAndReadResampled(blocksRead);
			for (StereoSample& sample : samplesRead) {
				int32_t strength2 =
				    samples.advance([&] { samplesWrapped = samples.clearAndMoveOn() || samplesWrapped; });
				int32_t strength1 = 65536 - strength2;
				StereoSample* next = &samples.current() + 1;
				if (next == samples.end()) {
					next = samples.begin();
				}
				sample.l = (multiply_32x32_rshift32(samples.current().l, strength1 << 14)
				            + multiply_32x32_rshift32(next->l, strength2 << 14))
				           << 2;
				sample.r = (multiply_32x32_rshift32(samples.current().r, strength1 << 14)
				            + multiply_32x32_rshift32(next->r, strength2 << 14))
				           << 2;
			}
			results.readDifference = std::max(results.readDifference, largestDifference(blocksRead, samplesRead));

			restore(blocks, blocksStart);
			restore(samples, samplesStart);
			blocks.writeResampledBlock(input, false);
			for (StereoSample sample : input) {
				int32_t strength2 = samples.advance([&] { samples.moveOn(); });
				samples.writeResampled(sample, 65536 - strength2, strength2);
			}
		}
		else {
			auto written = blocks.writeResampledBlock(input, true);
			blocksWrapped = written.wrapped;
			int32_t samplesMovedOn = 0;
			for (StereoSample sample : input) {
				int32_t strength2 = samples.advance([&] {
					samplesWrapped = samples.clearAndMoveOn() || samplesWrapped;
					samplesMovedOn++;
				});
				samples.writeResampled(sample, 65536 - strength2, strength2);
			}
			results.moveMismatches += written.samplesMovedOn != samplesMovedOn;
		}

		results.wraps += samplesWrapped;
		results.wrapMismatches += blocksWrapped != samplesWrapped;
		results.positionMismatches += (&blocks.current() - blocks.begin()) != (&samples.current() - samples.begin());
		results.positionMismatches += (blocks.longPos & 0xFFFFFF) != (samples.longPos & 0xFFFFFF);
		results.bufferDifference =
		    std::max(results.bufferDifference,
		             largestDifference({blocks.begin(), blocks.end()}, {samples.begin(), samples.end()}));
	}
	return results;
}

struct Speeds {
	const char* name;
	double lowest;
	double highest;
};

} // namespace

// clang-format off
describe delay_buffer("Resampling a delay buffer a block at a time", ${
	static constexpr Speeds kSpeeds[] = {
		{"far below the native rate", 0.05, 0.5},
		{"below the native rate", 0.5, 0.999},
		{"up to 1.5x the native rate", 1.001, 1.49},
		{"up to 2x the native rate", 1.5, 1.99},
		{"up to 8x the native rate", 2, 7.9},
		{"beyond 8x the native rate", 8.1, 20},
		{"either side of the native rate", 0.9, 1.1},
	};
	for (const Speeds& speeds : kSpeeds) {
		context(speeds.name, _ {
			for (bool reading : {true, false}) {
				it(reading ? "reads and writes back like the per-sample functions"
				           : "clears and writes like the per-sample functions", _ {
					for (size_t size : {30, 150, 1000, 9000}) {
						Results results = compare(size, speeds.lowest, speeds.highest, reading);
						expect(results.readDifference).to_equal(int64_t{0});
						expect(results.bufferDifference).to_be_less_than(kWriteTolerance);
						expect(results.positionMismatches).to_equal(0);
						expect(results.wrapMismatches).to_equal(0);
						expect(results.moveMismatches).to_equal(0);
						expect(results.wraps).to_be_greater_than(0);
					}
				});
			}
		});
	}
});

CPPSPEC_SPEC(delay_buffer);
