#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compare camera source definitions and event IDs with a stock ARM32 vendor/lib."""

import argparse
from pathlib import Path
import re
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def symbols(elf, *, imported=False):
    table = subprocess.check_output(["readelf", "--dyn-syms", "--wide", elf], text=True)
    return {fields[7].split("@")[0] for line in table.splitlines()
            if len(fields := line.split()) >= 8 and fields[4] == "GLOBAL"
            and (fields[6] == "UND") == imported and fields[3] in ("FUNC", "NOTYPE")}


def check_events(stats):
    header = (ROOT / "include/mct/mct_event.h").read_bytes()
    blob = stats.read_bytes()
    if not blob.startswith(b"\x7fELF\x01\x01"):
        raise SystemExit(f"Expected little-endian ELF32 in {stats}")
    # The stock name tables reference pooled strings by their C.19 offsets.
    for kind, count in ((b"CONTROL", 34), (b"MODULE", 184)):
        names = re.findall(rb"ADD_ENTRY\((MCT_EVENTS?_" + kind + rb"_\w+)\)", header)
        if len(names) != count:
            raise SystemExit(f"Expected {count} {kind.decode()} entries, found {len(names)}")
        second = blob.index(b"\0" + names[1] + b"\0") + 1
        offset = blob.index(struct.pack("<I", second)) - 4
        for idx, expected in enumerate(names):
            address = struct.unpack_from("<I", blob, offset + 4 * idx)[0]
            if not blob.startswith(expected + b"\0", address):
                raise SystemExit(f"{stats}: event {idx} should be {expected.decode()}")
        print(f"{count} {kind.decode()} events matched")


def source_functions(module):
    bp = (module / "Android.bp").read_text()
    paths = set(re.findall(r'"([^"]+\.c)"', bp))
    units = {module / path for path in paths if not path.endswith("_test.c")}
    expected = {f for f in module.rglob("*.c") if not f.name.endswith("_test.c")}
    if units != expected:
        raise SystemExit(f"Check {module}/Android.bp sources: {sorted(units ^ expected)}")
    code = "\n".join(p.read_text() for p in sorted(units))
    code = re.sub(r'/\*.*?\*/|//[^\n]*', '', code, flags=re.S)
    definitions = set(re.findall(r"^\s*(?:\w+\s+){1,3}\**\s*(\w+)\s*\([^;{}]*?\)\s*\{",
                                 code, flags=re.M))
    calls = set(re.findall(r"\b(mct_\w+)\s*\(", code))
    return definitions, calls - definitions


def require(label, required, provided):
    missing = required - provided
    if not required or missing:
        raise SystemExit(f"{label}: empty reference or missing names {sorted(missing)}")
    print(f"{label}: {len(required)} names matched")


def check(libdir):
    check_events(libdir / "libmmcamera2_stats_modules.so")
    mct = symbols(libdir / "libmmcamera2_mct.so")
    iface, iface_calls = source_functions(ROOT / "iface")
    stock = symbols(libdir / "libmmcamera2_iface_modules.so")
    require("IFACE", {s for s in stock if s.startswith(("iface_", "module_iface_", "port_iface_"))},
            iface)
    require("IFACE calls into MCT", iface_calls, mct)
    shim = symbols(libdir / "libmmcamera2_mct_shimlayer.so", imported=True)
    require("MCT shim imports", {s for s in shim if s.startswith("module_iface_")}, iface)

    pp, pp_calls = source_functions(ROOT / "pp_buf_mgr")
    exports = set(re.findall(r"\b(pp_\w+);", (ROOT / "pp_buf_mgr/exports.map").read_text()))
    stock = symbols(libdir / "libmmcamera2_pp_buf_mgr.so")
    require("PP buffer manager", {s for s in stock if s.startswith("pp_")}, pp & exports)
    require("PP calls into MCT", pp_calls, mct)
    for name in ("cpp", "c2d"):
        imports = symbols(libdir / f"libmmcamera2_{name}_module.so", imported=True)
        require(f"{name.upper()} imports", {s for s in imports if s.startswith("pp_")}, pp & exports)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libdir", type=Path, help="unmodified stock vendor/lib")
    check(parser.parse_args().libdir)
