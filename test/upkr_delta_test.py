"""Exercise signed and unsigned codec 3 deltas with S140 intact and packed.

Use literal detools segments so no external diff tool or firmware is needed.
"""

from functools import lru_cache
from hashlib import sha256
from pathlib import Path
import os
import shutil
import struct
import subprocess
import sys
import tempfile

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

from gp37_boards import BOARDS
from rak_sd_store_test import BASE as RAK_BASE, SD as RAK_SD


ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == "nt"
EXE = ".exe" if WINDOWS else ""
SIGNING_CASES = (False, True)
# WinLibs MinGW does not ship the ASan and UBSan runtimes.
SANITIZERS = [] if WINDOWS else ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]


def host_compiler():
    override = os.environ.get("CC")
    compiler = shutil.which(override or "cc")
    if not compiler and WINDOWS and not override:
        compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        raise SystemExit(f"Host C compiler {override or 'cc'!r} unavailable. "
                         "Set CC to the path of a native GCC or Clang executable.")
    return compiler


@lru_cache(maxsize=1)
def encoder():
    local = ROOT / "_build" / "host-tools" / "bin" / "upkr.exe"
    if WINDOWS and local.is_file():
        return str(local)
    path = shutil.which("upkr")
    if not path:
        raise SystemExit("Missing Upkr host encoder. See tools/requirements-packed.txt for the pinned revision.")
    return path


def number(value, first=6):
    out = bytearray()
    while value >= 1 << first:
        out.append((value & ((1 << first) - 1)) | 128)
        value >>= first
        first = 7
    out.append(value)
    return bytes(out)


def application(target, hw, version, size=712704, app_base=0x26000, removable=False, role=None):
    layout = struct.pack("<8sBBHIII", b"mOTALay1", 1, 16, 24, app_base, 0xED000, 0xED000)
    body = (b"MCRFSD37 MCRFPK06" + bytes([version]) * size)[:size - 80] + layout
    if role:
        recovery, marker, flags = role
        layout = struct.pack("<8sBBHIII", b"mOTALay1", 1, flags, 24, app_base, 0xED000, 0xED000)
        body = body[:-40] + struct.pack("<II8s", recovery, target, marker) + layout
    elif removable:
        body = body[:-32] + b"MCRFRM01" + layout
    return body + struct.pack("<4sI8sII32s", b"EndF", len(body), sha256(body).digest()[:8], version, target, hw)


def package(base, image, *, signed=True, compact=False, bad_last=False, removed=False):
    assert len(image) % 4096 == 0 and len(base) == len(image)
    geometry = b"\x12" + b"".join(map(number, (len(base) + 8192, 4096, 8192, len(base), len(image))))
    segments = b"".join(b"\0\0" + number(4096) + image[i:i+4096] + b"\0" for i in range(0, len(image), 4096))
    body = b"\0" + number(len(segments), 7) + segments
    payload = bytearray(geometry + struct.pack("<I", len(body)))
    # Use verbatim frames through the retained and loaned regions. Switch
    # to Upkr near the end. The larger case crosses all borrowed S140 pages.
    cache = {}
    for i in range(0, len(body), 4096):
        chunk = body[i:i+4096]
        if compact or i >= (85 if removed else 56) * 4096:
            if chunk not in cache:
                cache[chunk] = subprocess.check_output([encoder(), "--nrf52", "-4"], input=chunk,
                                                       stderr=subprocess.DEVNULL)
            if len(cache[chunk]) < len(chunk):
                chunk = cache[chunk]
        size = 0 if bad_last and i + 4096 >= len(body) else len(chunk)
        payload.extend(struct.pack("<H", size) + chunk)
    leaves = [sha256(payload[i:i+2048]).digest()[:4] for i in range(0, len(payload), 2048)]
    level = leaves
    while len(level) > 1:
        level = [sha256(level[i] + level[i+1]).digest()[:4] if i+1 < len(level) else level[i]
                 for i in range(0, len(level), 2)]
    key = Ed25519PrivateKey.generate() if signed else None
    signer = key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw) if key else bytes(32)
    version, target = struct.unpack("<II", image[-40:-32])
    manifest = (struct.pack("<BBBIIIIB", 2, 2 if signed else 0, 0x12, target, version,
                            len(image), len(payload), 11) + level[0] + sha256(image).digest() + b"\x03" +
                image[-32:] + base[-48:-40] + signer)
    signature = key.sign(manifest) if key else bytes(64)
    rest = manifest + signature + b"\xff" * 4 + b"".join(leaves) + payload + b"vk496"
    assert len(body) > len(image)
    if compact:
        assert len(rest) + 8 <= 4096
    elif removed:
        assert 336 * 1024 < len(rest) + 8 < 344 * 1024
    else:
        assert 224 * 1024 < len(rest) + 8 < 244 * 1024
    container = b"mOTA" + struct.pack("<I", len(rest) + 8) + rest
    if key:
        # Check the serialized manifest against the test key before simulating approval.
        key.public_key().verify(container[137:201], container[8:137])
    return container


