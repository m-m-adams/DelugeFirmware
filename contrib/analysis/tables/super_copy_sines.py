#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
#
# The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
# terms of the GNU General Public License as published by the Free Software Foundation,
# either version 3 of the License, or (at your option) any later version.
#
# This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
# without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License along with this program.
# If not, see <https://www.gnu.org/licenses/>.
"""Generates the sine polynomials SuperWarp plays, kPlain and kShaped, in
src/dsp/fixed/osc/analog/warps/super.h.

Under super the oscillator and its copies are worked out in 16 bits, with shorter polynomials than SineCore's. Both are

    y = x (1 - z) p(z),   z = x^2,   x from -1 to 1 through the cycle

which is 0 at the cycle's ends whatever p is. They're least squares fits over one cycle, upside down, as x runs the
other way to the oscillator's v.

- kPlain: sin(pi x), with p of 1, z and z^2.
- kShaped: the oscillator's own fed back sine (kFeedback, read here from cores/sine.h, so run this again if that
  changes), whose p has 1, z, z^2, z^4 and z^8, with the z^2 left out. That saves a voice a multiply and its
  addition. The fit is linear in the wave, so fitting each of kFeedback's rows (one a power of the feedback) gives the
  best fit at every feedback at once.

It needs numpy: uv run --with numpy contrib/analysis/tables/super_copy_sines.py [--check]

Prints the tables and how far off they are. With --check it only compares them
with what's in super.h, and fails if they differ.
"""

import re
import sys
from pathlib import Path

import numpy as np

ANALOG = Path(__file__).resolve().parents[3] / "src/dsp/fixed/osc/analog"
SAMPLES = 4096
OSCILLATOR_POWERS = (0, 1, 2, 4, 8)
SHAPED_POWERS = (0, 1, 4, 8)
PLAIN_POWERS = (0, 1, 2)

x = (np.arange(SAMPLES) - SAMPLES / 2) / (SAMPLES / 2)
z = x * x


def basis(powers):
    return np.array([x * (1 - z) * z**p for p in powers]).T


def fit(powers, waves):
    return np.linalg.lstsq(basis(powers), waves, rcond=None)[0]


def read_table(path, name):
    """The floats in the initialiser of the array called name"""
    body = re.search(rf"\b{name}\b\s*\{{(.*?)\}};", path.read_text(), re.S).group(1)
    return [float(v) for v in re.findall(r"(-?\d+\.\d*(?:e-?\d+)?)f", body)]


def harmonics(wave):
    return np.abs(np.fft.rfft(wave))[1:25] / (SAMPLES / 2)


def report(plain, shaped, feedback):
    sine = np.sin(np.pi * x)
    error = np.sqrt(np.mean((basis(PLAIN_POWERS) @ -plain - sine) ** 2) / 0.5)
    print(f"plain: error {20 * np.log10(error):.1f} dB")
    for beta in (0.0, 0.25, 0.5, 0.75, 1.0):
        powers = beta ** np.arange(4)
        own = basis(OSCILLATOR_POWERS) @ (powers @ feedback)
        copy = basis(SHAPED_POWERS) @ -(powers @ shaped)
        a, b = harmonics(own), harmonics(copy)
        worst = np.abs(20 * np.log10(b / a))[a > 0.01].max()
        rms = np.sqrt(np.mean((copy - own) ** 2) / np.mean(own**2))
        print(f"shaped at {beta:.2f}: error {20 * np.log10(rms):.1f} dB, harmonics above -40 dB within {worst:.2f} dB")


def main():
    rows = np.array(read_table(ANALOG / "cores/sine.h", "kFeedback")).reshape(4, 8)
    feedback = rows[:, : len(OSCILLATOR_POWERS)]
    plain = -fit(PLAIN_POWERS, np.sin(np.pi * x))
    shaped = -fit(SHAPED_POWERS, basis(OSCILLATOR_POWERS) @ feedback.T).T

    if "--check" in sys.argv[1:]:
        source = ANALOG / "warps/super.h"
        same = np.allclose(read_table(source, "kPlain"), plain, rtol=1e-5, atol=1e-6) and np.allclose(
            read_table(source, "kShaped"), shaped.ravel(), rtol=1e-5, atol=1e-6
        )
        print("super.h matches" if same else "super.h differs: run this without --check for its tables")
        return 0 if same else 1

    print("kPlain{" + ", ".join(f"{c:.9g}f" for c in plain) + "};")
    print("kShaped{")
    for row in shaped:
        print("    " + ", ".join(f"{c:.7g}f" for c in row) + ",")
    print("};")
    report(plain, shaped, feedback)
    return 0


if __name__ == "__main__":
    sys.exit(main())
