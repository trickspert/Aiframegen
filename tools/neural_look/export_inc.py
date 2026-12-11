#!/usr/bin/env python3
"""neural_look.bin (raw float32) -> core/src/neural_look_weights.inc and shaders/ copy note.

    export_inc.py <neural_look.bin> <out.inc>
"""
import sys

import numpy as np

a = np.fromfile(sys.argv[1], dtype=np.float32)


def fmt(x):
    s = f"{float(x):.8g}"
    return (s if ("." in s or "e" in s or "n" in s) else s + ".0") + "f"


with open(sys.argv[2], "w") as f:
    f.write(f"// Aero Neural Look weights ({a.size} floats), exported by tools/neural_look/export_inc.py. Do not edit.\n")
    for i in range(0, a.size, 12):
        f.write(", ".join(fmt(x) for x in a[i:i + 12]) + ",\n")
print(a.size, "floats")
