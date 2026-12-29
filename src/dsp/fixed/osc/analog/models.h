/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "dsp/fixed/osc/analog/cores/saw.h"
#include "dsp/fixed/osc/analog/cores/sine.h"
#include "dsp/fixed/osc/analog/cores/square.h"
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The oscillators and warps there are. Adding an oscillator is its core and its case here.
namespace deluge::dsp::fixed::analog {

/// The oscillator type pad
enum class Model : uint8_t {
	SAW,
	SINE,
	SQUARE,
};

/// The warper type pad
enum class WarpType : uint8_t {
	OFF,
	FM,
	SYNC,
	RING,
};

/// Call @p f.template operator()<C>() with the core @p model stands for. (A model with no case here fails the build:
/// -Werror=switch)
template <class F>
[[gnu::always_inline]] inline void with_core(Model model, F&& f) {
	switch (model) {
	case Model::SAW:
		f.template operator()<SawCore>();
		return;
	case Model::SINE:
		f.template operator()<SineCore>();
		return;
	case Model::SQUARE:
		f.template operator()<SquareCore>();
		return;
	}
}

/// with_core(), with the plain core for @p params where there is one (PlainSawCore, PlainSquareCore). Each is loops of
/// its own, about a kilobyte for each phase source, so only for the ones worth it
template <class F>
[[gnu::always_inline]] inline void with_core_for(Model model, const BlockParams& params, F&& f) {
	if (model == Model::SAW && PlainSawCore::fits(params)) {
		f.template operator()<PlainSawCore>();
	}
	else if (model == Model::SQUARE && PlainSquareCore::fits(params)) {
		f.template operator()<PlainSquareCore>();
	}
	else {
		with_core(model, f);
	}
}

} // namespace deluge::dsp::fixed::analog
