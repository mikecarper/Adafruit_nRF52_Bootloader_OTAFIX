#!/usr/bin/env python3
"""Build every board with a bounded amount of parallelism."""

import argparse
import os
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

from compiler_policy import compiler_version, preferred_release, release_version, toolchain_prefix


SUCCEEDED = "\033[32msucceeded\033[0m"
FAILED = "\033[31mfailed\033[0m"
BUILD_FORMAT = "| {:32} | {:18} | {:7} | {:7} | {:7} |"
BUILD_SEPARATOR = "-" * 82
REPO_ROOT = Path(__file__).resolve().parents[1]


def packed_version(value):
    try:
        parsed = int(value, 0)
    except ValueError as error:
        raise argparse.ArgumentTypeError("expected a packed integer such as 0x02040302") from error

    channel = parsed & 0xFF
    if parsed <= 0 or parsed >= 0xFFFFFFFF or channel == 0:
        raise argparse.ArgumentTypeError("packed version and release channel must be nonzero")
    return f"0x{parsed:08X}"


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--jobs",
        type=int,
        default=max(1, os.cpu_count() or 1),
        help="number of boards to build concurrently (default: CPU count)",
    )
    parser.add_argument(
        "--make-jobs",
        type=int,
        default=1,
        help="parallel jobs inside each board build (default: 1)",
    )
    parser.add_argument(
        "--test-version",
        type=packed_version,
        help="packed test-only version for a dirty qualification tree",
    )
    parser.add_argument(
        "--recovery-allow-all-boards",
        action="store_true",
        help="build and collect separate manual cross-board recovery packages for every board",
    )
    parser.add_argument("--secure-dfu-test", action="store_true",
                        help="use the separate dual-BLE qualification build directory and test profile")
    parser.add_argument("--exclude-board", action="append", default=[],
                        choices=sorted(path.name for path in (REPO_ROOT / "src/boards").iterdir()
                                       if path.is_dir()),
                        help="explicitly omit a board (repeatable); report the omission")
    parser.add_argument("--compiler-release", choices=("14.2.Rel1", "15.3.Rel1"),
                        help="override per-board release selection for compiler qualification")
    parser.add_argument(
        "--keep-build",
        action="store_true",
        help="keep existing per-board build directories",
    )
    parser.add_argument(
        "--build-root",
        type=Path,
        default=None,
        help="per-board build root, relative to the repository by default",
    )
    args = parser.parse_args()
    if args.jobs < 1 or args.make_jobs < 1:
        parser.error("--jobs and --make-jobs must be positive")
    if args.secure_dfu_test and (args.test_version is None or args.recovery_allow_all_boards):
        parser.error("--secure-dfu-test requires --test-version and cannot be a recovery build")
    if args.build_root is None:
        args.build_root = Path("_build-recovery-allow-all" if args.recovery_allow_all_boards else
                               "_build-secure-dfu" if args.secure_dfu_test else "_build")
    return args


def require_toolchains(boards, override=None):
    """Resolve every selected release before any build directory is removed."""
    selected = {}
    resolved = {}
    for board in boards:
        release = override or preferred_release(board)
        if board == "wiscore_rak4631_auto" and release_version(release) < (15, 3):
            raise RuntimeError("wiscore_rak4631_auto requires Arm GNU 15.3.Rel1 or newer")
        if release not in resolved:
            prefix = toolchain_prefix(board, release)
            size_tool = shutil.which(prefix + "size")
            if size_tool is None:
                raise RuntimeError(f"Arm GNU {release} size tool is missing: {prefix}size")
            resolved[release] = (prefix, size_tool, compiler_version(prefix + "gcc")[1])
        selected[board] = resolved[release]
    return selected


