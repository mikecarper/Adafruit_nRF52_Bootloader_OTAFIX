#!/usr/bin/env python3
"""Run the real Companion stack transition policy against simulated nRF52840 flash.

From the loader checkout run python3 test/zdfu_transition_test.py with a C11
compiler. No board, SDK, downloaded images or keys are needed.
"""

import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
TEST = ROOT / "test" / "zdfu_transition_test.c"
PAGE = 4096
BOARD = 0x5A340110


def fixture(name, pages):
    return hashlib.shake_256(name.encode("ascii")).digest(PAGE * pages)


def pin(data):
    return "{" + ",".join(map(str, hashlib.sha256(data).digest())) + "}"


def run(tmp):
    zephyr = fixture("Zephyr", 22)
    nordic = fixture("S140", 37)
    install = fixture("Install", 1) + zephyr
    restore = fixture("Restore", 1) + nordic
    app = fixture("Native app", 162)  # Fills the entire slot up to the staged loader.
    successor = fixture("Next loader", 10)
    payload = install + restore + app + successor
    defines = {
        "MOTA_RESIDENT_BRIDGE": 1,
        "OTA_DELTA_HOST_TEST": 1,
        "MOTA_GP37_FIELD": 1,
        "MOTA_PREAPP_PAGES": 37,
        "MOTA_INTERNAL_BOOTLOADER_UPDATE": 1,
        "MOTA_ZDFU": 1,
        "MOTA_RAM_ARENA_SIZE": 65536,
        "MOTA_RESIDENT_BUILD_BOARD": BOARD,
        "MOTA_RESIDENT_BOARD": BOARD,
        "MOTA_RESIDENT_APP_SIZE": len(app),
        "TEST_APP_BYTES": len(app),
        "MOTA_RESIDENT_S140_SIZE": len(nordic),
        "MOTA_RESIDENT_ZEPHYR_SIZE": len(zephyr),
        "ZDFU_INSTALL_SIZE": len(install),
        "ZDFU_RESTORE_SIZE": len(restore),
        "MOTA_RESIDENT_S140_SHA": pin(nordic),
        "MOTA_RESIDENT_ZEPHYR_SHA": pin(zephyr),
        "MOTA_RESIDENT_ZEPHYR_FILE_SHA": pin(zephyr),
        "MOTA_RESIDENT_APP_SHA": pin(app),
        "ZDFU_NEXT_SHA": pin(successor),
        "ZDFU_INSTALL_SHA": pin(install),
        "ZDFU_RESTORE_SHA": pin(restore),
    }
    # Allow individual overrides to exercise production build-time guards.
    (tmp / "zdfu_test_pins.h").write_text("".join(
        f"#ifndef {key}\n#define {key} {value}\n#endif\n" for key, value in defines.items()
    ), encoding="ascii")
    cc = shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(tmp), "-I", str(SRC)
    ]
    binary = tmp / "zdfu_test"
    for has_next in (True, False):
        mode = ["-DZDFU_HAS_NEXT=1"] if has_next else []
        subprocess.run([*cc, *mode, TEST, SRC / "sha256.c", "-o", binary], check=True)
        args = [] if has_next else ["--loader-only"]
        subprocess.run([binary, *args], input=payload, check=True)

    # Leave the last two pages before the stage for separate signed records.
    signed_app = app[:-2 * PAGE]
    signed = ["-DZDFU_SIGNED=1", "-DZDFU_VERIFY_ADDR=0x1009", f"-DTEST_APP_BYTES={len(signed_app)}",
              f"-DMOTA_RESIDENT_APP_SHA={pin(signed_app)}"]
    subprocess.run([*cc, *signed, TEST, SRC / "sha256.c", "-o", binary], check=True)
    subprocess.run([binary], input=install + restore + signed_app + successor, check=True)
    for address in (0xfff, 0x1008, 0x1001 + len(zephyr)):
        result = subprocess.run([*cc, "-DZDFU_SIGNED=1", f"-DZDFU_VERIFY_ADDR={address}",
                                 "-fsyntax-only", TEST], capture_output=True, text=True)
        if not result.returncode or "verifier outside pinned flash" not in result.stderr:
            raise AssertionError("bad preboot verifier address accepted")

    invalid = [
        {"MOTA_RESIDENT_BOARD": BOARD + 1},
        {"MOTA_RESIDENT_APP_SIZE": len(app) + 4},
        {"MOTA_RESIDENT_APP_SIZE": "0xfffffffcu"},
        {"MOTA_RESIDENT_APP_SIZE": 0},
        {"MOTA_RESIDENT_S140_SIZE": len(nordic) - PAGE, "ZDFU_RESTORE_SIZE": len(nordic)},
        {"MOTA_RESIDENT_ZEPHYR_SIZE": 0, "ZDFU_INSTALL_SIZE": PAGE},
        {"MOTA_RESIDENT_ZEPHYR_SIZE": 38 * PAGE, "ZDFU_INSTALL_SIZE": 39 * PAGE},
        {"MOTA_RESIDENT_ZEPHYR_SIZE": len(zephyr) - 4, "ZDFU_INSTALL_SIZE": len(install) - 4},
        {"ZDFU_INSTALL_SIZE": len(install) - PAGE},
        {"ZDFU_RESTORE_SIZE": len(restore) - PAGE},
    ]
    for case in invalid:
        overrides = [f"-D{k}={v}" for k, v in case.items()]
        result = subprocess.run([*cc, *overrides, "-fsyntax-only", TEST],
                                capture_output=True, text=True)
        guard = "Wrong ZDFU loader profile or board" if "MOTA_RESIDENT_BOARD" in case else "ZDFU geometry"
        if not result.returncode or guard not in result.stderr:
            raise AssertionError(f"{case} did not trigger {guard!r}: {result.stderr}")
    print(f"PASS {len(invalid)} rejected board, size and staging combinations")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zdfu-") as directory:
        run(Path(directory))
