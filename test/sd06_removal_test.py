"""Simulate signed and unsigned SD06 updates on removal-capable applications."""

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
    parser.add_argument("--board", action="append", choices=records(), help="restrict to these boards")
    parser.add_argument("--compress", action="store_true",
                        help="exercise the loader encoder and restore path instead of full removal")
    parser.add_argument("--application", type=Path, action="append",
                        help="test an actual standard role .bin instead of synthetic deltas (one --board)")
    args = parser.parse_args()
    if args.application and (args.compress or len(args.board or ()) != 1):
        parser.error("--application tests both operations and needs one --board without --compress")
    sys.path.insert(0, str(args.meshcore / "tools/mota"))
    import motalib
    import sd06

    targets = records()
    assert targets.keys() == sd06.BOARDS.keys()
    receiver_encoders = {"wiscore_rak4631_auto", "lilygo_techo_lite"}
    if (args.compress or args.application) and receiver_encoders.intersection(args.board or ()):
        parser.error("receiver-side encoding needs a separate fixture; specify loader-encoder boards")
    for board, target in targets.items():
        if args.board and board not in args.board:
            continue
        if args.compress and board in receiver_encoders:
            print(f"Skipping {board} (receiver-side encoder)")
            continue
        image = (args.cmake / board / "bootloader.bin").read_bytes()
        check(board, target, image, [])
        receiver, hardware, pages = sd06.BOARDS[board]
        fwid = STACKS[pages][0]
        base = (pages + 1) * 4096
        assert receiver == target, board
        version = {37: "6.1.1", 38: "7.3.0"}[pages]
        if board == "thinknode_m4":
            # check() verifies the exact zero-ID fixture, CRC and stack layout.
            # The shipping packager must continue to reject this identity.
            assert motalib.parse_bootloader_identity(image) is None
            vid, pid, name = 0, 0, "TNM4_DFU"
        else:
            identity = motalib.validate_bootloader_image(image)
            assert (fwid, base) == (identity.softdevice_fwid, identity.app_base), board
            vid, pid = divmod(identity.board_id, 65536)
            name = identity.device_name
        profile = Profile(pid, name, target - 16, board)
        print(f"Testing {board} with S140 {version}", flush=True)
        if args.application:
            roles = sd06.role_profiles()
            for app in args.application:
                ident = motalib.parse_endf_ident(app.read_bytes())
                if not ident or ident.target_id not in roles or roles[ident.target_id][1:] != (ident.hw_id, board):
                    parser.error(f"{app} is not a valid role application for {board}")
            exercise(profile, vid, pages, None, (), standard=True, applications=args.application)
            continue
        cases = [(target, hardware, None)]
        for app_id, (env, hw, family) in sd06.role_profiles().items():
            if family == board:
                flags = 48 if board in ("wiscore_rak4631_auto", "meshtracker_x1", "t1000_e") or env == sd06.TOWER_SD else 16
                marker = b"MCRFRM01" if "_sensor" in env.split("_lora_ota")[0] else b"MCTail18"
                cases.append((app_id, hw, (target, marker, flags)))
        for app_id, hw, role in cases:
            print(f"  app=0x{app_id:08X} hardware={hw}", flush=True)
            with tempfile.TemporaryDirectory() as directory:
                path = Path(directory)
                old, new = (application(app_id, hw.encode("ascii"), v, sd06.app_limit(pages),
                                        base, removable=True, role=role) for v in (1, 2))
                (path / "app1.bin").write_bytes(old)
                (path / "app2.bin").write_bytes(new)
                deltas = []
                for signed in SIGNING_CASES:
                    delta = path / f"removed-{signed}.mota"
                    delta.write_bytes(package(old, new, signed=signed, removed=not args.compress))
                    deltas.append(delta)
                exercise(profile, vid, pages, path, deltas, standard=True, compress=args.compress)


if __name__ == "__main__":
    main()
