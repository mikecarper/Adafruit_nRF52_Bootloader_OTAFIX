"""Run signed and unsigned full-removal simulations for each standard SD06 identity."""

import argparse
from pathlib import Path
import sys
import tempfile

from gp37_boards import Profile
from s140_pack_test import exercise
from sd06_matrix_test import STACKS, check, records
from upkr_delta_test import SIGNING_CASES, application, package


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cmake", type=Path, required=True, help="directory with BOARD/bootloader.bin")
    parser.add_argument("--meshcore", type=Path, required=True, help="matching MeshCore checkout")
    args = parser.parse_args()
    sys.path.insert(0, str(args.meshcore / "tools/mota"))
    import motalib
    import sd06

    targets = records()
    assert targets.keys() == sd06.BOARDS.keys()
    for board, target in targets.items():
        image = (args.cmake / board / "bootloader.bin").read_bytes()
        check(board, target, image, [])
        identity = motalib.validate_bootloader_image(image)
        receiver, hardware, pages = sd06.BOARDS[board]
        fwid = STACKS[pages][0]
        base = (pages + 1) * 4096
        assert (receiver, fwid, base) == (target, identity.softdevice_fwid, identity.app_base), board
        version = {37: "6.1.1", 38: "7.3.0"}[pages]
        vid, pid = divmod(identity.board_id, 65536)
        profile = Profile(pid, identity.device_name, target - 16, board)
        print(f"Testing {board} with S140 {version}", flush=True)
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            old, new = (application(target, hardware.encode("ascii"), v, sd06.app_limit(pages),
                                    base, removable=True) for v in (1, 2))
            (path / "app1.bin").write_bytes(old)
            (path / "app2.bin").write_bytes(new)
            deltas = []
            for signed in SIGNING_CASES:
                delta = path / f"removed-{signed}.mota"
                delta.write_bytes(package(old, new, signed=signed, removed=True))
                deltas.append(delta)
            exercise(profile, vid, pages, path, deltas, standard=True)


if __name__ == "__main__":
    main()
