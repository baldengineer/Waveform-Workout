# SPDX-License-Identifier: MIT
"""Generate the three amplitude choices for the XY drift A DMA stream."""

import math
from pathlib import Path
import sys


def generate(path, vref_mv):
    count = 998
    with path.open("w", encoding="ascii") as out:
        print(f'_Static_assert(DRIFT_A_SAMPLES == {count}, "Drift table length");', file=out)
        print("static const uint16_t drift_sines[][DRIFT_A_SAMPLES] = {", file=out)
        for peak_mv in (100, 250, 500):
            # The DAC is primed separately. DMA starts one sample past zero phase.
            codes = [round((750 + peak_mv * math.sin(math.tau * i / count)) * 4096 / vref_mv)
                     for i in range(1, count + 1)]
            print("    {", file=out)
            for i in range(0, count, 16):
                print("        " + ", ".join(map(str, codes[i:i+16])) + ",", file=out)
            print("    },", file=out)
        print("};", file=out)


if __name__ == "__main__":
    generate(Path(sys.argv[1]), int(sys.argv[2]))
