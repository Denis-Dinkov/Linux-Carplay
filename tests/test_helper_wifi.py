#!/usr/bin/python3 -I
"""5 GHz channel choice in packaging/diplay-helper (run by make test)."""
import importlib.machinery
import importlib.util
import os
import sys

sys.dont_write_bytecode = True  # no __pycache__ next to the packaged helper

path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "packaging", "diplay-helper")
loader = importlib.machinery.SourceFileLoader("helper", path)
spec = importlib.util.spec_from_loader("helper", loader)
h = importlib.util.module_from_spec(spec)
loader.exec_module(h)

# iw phy info lines from an Intel AX201 under country BG
IW = """\t\t\t* 5180.0 MHz [36] (22.0 dBm) (no IR)
\t\t\t* 5260.0 MHz [52] (22.0 dBm) (no IR, radar detection)
\t\t\t* 5340.0 MHz [68] (disabled)
\t\t\t* 5745.0 MHz [149] (22.0 dBm)
\t\t\t* 5765.0 MHz [153] (22.0 dBm)
\t\t\t* 5785.0 MHz [157] (22.0 dBm)
\t\t\t* 5805.0 MHz [161] (22.0 dBm)
\t\t\t* 5825.0 MHz [165] (22.0 dBm)
\t\t\t* 5955.0 MHz [1] (22.0 dBm)
\t\t\t* 2412.0 MHz [1] (22.0 dBm)"""


class R:
    stdout = IW


h.run = lambda *cmd, **kw: R()
assert h.free_5ghz_channels("phy0") == [149, 153, 157, 161, 165], h.free_5ghz_channels("phy0")
assert h.vht80_center(149, [149, 153, 157, 161, 165]) == 5775
assert h.vht80_center(153, [149, 153, 157, 161]) == 0  # not the block's first channel
assert h.vht80_center(149, [149, 153, 157]) == 0       # block not fully allowed
assert h.vht80_center(36, [36, 40, 44, 48]) == 5210
print("test_helper_wifi: ok")