def image_sizes(size_tool, image, *, packed=False):
    if packed:
        # GNU size counts the erased padding in .packed_image as initialized
        # data and misses the executable code expanded into SRAM at reset.
        from elftools.elf.elffile import ELFFile
        with image.open("rb") as stream:
            elf = ELFFile(stream)
            record = elf.get_section_by_name(".packed_image")
            if record is not None:
                boot = elf.get_section_by_name(".flash_entry")["sh_addr"]
                _, compressed_size = struct.unpack_from("<IH", record.data())
                if not 0 < compressed_size <= record["sh_size"] - 6:
                    raise ValueError("invalid compressed length in bootloader ELF")
                used_flash = record["sh_addr"] - boot + 6 + compressed_size
                ram_sections = (".ram_code", ".data", ".bss", ".heap", ".stack_dummy",
                                ".noinit", ".mota_arena")
                used_ram = sum(section["sh_size"] for section in elf.iter_sections()
                               if section.name in ram_sections)
                return used_flash, used_ram
    result = subprocess.run(
        [size_tool, str(image)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    fields = result.stdout.splitlines()[1].split()
    text_size, data_size, bss_size = (int(value) for value in fields[:3])
    return text_size + data_size, data_size + bss_size


def build_board(board, make_jobs, test_version, size_tool, build_root, recovery_allow_all_boards=False,
                secure_dfu_test=False, compiler_prefix=None):
    board_build = build_root / f"build-{board}"
    make_args = [f"BOARD={board}", f"BUILD={board_build}", f"PYTHON={sys.executable}"]
    if compiler_prefix is not None:
        make_args.append(f"CROSS_COMPILE={compiler_prefix}")
    # Explicit zero prevents a local Makefile.user/environment setting from
    # turning an ordinary all-board build into an unlabelled recovery run.
    make_args.append(f"RECOVERY_ALLOW_ALL_BOARDS={int(recovery_allow_all_boards)}")
    if secure_dfu_test:
        make_args.append("SECURE_DFU_TEST=1")
    if recovery_allow_all_boards:
        make_args.append(f"BIN={REPO_ROOT / '_bin' / 'recovery-allow-all' / board}")
    if test_version is not None:
        make_args.extend(
            [
                "MOTA_BOOTLOADER_TEST_BUILD=1",
                f"MOTA_BOOTLOADER_VERSION_TEST_OVERRIDE={test_version}",
            ]
        )
    command = ["make", f"-j{make_jobs}", *make_args, "all"]
    if recovery_allow_all_boards:
        command.append("copy-artifact")

    start_time = time.monotonic()
    result = subprocess.run(
        command,
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    duration = time.monotonic() - start_time

    if result.returncode != 0:
        return board, False, duration, "-", "-", result.stdout

    name_result = subprocess.run(
        ["make", "--silent", *make_args, "print-OTAFIX_PACKED_CODE", "print-OUT_NAME"],
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    prefix = "OUT_NAME = "
    output_names = [
        line[len(prefix) :]
        for line in name_result.stdout.splitlines()
        if line.startswith(prefix)
    ]
    if name_result.returncode != 0 or len(output_names) != 1:
        detail = f"could not resolve current output name\n{name_result.stdout}{result.stdout}"
        return board, False, duration, "-", "-", detail

    image = board_build / f"{output_names[0]}.out"
    if not image.is_file():
        detail = f"expected current output {image}\n{result.stdout}"
        return board, False, duration, "-", "-", detail

    try:
        if "OTAFIX_PACKED_CODE = 1" in name_result.stdout.splitlines():
            flash_size, sram_size = image_sizes(size_tool, image, packed=True)
        else:
            flash_size, sram_size = image_sizes(size_tool, image)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        return board, False, duration, "-", "-", f"size failed: {error}\n{result.stdout}"

    return board, True, duration, flash_size, sram_size, ""


def main():
    args = parse_args()
    boards = sorted(entry.name for entry in (REPO_ROOT / "src" / "boards").iterdir()
                    if entry.is_dir() and entry.name not in args.exclude_board)
    if not boards:
        print("error: no boards selected", file=sys.stderr)
        return 2
    try:
        # Fail before clearing any build directory or launching board jobs.
        toolchains = require_toolchains(boards, args.compiler_release)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    build_root = args.build_root
    if not build_root.is_absolute():
        build_root = REPO_ROOT / build_root
    build_root = build_root.resolve()
    if build_root == REPO_ROOT or build_root == Path(build_root.anchor):
        print(f"error: refusing unsafe build root {build_root}", file=sys.stderr)
        return 2
    if not args.keep_build:
        try:
            relative_build_root = build_root.relative_to(REPO_ROOT)
        except ValueError:
            print(
                f"error: --build-root outside the repository requires --keep-build: {build_root}",
                file=sys.stderr,
            )
            return 2
        if not relative_build_root.parts[0].startswith("_build"):
            print(
                f"error: refusing to clear non-build directory {build_root}",
                file=sys.stderr,
            )
            return 2
        shutil.rmtree(build_root, ignore_errors=True)

    worker_count = min(args.jobs, len(boards))

    print(f"Board-qualified Arm GNU toolchains; {worker_count} board workers")
    for board in boards:
        print(f"{board}: GCC {toolchains[board][2]}")
    for board in sorted(set(args.exclude_board)):
        print(f"Explicitly excluded board: {board}")
    if args.recovery_allow_all_boards:
        print("RECOVERY ONLY: manual bootloader board-identity checks are disabled.")
        print("Packages: _bin/recovery-allow-all/<board>/; restore a normal bootloader after recovery.")
    if args.test_version is not None:
        print(f"Qualification build version: {args.test_version} (test-only)")
    print(BUILD_SEPARATOR)
    print(BUILD_FORMAT.format("Board", "\033[39mResult\033[0m", "Time", "Flash", "SRAM"))
    print(BUILD_SEPARATOR)

    started = time.monotonic()
    results = []
    with ThreadPoolExecutor(max_workers=worker_count) as executor:
        futures = {
            executor.submit(
                build_board,
                board,
                args.make_jobs,
                args.test_version,
                toolchains[board][1],
                build_root,
                args.recovery_allow_all_boards,
                args.secure_dfu_test,
                toolchains[board][0],
            ): board
            for board in boards
        }
        for future in as_completed(futures):
            result = future.result()
            results.append(result)
            board, succeeded, duration, flash_size, sram_size, detail = result
            print(
                BUILD_FORMAT.format(
                    board,
                    SUCCEEDED if succeeded else FAILED,
                    f"{duration:.2f}s",
                    flash_size,
                    sram_size,
                ),
                flush=True,
            )
            if detail:
                print(detail, flush=True)

    success_count = sum(1 for result in results if result[1])
    fail_count = len(boards) - success_count
    duration = time.monotonic() - started
    print(BUILD_SEPARATOR)
    print(
        f"Build Summary: {success_count} {SUCCEEDED}, {fail_count} {FAILED} "
        f"and took {duration:.2f}s"
    )
    print(BUILD_SEPARATOR)
    return 1 if fail_count else 0


if __name__ == "__main__":
    sys.exit(main())
