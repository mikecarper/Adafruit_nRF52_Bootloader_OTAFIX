"""Every curated board's Secure package identity and SoftDevice layout agree."""
import ctypes
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import os
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from secure_dfu_target import hardware_version, target
from generate_secure_dfu_test import init_packet
from otafix_secure_ble_dfu_test import package


class Targets(unittest.TestCase):
    def test_all_boards_unique_and_softdevice_builds_agree(self):
        ids = set()
        for folder in sorted((ROOT/'src/boards').iterdir()):
            if not (folder/'board.cmake').exists():
                continue
            with self.subTest(board=folder.name):
                profile = target(folder.name)
                self.assertNotIn(profile['hw_version'], ids)
                ids.add(profile['hw_version'])
                self.assertNotIn(profile['hw_version'], (0, 0xFFFFFFFF))
                mk = (folder/'board.mk').read_text()
                make_sd = re.search(r'SD_VERSION\s*=\s*([\d.]+)', mk)
                expected = (0x27000, 0x0123) if make_sd and make_sd[1] == '7.3.0' else (0x26000, 0xB6)
                self.assertEqual((profile['app_base'], profile['fwid']), expected)
                image = struct.pack('<II', 0x20030000, profile['app_base']+9)+bytes(248)
                self.assertTrue(init_packet(image, **profile))
                wrong = struct.pack('<II', 0x20030000, 0x1001)+bytes(248)
                with self.assertRaises(ValueError):
                    init_packet(wrong, **profile)
        board_count = sum((path / "board.cmake").is_file() for path in (ROOT / "src/boards").iterdir())
        self.assertEqual(len(ids), board_count)
        self.assertEqual(hardware_version('wiscore_rak3401'), 0x3401)

    def test_invalid_board_refused(self):
        for board in ('../wiscore_rak3401', '', 'unknown', '/tmp'):
            with self.assertRaises(ValueError):
                hardware_version(board)

    def test_package_cli_roundtrip_store_and_wrong_board(self):
        with tempfile.TemporaryDirectory() as tmp:
            for board in ('wiscore_rak3401', 'wiscore_rak4631_auto', 'heltec_t096', 'xiao_nrf52840_ble'):
                profile = target(board)
                image = struct.pack('<II', 0x20030000, profile['app_base']+9)+bytes(248)
                binary, archive = Path(tmp)/(board+'.bin'), Path(tmp)/(board+'.zip')
                binary.write_bytes(image)
                result = subprocess.run([sys.executable, str(ROOT/'tools/generate_secure_dfu_test.py'),
                                         '--board', board, '--application', str(binary), '--output', str(archive)],
                                        text=True, capture_output=True, check=True)
                metadata = json.loads(result.stdout)
                self.assertEqual(metadata['board'], board)
                self.assertEqual(package(archive, metadata['zip_sha256'], board),
                                 (image, init_packet(image, **profile)))
                with zipfile.ZipFile(archive) as z:
                    self.assertTrue(all(i.compress_type == zipfile.ZIP_STORED for i in z.infolist()))
                with self.assertRaises(ValueError):
                    package(archive, metadata['zip_sha256'], 'heltec_t114')

    def test_signed_rak_package_requires_exact_board_image_and_public_key(self):
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import ec

        board = 'wiscore_rak4631_auto'
        profile = target(board)
        image = struct.pack('<II', 0x20030000, profile['app_base'] + 9) + bytes(248)
        key = ec.generate_private_key(ec.SECP256R1())
        dat = init_packet(image, **profile, signing_key=key)
        valid_key = key.public_key()
        other_key = ec.generate_private_key(ec.SECP256R1()).public_key()
        other_curve = ec.generate_private_key(ec.SECP384R1()).public_key()
        manifest = {'manifest': {'application': {'bin_file': 'application.bin', 'dat_file': 'application.dat'}}}
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / 'signed.zip'
            pem = Path(tmp) / 'public.pem'
            for label, firmware, metadata, selected_board, public in (
                ('valid', image, dat, board, valid_key),
                ('wrong board', image, dat, 'wiscore_rak4631_board', valid_key),
                ('changed application', image[:-1] + b'\x01', dat, board, valid_key),
                ('invalid signature', image, dat[:-1] + bytes([dat[-1] ^ 1]), board, valid_key),
                ('trailing metadata', image, dat + b'\x00', board, valid_key),
                ('unsigned', image, init_packet(image, **profile), board, valid_key),
                ('wrong public key', image, dat, board, other_key),
                ('wrong curve', image, dat, board, other_curve),
            ):
                with self.subTest(label=label):
                    pem.write_bytes(public.public_bytes(serialization.Encoding.PEM,
                                                        serialization.PublicFormat.SubjectPublicKeyInfo))
                    with zipfile.ZipFile(archive, 'w') as z:
                        z.writestr('application.bin', firmware)
                        z.writestr('application.dat', metadata)
                        z.writestr('manifest.json', json.dumps(manifest))
                    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
                    if label == 'valid':
                        self.assertEqual(package(archive, digest, selected_board, public_key=pem), (image, dat))
                        with self.assertRaises(ValueError):
                            package(archive, digest, selected_board)
                    else:
                        with self.assertRaises(ValueError):
                            package(archive, digest, selected_board, public_key=pem)

    def test_build_rejects_non_test_or_unsupported_profiles(self):
        missing_key = 'Signed DFU verification requires both SIGNED_FW_QX and SIGNED_FW_QY'
        with tempfile.TemporaryDirectory() as tmp:
            for label, flags, message in (
                ('no-version', [], 'SECURE_DFU_TEST requires single-bank'),
                ('no-key', ['-DSIGNED_FW=ON'], missing_key),
                ('signed-uf2-no-key', ['-DSIGNED_FW=ON', '-DFORCE_UF2=ON'], missing_key),
                ('mixed-missing-y', ['-DSIGNED_FW_QX=1'], missing_key),
                ('dualbank', ['-DDUALBANK_FW=ON'], 'SECURE_DFU_TEST requires single-bank'),
                ('recovery', ['-DRECOVERY_ALLOW_ALL_BOARDS=ON'], 'SECURE_DFU_TEST requires single-bank'),
            ):
                options = [] if label == 'no-version' else [
                    '-DMOTA_BOOTLOADER_TEST_BUILD=ON', '-DMOTA_BOOTLOADER_VERSION_TEST_OVERRIDE=0x02040709']
                result = subprocess.run(['cmake', '-S', str(ROOT), '-B', str(Path(tmp)/label),
                                         '-DBOARD=heltec_t096', '-DSECURE_DFU_TEST=ON', *options, *flags],
                                        text=True, capture_output=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(message, result.stdout+result.stderr)

    def test_real_parser_accepts_own_board_and_rejects_other_board(self):
        # High-bit 32-bit hardware IDs and both SoftDevice generations run through
        # the actual C parser, not a second Python implementation.
        with tempfile.TemporaryDirectory() as tmp:
            for board in ('heltec_t096', 'heltec_t114', 'xiao_nrf52840_ble'):
                profile = target(board)
                libpath = Path(tmp)/(board+('.dll' if os.name == 'nt' else '.so'))
                subprocess.run([os.environ.get('CC','gcc'), '-std=c11', '-shared', '-fPIC', '-O2',
                                '-DSECURE_DFU_HW_VERSION='+str(profile['hw_version']), '-I'+str(ROOT/'src'),
                                str(ROOT/'src/secure_dfu.c'), str(ROOT/'src/sha256.c'), str(ROOT/'src/usb/uf2/bootloader_image.c'),
                                str(ROOT/'test/secure_dfu_host.c'), '-o', str(libpath)], check=True)
                lib = ctypes.CDLL(str(libpath))
                parse = lib.secure_dfu_parse_command
                parse.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_uint16, ctypes.c_void_p]
                parse.restype = ctypes.c_bool
                capacity = 0xF4000 - profile['app_base']
                image = struct.pack('<II', 0x20030000, profile['app_base']+9) + bytes(capacity - 8)
                dat = init_packet(image, **profile)
                output = ctypes.create_string_buffer(40)
                self.assertTrue(parse(dat, len(dat), capacity, profile['fwid'], output))
                self.assertFalse(parse(dat, len(dat), capacity - 4, profile['fwid'], output))
                with self.assertRaisesRegex(ValueError, 'application length'):
                    init_packet(image + bytes(4), **profile)
                other = init_packet(image, **{**profile,'hw_version':0x3401})
                self.assertFalse(parse(other, len(other), capacity, profile['fwid'], output))
                self.assertFalse(parse(dat, len(dat), capacity, profile['fwid'] ^ 1, output))
                # Overlong fixed envelope tag is noncanonical and must not pass.
                bad = b'\x8a\x00'+dat[1:]
                self.assertFalse(parse(bad, len(bad), capacity, profile['fwid'], output))
                if os.name == 'nt':
                    import _ctypes
                    _ctypes.FreeLibrary(lib._handle)


if __name__ == '__main__':
    unittest.main(verbosity=2)