def external(path, base, image, compiler):
    # Model the receiver approval with the SD and QSPI harnesses. Even a
    # correctly signed, authenticated container can have an invalid frame.
    root = Path(__file__).resolve().parent
    cases = []
    for signed in SIGNING_CASES:
        for malformed in (False, True):
            name = path / f"external-{signed}-{malformed}.mota"
            name.write_bytes(package(base, image, signed=signed, bad_last=malformed))
            cases.append((name, ["--reject"] if malformed else []))
    # RAK3401 Auto also accepts ordinary receivers without an S140 loan.
    standard = ["-DMOTA_RAK_AUTO_STORE", "-DMOTA_INTERNAL_BOOTLOADER_UPDATE",
                "-DMOTA_RAM_ARENA_SIZE=65536", "-DMOTA_RESIDENT_BUILD_BOARD=0x5A340110",
                "-DUSB_DESC_VID=0x239A", "-DUSB_DESC_UF2_PID=0x0029", '-DDEVICE_NAME="3401_DFU"',
                "-include", "../src/ota_standard_pack.h", "../src/usb/uf2/bootloader_image.c"]
    for flag, extra in (("MOTA_SD_CARD", []), ("MOTA_QSPI_FLASH", []), ("MOTA_QSPI_FLASH", standard)):
        binary = path / (flag + EXE)
        subprocess.run([
            compiler, "-std=c11", "-O1", "-g", *SANITIZERS,
            "-DDETOOLS_CONFIG_IN_PLACE_RESUME=0", "-DOTA_DELTA_HOST_TEST",
            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", *extra,
            "-DMOTA_UPKR_DELTA", "-D" + flag, "-I../src", "-I../src/detools", "sd_apply_test.c",
            "../src/detools/detools.c", "../src/sha256.c", "../src/packed_upkr.c", "-o", binary,
        ], cwd=root, check=True)
        if not extra and not WINDOWS:
            subprocess.run([binary], cwd=root, check=True)  # ordinary full and codec 2
        for name, args in cases:
            subprocess.run([binary, path / "app1.bin", name, path / "app2.bin", *args], check=True)


def adaptive(path, compiler):
    # A smaller app leaves enough room for the same package to be tested
    # on internal flash as well as SD, RAK15001, QSPI and header W25.
    root = Path(__file__).resolve().parent
    base, image = (application(0x10460123, b"RAK4631", v, 64 * 4096) for v in (1, 2))
    vectors = path / "vectors"
    vectors.mkdir()
    (vectors / "base.img").write_bytes(base)
    (vectors / "new.img").write_bytes(image)
    binary = path / ("adaptive" + EXE)
    subprocess.run([
        compiler, "-std=c11", "-O1", "-g", *SANITIZERS,
        *RAK_BASE, *RAK_SD, "-DMOTA_UPKR_DELTA", "-DMOTA_ROLLBACK_HOST_TEST",
        "-I../src", "-I../src/detools", "rak_sd_apply_test.c", "../src/detools/detools.c",
        "../src/sha256.c", "../src/packed_upkr.c", "../src/usb/uf2/bootloader_image.c", "-o", binary,
    ], cwd=root, check=True)
    for signed in SIGNING_CASES:
        (vectors / "delta.mota").write_bytes(package(base, image, signed=signed))
        for scenario in (0, 2, 3, 4, 5, 10):
            subprocess.run([binary, str(scenario)], cwd=path, check=True)


def main():
    compiler = host_compiler()
    packer = encoder()
    if WINDOWS:
        print(f"Native Windows Upkr tests\nCompiler: {compiler}\nEncoder: {packer}", flush=True)
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory)
        adaptive(path, compiler)
        base, image = (application(0x10420123, b"RAK_3401", v) for v in (1, 2))
        (path / "app1.bin").write_bytes(base)
        (path / "app2.bin").write_bytes(image)
        external(path, base, image, compiler)
        for board, hw in (("rak3401", b"RAK_3401"), ("t096", b"Heltec_t096"), ("t1000", b"t1000e")):
            v7 = board == "t1000"
            target = 0x5A100020 if v7 else BOARDS[board].target + 16
            size, app_base = (688 * 1024, 0x27000) if v7 else (696 * 1024, 0x26000)
            for removed in (False, True):
                base, image = (application(target, hw, v, size, app_base, removed) for v in (1, 2))
                (path / "app1.bin").write_bytes(base)
                (path / "app2.bin").write_bytes(image)
                deltas = []
                for signed in SIGNING_CASES:
                    for compact in ((False,) if removed else (True, False)):
                        delta = path / f"sd06-{signed}-{compact}.mota"
                        delta.write_bytes(package(base, image, signed=signed, compact=compact, removed=removed))
                        deltas.extend(["--delta", delta])
                print(f"Checking S140 on {board}, removed={removed}", flush=True)
                subprocess.run([sys.executable, str(Path(__file__).with_name("s140_pack_test.py")),
                                "--standard", "--board", board, "--pack", path, *deltas],
                               env={**os.environ, "CC": compiler}, check=True)


if __name__ == "__main__":
    main()
