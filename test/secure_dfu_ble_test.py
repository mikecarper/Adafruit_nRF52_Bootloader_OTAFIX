#!/usr/bin/env python3
"""Execute the production BLE adapter with real SDK event types and mocked hardware."""
import ctypes
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from generate_secure_dfu_test import init_packet, message, scalar, varint
from secure_dfu_target import hardware_version, target


def signed_receiver_flags(key):
    public = key.public_key().public_numbers()
    flags = ['-DSIGNED_FW', '-Wno-implicit-function-declaration']
    for axis, value in [('X', public.x), ('Y', public.y)]:
        flags.append(f'-DSIGNED_FW_Q{axis}=' + ','.join(map(str, value.to_bytes(32, 'big'))))
    tinycrypt = ROOT / 'lib/tinycrypt/lib'
    return [*flags, '-I' + str(tinycrypt/'include'), '-I' + str(ROOT/'lib/sdk/components/libraries/crc16'),
            str(ROOT/'src/dfu_init.c'),
            *(str(tinycrypt/'source'/name) for name in ('ecc.c', 'ecc_dsa.c', 'utils.c'))]


class BleReceiver(unittest.TestCase):
    board = 'wiscore_rak3401'
    flash_bytes = 10000
    signing_key = None

    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='otafix-secure-ble-')
        cls.addClassCleanup(cls.temp.cleanup)
        library = Path(cls.temp.name) / ('ble.dll' if os.name == 'nt' else 'ble.so')
        includes = ['test/secure_dfu_ble_stubs', 'src',
                    'lib/sdk11/components/ble/ble_services/ble_dfu',
                    'lib/sdk11/components/ble/common',
                    'lib/sdk11/components/libraries/bootloader_dfu',
                    'lib/sdk/components/libraries/util', 'lib/nrfx/mdk', 'src/cmsis/include',
                    'lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include',
                    'lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include/nrf52']
        sanitizers = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-O1', '-g'] \
            if os.environ.get('SECURE_DFU_TEST_SANITIZE') == '1' else []
        flags = signed_receiver_flags(cls.signing_key) if cls.signing_key is not None else []
        sources = ['test/secure_dfu_ble_host.c', 'src/secure_dfu.c', 'src/sha256.c', 'src/usb/uf2/bootloader_image.c']
        subprocess.run([os.environ.get('CC', 'gcc'), '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                        '-Wno-pointer-to-int-cast', '-Wno-unused-variable',
                        '-DNRF52840_XXAA', '-DS140', '-DSVCALL_AS_NORMAL_FUNCTION', '-DMOTA_BOOTLOADER_VERSION=0x02041001',
                        f'-DSECURE_DFU_HW_VERSION={hardware_version(cls.board)}u',
                        f'-DTEST_APP_BASE={target(cls.board)["app_base"]}u', f'-DTEST_BLE_FLASH_BYTES={cls.flash_bytes}u', *flags,
                        '-DDFU_APP_DATA_RESERVED=0xA000', *sanitizers, '-shared', '-fPIC',
                        *['-I' + str(ROOT / path) for path in includes],
                        *[str(ROOT / path) for path in sources], '-o', str(library)], check=True)
        cls.lib = ctypes.CDLL(str(library))
        if os.name == 'nt':
            import _ctypes
            cls.addClassCleanup(lambda: _ctypes.FreeLibrary(cls.lib._handle))
        cls.lib.test_ble_write.argtypes = [ctypes.c_uint16, ctypes.c_void_p, ctypes.c_size_t]
        cls.lib.test_ble_receipt.argtypes = [ctypes.c_void_p]
        cls.lib.test_ble_receipt.restype = ctypes.c_size_t
        cls.lib.test_ble_flash.restype = ctypes.c_void_p
        for name in ('test_ble_connection', 'test_ble_stall_flash'):
            getattr(cls.lib, name).argtypes = [ctypes.c_bool]
        for name in ('test_ble_failed', 'test_ble_completed', 'bootloader_dfu_app_update_complete', 'secure_dfu_ble_waiting_for_receipt'):
            getattr(cls.lib, name).restype = ctypes.c_bool
        cls.lib.test_ble_flash_pending.restype = ctypes.c_bool
        cls.lib.test_ble_flash_claimed.restype = ctypes.c_bool
        cls.lib.secure_dfu_ble_claim_legacy.restype = ctypes.c_bool
        cls.lib.secure_dfu_ble_has_session.restype = ctypes.c_bool
        cls.lib.test_ble_monotonic.restype = ctypes.c_uint32
        cls.lib.test_ble_set_monotonic.argtypes = [ctypes.c_uint32]
        cls.lib.test_ble_flash_timing.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_bool]

    def write(self, handle, data, deliver=True):
        self.lib.test_ble_write(handle, data, len(data))
        self.assertEqual(self.lib.test_ble_fault(), 0)
        out = ctypes.create_string_buffer(15)
        n = self.lib.test_ble_receipt(out)
        if n and deliver:
            self.lib.test_ble_tx_complete(self.lib.test_ble_tx_pending())
        self.assertEqual(self.lib.test_ble_fault(), 0)
        return out.raw[:n]


class SecureDfuBleTest(BleReceiver):
    flash_bytes = 40960

    def setUp(self):
        self.lib.test_ble_reset()
        self.image = struct.pack('<II', 0x20030000, 0x26009) + bytes(i % 251 for i in range(8696))
        self.dat = init_packet(self.image)
        self.connect()

    def connect(self):
        self.lib.test_ble_hvx_error(0)
        self.lib.test_ble_disconnect_on_flash(0)
        self.lib.test_ble_connection(True)
        self.write(3, b'\x01\x00')

    def control(self, data, status=1, deliver=True):
        response = self.write(2, data, deliver)
        self.assertEqual(response[:3], bytes((0x60, data[0], status)))
        return response[3:]

    def test_recovery_query_and_acknowledged_boot_only_while_idle(self):
        self.assertEqual(self.control(b'\xd2'), bytes((1, 21, 1)) + bytes(9))
        for bad in (b'\xd2\x00', b'\xd3', b'\xd3\x01\x03\xa5', b'\xd3\x01\x00\x00'):
            self.control(bad, 3)
        self.control(b'\xd3\x01\x01\xa5', 8)
        self.control(b'\xd3\x01\x02\xa5', deliver=False)
        self.assertEqual(self.lib.test_ble_target(), 0)
        self.assertEqual(self.write(2, b'\x06\x01'), b'')
        self.lib.test_ble_tx_complete(1)
        self.assertEqual(self.lib.test_ble_target(), 3)
        self.assertEqual(self.lib.test_ble_begins(), 0)

    def test_image_info_only_scans_while_idle_and_does_not_claim_transport(self):
        self.control(b'\xd6\x00', 3)
        self.assertEqual(self.control(b'\xd6'), struct.pack('<BBBBII', 1, 9, 0, 0, 448, 0xdb030201))
        self.assertFalse(self.lib.secure_dfu_ble_link_used())
        self.assertEqual(self.lib.test_ble_activity(), 0)
        self.assertTrue(self.lib.secure_dfu_ble_claim_legacy())
        self.lib.test_ble_connection(False)
        self.connect()
        self.begin()
        self.create(2, 4096)
        self.write(4, self.image[:80])
        before = self.select(2)
        activity = self.lib.test_ble_activity()
        self.assertEqual(self.control(b'\xd6', 8), b'')
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.control(b'\xd6', 8), b'')
        self.assertEqual(self.select(2), before)
        self.assertEqual(self.lib.test_ble_activity(), activity)
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.assertEqual(self.lib.test_ble_writes(), 0)

    def test_lost_boot_receipt_and_partial_upload_do_not_boot(self):
        self.control(b'\xd3\x01\x00\xa5', deliver=False)
        self.lib.test_ble_connection(False)
        self.connect()
        self.control(b'\xd2')
        self.begin()
        self.control(b'\xd3\x01\x00\xa5', 8)
        self.lib.test_ble_connection(False)
        self.connect()
        self.control(b'\xd3\x01\x00\xa5', 8)
        self.assertEqual(self.lib.test_ble_target(), 0)

    def test_cancel_only_reconnected_unwritten_session_after_receipt(self):
        cancel = b'\xd5\x01\x00\xa5'
        self.control(cancel, 8)
        self.begin()
        self.stage(0, 4096)
        self.control(cancel, 8)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.control(b'\xd4')[11], 1)
        self.lib.test_ble_cancel_permitted(False)
        self.control(cancel, 8)
        self.lib.test_ble_cancel_permitted(True)
        for bad in (b'\xd5', b'\xd5\x01\x01\xa5', b'\xd5\x01\x00\x00', b'\xd4\x00'):
            self.control(bad, 3)
        self.control(cancel, deliver=False)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.lib.test_ble_target(), 0)
        self.assertEqual(self.select(2)[1:], (4096, zlib.crc32(self.image[:4096])))
        self.control(cancel, 8)  # a sender resumed
        self.lib.test_ble_connection(False)
        self.connect()
        self.control(cancel, deliver=False)
        self.lib.test_ble_cancel_permitted(False)
        self.lib.test_ble_tx_complete(1)  # recheck storage and application
        self.assertEqual(self.lib.test_ble_target(), 0)
        self.lib.test_ble_cancel_permitted(True)
        self.control(cancel)
        self.assertEqual(self.lib.test_ble_target(), 1)
        self.assertFalse(self.lib.secure_dfu_ble_has_session())
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.assertEqual(self.lib.test_ble_writes(), 0)
        self.assertEqual(self.control(b'\xd4')[8:], bytes((5, 0, 0, 0)))

    def test_low_power_before_first_execute_keeps_ram_session_cancellable(self):
        before = ctypes.string_at(self.lib.test_ble_flash(), self.flash_bytes)
        self.begin()
        self.stage(0, 4096)
        self.lib.test_ble_power_warning()
        self.control(b'\x04', 8)
        self.assertFalse(self.lib.test_ble_failed())
        self.assertFalse(self.lib.test_ble_flash_claimed())
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.assertEqual(self.lib.test_ble_writes(), 0)
        self.assertEqual(ctypes.string_at(self.lib.test_ble_flash(), self.flash_bytes), before)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.control(b'\xd2')[1:3], bytes((16, 4)))  # Secure, low, no idle targets
        self.control(b'\xd3\x01\x00\xa5', 8)
        self.assertEqual(self.control(b'\xd4')[11], 1)
        self.control(b'\xd5\x01\x00\xa5')
        self.assertEqual(self.lib.test_ble_target(), 1)
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.assertFalse(self.lib.secure_dfu_ble_has_session())

    def test_power_warning_persists_across_reconnect_until_reset(self):
        self.begin()
        self.stage(0, 4096)
        self.lib.test_ble_power_warning()
        self.control(b'\x04', 8)
        self.resume(4096)
        self.control(b'\x04', 8)
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.assertEqual(self.lib.test_ble_writes(), 0)
        self.lib.test_ble_reset()
        self.connect()
        self.assertEqual(self.control(b'\xd2')[1:3], bytes((21, 1)))  # idle, normal power
        self.assertEqual(self.control(b'\xd4')[11], 0)
        self.assertEqual(self.select(2)[1:], (0, 0))
        self.begin()
        self.finish(0)

    def test_power_warning_before_next_page_does_not_unlock_flash(self):
        self.begin()
        self.stage(0, 4096)
        self.control(b'\x04')
        writes = self.lib.test_ble_writes()
        self.stage(4096, 8192)
        self.lib.test_ble_power_warning()
        self.control(b'\x04', 8)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.assertEqual(self.control(b'\xd4')[11], 0)
        self.control(b'\xd5\x01\x00\xa5', 8)
        self.control(b'\xd3\x01\x00\xa5', 8)
        self.assertEqual(self.lib.test_ble_writes(), writes)
        self.assertTrue(self.lib.test_ble_flash_claimed())
        self.assertEqual(self.lib.test_ble_activations(), 0)
        self.assertEqual(self.lib.test_ble_target(), 0)

    def test_cannot_cancel_after_first_execute(self):
        self.begin()
        self.stage(0, 4096)
        self.control(b'\x04')
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.control(b'\xd4')[11], 0)
        self.control(b'\xd5\x01\x00\xa5', 8)
        self.assertEqual(self.lib.test_ble_target(), 0)
        self.finish(4096)

    def test_idle_current_app(self):
        self.control(b'\xd3\x01\x00\xa5')
        self.assertEqual(self.lib.test_ble_target(), 1)

    def select(self, kind):
        return struct.unpack('<III', self.control(bytes((6, kind))))

    def create(self, kind, size, status=1):
        self.control(bytes((1, kind)) + struct.pack('<I', size), status)

    def begin(self):
        self.create(1, len(self.dat))
        self.write(4, self.dat)
        self.control(b'\x04')
        self.select(2)

    def stage(self, start, end):
        self.create(2, end - start)
        for offset in range(start, end, 244):
            self.write(4, self.image[offset:min(offset + 244, end)])

    def resume(self, offset):
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.select(1), (256, len(self.dat), zlib.crc32(self.dat)))
        self.control(b'\x04')
        self.assertEqual(self.lib.test_ble_transport_closes(), 0)
        self.assertEqual(self.select(2), (4096, offset, zlib.crc32(self.image[:offset])))

    def finish(self, start):
        for offset in range(start, len(self.image), 4096):
            self.stage(offset, min(offset + 4096, len(self.image)))
            self.control(b'\x04')
        self.assertTrue(self.lib.test_ble_completed())
        self.assertFalse(self.lib.test_ble_failed())
        self.assertEqual(self.lib.test_ble_activations(), 1)
        self.assertEqual(ctypes.string_at(self.lib.test_ble_flash(), len(self.image)), self.image)

    # Legacy application init packet used by MeshCore and Meshtastic.
    legacy_init = bytes.fromhex('5200ffffffffffff0100b600f1b3')

    def send_legacy_init_over_secure(self, dat=legacy_init):
        self.create(1, len(dat))
        self.write(4, dat)
        self.control(b'\x04', 5)

    def test_legacy_retry_only_on_disconnect_for_matching_stack(self):
        for fwid, marker, expected in ((0xb6, 0, 0x72), (0xb6, 0xa8, 0x72),
                                       (0x123, 0xac, 0x76), (0xb6, 0xad, 0x76)):
            with self.subTest(fwid=fwid, marker=marker):
                self.lib.test_ble_reset()
                self.connect()
                self.lib.test_ble_set_fwid(fwid)
                self.lib.test_ble_set_magic(marker)
                self.send_legacy_init_over_secure(self.legacy_init[:10] + struct.pack('<HH', fwid, 0xabcd))
                self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
                self.assertEqual(self.lib.test_ble_begins(), 0)
                self.assertEqual(self.lib.test_ble_writes(), 0)
                self.assertEqual(self.lib.test_ble_resets(), 0)
                self.assertEqual(self.lib.test_ble_magic(), marker)
                self.lib.test_ble_connection(False)
                self.assertEqual(self.lib.test_ble_resets(), 1)
                self.assertEqual(self.lib.test_ble_magic(), expected)

    def test_legacy_header_without_crc_stays_resumable(self):
        self.create(1, len(self.legacy_init))
        self.write(4, self.legacy_init[:-2])
        self.control(b'\x04', 5)
        self.lib.test_ble_connection(False)
        self.assertEqual(self.lib.test_ble_resets(), 0)
        self.connect()
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.assertEqual(self.select(1)[1:], (12, zlib.crc32(self.legacy_init[:-2])))
        self.write(4, self.legacy_init[-2:])
        self.control(b'\x04', 5)
        self.lib.test_ble_connection(False)
        self.assertEqual(self.lib.test_ble_magic(), 0x72)

    def test_replacement_secure_command_cancels_legacy_retry(self):
        self.send_legacy_init_over_secure()
        self.begin()
        self.lib.test_ble_connection(False)
        self.assertEqual(self.lib.test_ble_resets(), 0)
        self.connect()
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.finish(0)

    def test_pending_ota_handoff_takes_priority_over_legacy_retry(self):
        self.lib.test_ble_set_magic(0x6a)
        self.send_legacy_init_over_secure()
        self.lib.test_ble_connection(False)
        self.assertEqual(self.lib.test_ble_resets(), 0)
        self.assertEqual(self.lib.test_ble_magic(), 0x6a)

    def test_other_invalid_commands_release_either_service_without_reset(self):
        dat = self.legacy_init
        malformed = [dat[:-1], dat + b'\0']
        for i in range(12):
            malformed.append(dat[:i] + bytes([dat[i] ^ 1]) + dat[i + 1:])
        for bad in malformed:
            with self.subTest(dat=bad.hex()):
                self.send_legacy_init_over_secure(bad)
                self.lib.test_ble_connection(False)
                self.assertEqual(self.lib.test_ble_resets(), 0)
                self.connect()
                self.assertTrue(self.lib.secure_dfu_ble_claim_legacy())
                self.lib.test_ble_connection(False)
                self.connect()
        self.assertEqual(self.select(1)[1:], (0, 0))
        self.begin()
        self.finish(0)

    def test_premature_execute_keeps_partial_command_resumable(self):
        self.create(1, len(self.dat))
        self.write(4, self.dat[:5])
        self.control(b'\x04', 5)
        self.lib.test_ble_connection(False)
        self.assertEqual(self.lib.test_ble_resets(), 0)
        self.connect()
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.assertEqual(self.select(1)[1:], (5, zlib.crc32(self.dat[:5])))
        self.write(4, self.dat[5:])
        self.control(b'\x04')
        self.finish(0)

    def test_rejected_replacement_after_flash_keeps_secure_ownership(self):
        self.begin()
        self.stage(0, 4096)
        self.control(b'\x04')
        self.send_legacy_init_over_secure()
        self.lib.test_ble_connection(False)
        self.assertEqual(self.lib.test_ble_resets(), 0)
        self.connect()
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.begin()
        self.finish(0)

    def test_status_does_not_claim_transport_or_discard_partial_data(self):
        self.lib.test_ble_status(6, False)
        self.assertEqual(self.control(b'\xd0'), b'\x01\x06\x00\x00')
        self.assertEqual(self.control(b'\xd1'), bytes([1, 6]) + bytes(10))
        self.assertFalse(self.lib.secure_dfu_ble_link_used())
        self.assertTrue(self.lib.secure_dfu_ble_claim_legacy())
        self.lib.test_ble_connection(False)
        self.connect()
        self.begin()
        self.create(2, 4096)
        self.write(4, self.image[:80])
        before = self.select(2)
        received = self.lib.test_ble_activity()
        self.assertGreater(received, 0)
        self.lib.test_ble_status(8, True)
        self.assertEqual(self.control(b'\xd0'), b'\x01\x08\x00\xa0')
        self.assertTrue(self.lib.secure_dfu_ble_link_used())
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.control(b'\xd1'), struct.pack('<BBBBII', 1, 8, 2, 10, 80, len(self.image)))
        self.assertFalse(self.lib.secure_dfu_ble_link_used())
        self.assertEqual(self.select(2), before)
        self.control(b'\x03')
        self.assertEqual(self.lib.test_ble_activity(), received)
        self.write(4, self.image[80:100])
        self.assertEqual(self.lib.test_ble_activity(), received + 1)
        self.assertEqual(self.lib.test_ble_writes(), 0)

    def begin_bootloader(self):
        self.image = struct.pack('<II', 0x20030000, 0xf4009) + bytes(40960 - 8)
        init = (scalar(1, 0x020411ff) + scalar(2, 0x3401) + message(3, varint(0xb6)) +
                scalar(4, 2) + scalar(6, len(self.image)) +
                message(8, scalar(1, 3) + message(2, hashlib.sha256(self.image).digest()[::-1])))
        self.dat = message(1, scalar(1, 1) + message(2, init))
        self.begin()

    def test_no_staging_room_releases_unwritten_session_on_reconnect(self):
        image, dat = self.image, self.dat
        self.begin_bootloader()
        self.stage(0, 4096)
        self.assertEqual(self.control(b'\xd0')[2:], bytes(2))
        self.control(b'\x04', 8)
        self.assertFalse(self.lib.test_ble_flash_claimed())
        self.assertFalse(self.lib.test_ble_failed())
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.assertEqual(self.lib.test_ble_writes(), 0)
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.control(b'\xd2')[1:3], bytes((21, 1)))  # Idle, current app available.
        self.control(b'\xd6')
        self.assertTrue(self.lib.secure_dfu_ble_claim_legacy())
        self.lib.test_ble_connection(False)
        self.connect()
        self.control(b'\xd3\x01\x00\xa5', deliver=False)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.select(1)[1:], (0, 0))
        self.assertEqual(self.select(2)[1:], (0, 0))
        self.image, self.dat = image, dat
        self.begin()
        self.finish(0)

    def test_no_staging_room_after_previous_write_preserves_secure_ownership(self):
        image, dat = self.image, self.dat
        self.begin()
        self.stage(0, 4096)
        self.control(b'\x04')
        writes = self.lib.test_ble_writes()
        self.begin_bootloader()
        self.stage(0, 4096)
        self.control(b'\x04', 8)
        self.assertEqual(self.lib.test_ble_begins(), 1)
        self.assertEqual(self.lib.test_ble_writes(), writes)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertFalse(self.lib.secure_dfu_ble_claim_legacy())
        self.assertEqual(self.control(b'\xd2')[1:3], bytes((16, 0)))
        self.control(b'\xd5\x01\x00\xa5', 8)
        self.control(b'\xd3\x01\x00\xa5', 8)
        self.image, self.dat = image, dat
        self.begin()
        self.finish(0)

    def test_bootloader_resume_and_final_receipt_do_not_commit_application_settings(self):
        self.lib.secure_dfu_ble_bootloader_ready.restype = ctypes.c_bool
        self.begin_bootloader()
        for start in range(0, len(self.image), 4096):
            self.assertFalse(self.lib.secure_dfu_ble_bootloader_ready())
            self.lib.test_ble_status(0, start == 0)  # Staging is no longer blank after the first page.
            if start == 4096:
                self.resume(start)
                self.assertEqual(self.control(b'\xd0')[2:], struct.pack('<H', len(self.image)))
            end = start + 4096
            self.stage(start, end)
            self.control(b'\x04', deliver=end != len(self.image))
        self.assertTrue(self.lib.secure_dfu_ble_bootloader_ready())
        self.assertTrue(self.lib.secure_dfu_ble_waiting_for_receipt())
        self.lib.test_ble_tx_complete(self.lib.test_ble_tx_pending())
        self.assertFalse(self.lib.secure_dfu_ble_waiting_for_receipt())
        self.assertFalse(self.lib.bootloader_dfu_app_update_complete())
        self.assertEqual(self.lib.test_ble_activations(), 0)
        self.assertEqual(ctypes.string_at(self.lib.test_ble_flash(), len(self.image)), self.image)

    def test_repeated_interruptions_at_first_page_boundary(self):
        # RAK3401 bench sequence. A complete object without EXECUTE is still
        # buffered, even when the reconnecting sender replays the command.
        self.begin()
        self.create(2, 4096)
        offset = 0
        for stop, reason in ((1, 4), (4095, 8), (4096, 4)):
            while offset < stop:
                end = min(stop, offset + 20)
                self.write(4, self.image[offset:end])
                offset = end
            self.control(b'\xd3\x01\x00\xa5', 8)
            self.lib.test_ble_status(reason, False)
            activity = self.lib.test_ble_activity()
            self.resume(stop)
            self.assertEqual(self.control(b'\xd1'),
                             struct.pack('<BBBBII', 1, reason, 2, 10, stop, len(self.image)))
            self.control(b'\xd3\x01\x00\xa5', 8)
            self.assertEqual(self.lib.test_ble_activity(), activity)
            self.assertEqual(self.lib.test_ble_target(), 0)
            self.assertEqual(self.lib.test_ble_begins(), 0)
            self.assertEqual(self.lib.test_ble_writes(), 0)
        self.control(b'\x04', deliver=False)
        writes = self.lib.test_ble_writes()
        self.assertGreater(writes, 0)
        self.resume(4096)
        self.control(b'\x04')  # Lost receipt. Repeating EXECUTE must not write again.
        self.assertEqual(self.lib.test_ble_begins(), 1)
        self.assertEqual(self.lib.test_ble_writes(), writes)
        self.finish(4096)

    def test_disconnect_during_flash_preserves_committed_offset(self):
        for error in (0x3002, 13):  # BLE_ERROR_INVALID_CONN_HANDLE, NRF_ERROR_TIMEOUT
            with self.subTest(error=error):
                self.setUp()
                self.begin()
                self.stage(0, 4096)
                self.lib.test_ble_disconnect_on_flash(error)
                self.assertEqual(self.write(2, b'\x04'), b'')
                self.assertFalse(self.lib.test_ble_failed())
                self.assertEqual(self.lib.test_ble_tx_pending(), 0)
                self.resume(4096)
                self.finish(4096)
                self.assertEqual(self.lib.test_ble_begins(), 1)

    def test_lost_final_execute_receipt_leaves_a_committed_app(self):
        for error in (0x3002, 13):
            with self.subTest(error=error):
                self.setUp()
                self.begin()
                for start in (0, 4096):
                    self.stage(start, start + 4096)
                    self.control(b'\x04')
                self.stage(8192, len(self.image))
                self.lib.test_ble_disconnect_on_flash(error)
                self.assertEqual(self.write(2, b'\x04'), b'')
                self.assertTrue(self.lib.test_ble_completed())
                self.assertTrue(self.lib.bootloader_dfu_app_update_complete())
                self.assertEqual(self.lib.test_ble_activations(), 1)
                self.lib.test_ble_connection(False)
                self.assertFalse(self.lib.secure_dfu_ble_waiting_for_receipt())
                self.assertEqual(self.lib.test_ble_finishes(), 1)

    def test_invalid_vectors_preserve_the_old_app_and_allow_a_fresh_transfer(self):
        self.begin()
        self.create(2, 4096)
        page = bytes(8) + self.image[8:4096]
        for offset in range(0, len(page), 244):
            self.write(4, page[offset:offset + 244])
        self.control(b'\x04', 5)
        self.assertEqual(self.lib.test_ble_begins(), 0)
        self.begin()
        self.finish(0)

    def test_bad_image_can_be_replaced_after_reconnect_without_reset(self):
        self.begin()
        original = self.image
        self.image = original[:-1] + bytes([original[-1] ^ 1])
        for start in range(0, len(self.image), 4096):
            end = min(start + 4096, len(self.image))
            self.stage(start, end)
            self.control(b'\x04', 5 if end == len(self.image) else 1)
        self.assertEqual(self.lib.test_ble_activations(), 0)
        self.lib.test_ble_connection(False)
        self.connect()
        self.control(b'\xd5\x01\x00\xa5', 8)  # failed checksum cleared the offsets
        self.assertEqual(self.select(1)[1:], (0, 0))
        self.image = original
        self.begin()
        self.finish(0)
        self.assertEqual(self.lib.test_ble_begins(), 2)

    def test_partial_object_survives_lost_prn(self):
        self.begin()
        self.create(2, 4096)
        self.control(b'\x02\x01\x00')
        self.lib.test_ble_hvx_error(0x3002)
        self.assertEqual(self.write(4, self.image[:123]), b'')
        self.resume(123)
        self.control(b'\x02\x00\x00')
        for offset in range(123, 4096, 244):
            self.write(4, self.image[offset:min(offset + 244, 4096)])
        self.control(b'\x04')
        self.finish(4096)

    def test_notification_backpressure_retries_without_reset(self):
        self.control(b'\x06\x01', deliver=False)
        self.lib.test_ble_hvx_error(19)  # NRF_ERROR_RESOURCES
        self.assertEqual(self.write(2, b'\x06\x02'), b'')
        self.assertEqual(self.lib.test_ble_queued(), 1)
        self.lib.test_ble_hvx_error(0)
        self.lib.test_ble_tx_complete(1)
        self.assertEqual(self.lib.test_ble_queued(), 0)
        self.assertEqual(self.lib.test_ble_tx_pending(), 1)
        self.assertEqual(self.lib.test_ble_fault(), 0)
        self.assertFalse(self.lib.test_ble_failed())

    def test_first_receipt_retries_after_transient_block_without_tx_event(self):
        for error in (8, 0x3401, 17, 19):
            with self.subTest(error=error):
                self.setUp()
                self.lib.test_ble_hvx_error(error)
                self.assertEqual(self.write(2, b'\x06\x01'), b'')
                self.assertEqual(self.lib.test_ble_queued(), 1)
                self.assertEqual(self.lib.test_ble_tx_pending(), 0)
                self.lib.test_ble_hvx_error(0)
                for kind in range(3):
                    self.lib.test_ble_ready(kind)
                self.lib.test_ble_poll(100)
                out = ctypes.create_string_buffer(15)
                n = self.lib.test_ble_receipt(out)
                self.assertEqual(out.raw[:n], b'\x60\x06\x01' + struct.pack('<III', 256, 0, 0))
                self.assertEqual(self.lib.test_ble_queued(), 0)
                self.assertEqual(self.lib.test_ble_tx_pending(), 1)
                self.assertEqual(self.lib.test_ble_fault(), 0)

    def test_poll_is_rate_limited_and_handles_clock_wrap(self):
        self.lib.test_ble_set_clock(0xFFFFE0)
        self.lib.test_ble_hvx_error(8)
        self.write(2, b'\x06\x01')
        for _ in range(20):
            self.lib.test_ble_poll(0)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 1)
        self.lib.test_ble_poll(100)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 2)
        for _ in range(20):
            self.lib.test_ble_poll(0)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 2)
        self.lib.test_ble_hvx_error(0)
        self.lib.test_ble_poll(100)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 3)
        self.assertEqual(self.lib.test_ble_queued(), 0)
        # Nothing remains to send: polling must not duplicate the receipt.
        self.lib.test_ble_poll(1000)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 3)

    def test_poll_does_not_send_after_disconnect_or_with_cccd_disabled(self):
        self.lib.test_ble_hvx_error(8)
        self.write(2, b'\x06\x01')
        self.write(3, b'\x00\x00')
        self.lib.test_ble_hvx_error(0)
        self.lib.test_ble_poll(100)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 1)
        self.lib.test_ble_connection(False)
        self.lib.test_ble_poll(100)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 1)
        self.connect()
        self.lib.test_ble_poll(100)
        self.assertEqual(self.lib.test_ble_hvx_calls(), 1)

    def test_final_receipt_has_a_bounded_grace_after_commit(self):
        self.begin()
        for start in (0, 4096):
            self.stage(start, start + 4096)
            self.control(b'\x04')
        self.stage(8192, len(self.image))
        self.lib.test_ble_hvx_error(8)
        self.assertEqual(self.write(2, b'\x04'), b'')
        self.assertTrue(self.lib.test_ble_completed())
        self.assertTrue(self.lib.bootloader_dfu_app_update_complete())
        self.assertTrue(self.lib.secure_dfu_ble_waiting_for_receipt())
        self.lib.test_ble_hvx_error(0)
        self.lib.test_ble_poll(100)
        self.assertTrue(self.lib.bootloader_dfu_app_update_complete())
        self.assertTrue(self.lib.secure_dfu_ble_waiting_for_receipt())
        self.lib.test_ble_poll(900)
        self.assertFalse(self.lib.secure_dfu_ble_waiting_for_receipt())
        self.lib.test_ble_tx_complete(1)
        self.assertEqual(self.lib.test_ble_activations(), 1)
        self.assertEqual(self.lib.test_ble_finishes(), 1)

    def test_queue_overflow_can_recover_on_reconnect(self):
        self.begin()
        self.create(2, 4096)
        self.write(4, self.image[:123])
        self.lib.test_ble_hvx_error(19)
        for _ in range(9):
            self.assertEqual(self.write(2, b'\x03'), b'')
        self.assertEqual(self.lib.test_ble_disconnect_requests(), 1)
        self.assertEqual(self.lib.test_ble_transport_closes(), 0)
        self.assertFalse(self.lib.test_ble_failed())
        self.resume(123)
        for offset in range(123, 4096, 244):
            self.write(4, self.image[offset:min(offset + 244, 4096)])
        self.control(b'\x04')
        self.finish(4096)
        self.assertEqual(self.lib.test_ble_begins(), 1)

    def test_overflow_blocks_same_link_resubscription_and_stale_completion(self):
        for final_already_queued in (False, True):
            with self.subTest(final_already_queued=final_already_queued):
                self.setUp()
                self.begin()
                for start in (0, 4096):
                    self.stage(start, start + 4096)
                    self.control(b'\x04')
                self.stage(8192, len(self.image))
                # Match the production SoftDevice's 12-notification queue.
                for _ in range(11 if final_already_queued else 12):
                    self.control(b'\x03', deliver=False)
                if final_already_queued:
                    self.control(b'\x04', deliver=False)
                self.lib.test_ble_hvx_error(19)
                if not final_already_queued:
                    self.write(2, b'\x04')
                for _ in range(9 if final_already_queued else 8):
                    self.write(2, b'\x03')
                self.assertEqual(self.lib.test_ble_disconnect_requests(), 1)
                self.assertEqual(self.lib.test_ble_transport_closes(), 0)
                self.assertEqual(self.lib.test_ble_tx_pending(), 12)
                self.assertTrue(self.lib.test_ble_completed())
                writes = self.lib.test_ble_writes()
                hvx_calls = self.lib.test_ble_hvx_calls()
                self.lib.test_ble_hvx_error(0)
                # These writes were queued before the asynchronous disconnect.
                # Re-subscribing must not revive this connection or its receipts.
                for handle, data in ((3, b'\x00\x00'), (3, b'\x01\x00'),
                                     (2, b'\x04'), (2, b'\x06\x01'),
                                     (2, b'\x01\x01' + struct.pack('<I', len(self.dat))),
                                     (4, b'X')):
                    self.assertEqual(self.write(handle, data), b'')
                self.lib.test_ble_poll(100)
                self.lib.test_ble_tx_complete(1)
                self.lib.test_ble_tx_complete(11)
                self.assertEqual(self.lib.test_ble_activations(), 1)
                self.assertEqual(self.lib.test_ble_hvx_calls(), hvx_calls)
                self.assertEqual(self.lib.test_ble_disconnect_requests(), 1)
                self.assertEqual(self.lib.test_ble_writes(), writes)
                self.assertEqual(self.lib.test_ble_begins(), 1)
                self.assertFalse(self.lib.test_ble_failed())
                self.lib.test_ble_connection(False)
                self.assertEqual(self.lib.test_ble_tx_pending(), 0)
                self.assertEqual(self.lib.test_ble_queued(), 0)
                self.assertEqual(self.write(3, b'\x01\x00'), b'')
                self.assertEqual(self.write(2, b'\x04'), b'')
                self.connect()
                self.assertEqual(self.select(1), (256, len(self.dat), zlib.crc32(self.dat)))
                self.control(b'\x04')
                self.assertEqual(self.lib.test_ble_activations(), 1)
                self.assertEqual(self.select(2), (4096, len(self.image), zlib.crc32(self.image)))
                self.control(b'\x04', deliver=False)
                self.assertEqual(self.lib.test_ble_activations(), 1)
                self.lib.test_ble_tx_complete(1)
                self.assertEqual(self.lib.test_ble_activations(), 1)
                self.assertEqual(self.lib.test_ble_finishes(), 1)
                self.assertEqual(self.lib.test_ble_writes(), writes)

    def test_overflow_tolerates_already_disconnecting_link(self):
        for error in (0, 8, 0x3002):
            with self.subTest(error=error):
                self.setUp()
                self.lib.test_ble_disconnect_result(error)
                self.lib.test_ble_hvx_error(19)
                for _ in range(9):
                    self.write(2, b'\x06\x01')
                self.assertEqual(self.lib.test_ble_disconnect_requests(), 1)
                self.assertEqual(self.lib.test_ble_transport_closes(), 0)
                self.lib.test_ble_hvx_error(0)
                self.assertEqual(self.write(3, b'\x01\x00'), b'')
                self.assertEqual(self.write(2, b'\x06\x01'), b'')
                self.lib.test_ble_poll(100)
                self.assertEqual(self.lib.test_ble_tx_pending(), 0)
                self.lib.test_ble_connection(False)
                self.connect()
                self.assertEqual(self.select(1), (256, 0, 0))
                self.begin()
                self.finish(0)

    def test_overflow_unexpected_disconnect_error_still_faults(self):
        self.lib.test_ble_disconnect_result(7)  # NRF_ERROR_INVALID_PARAM
        self.lib.test_ble_hvx_error(19)
        for _ in range(8):
            self.write(2, b'\x06\x01')
        self.lib.test_ble_write(2, b'\x06\x01', 2)
        self.assertEqual(self.lib.test_ble_disconnect_requests(), 1)
        self.assertEqual(self.lib.test_ble_fault(), 7)

    def test_flash_failure_remains_latched(self):
        self.begin()
        self.stage(0, 4096)
        self.lib.test_ble_flash_error(3)
        self.control(b'\x04', 10)
        self.lib.test_ble_connection(False)
        self.connect()
        self.assertEqual(self.write(4, b'X'), b'\x60\x08\x08')
        self.create(1, len(self.dat), 8)
        self.assertTrue(self.lib.test_ble_failed())
        self.assertEqual(self.lib.test_ble_activations(), 0)

    def test_flash_stall_resets_without_releasing_the_owned_buffer(self):
        self.begin()
        self.stage(0, 4096)
        feeds_before = self.lib.test_ble_watchdog_feeds()
        started = self.lib.test_ble_monotonic()
        self.lib.test_ble_stall_flash(True)
        # The harness catches the production non-returning reset with setjmp.
        # No protocol error reply may return control while the write owns data.
        self.lib.test_ble_write(2, b'\x04', 1)
        self.assertEqual(self.lib.test_ble_resets(), 1)
        self.assertEqual(self.lib.test_ble_fault(), 0)
        self.assertTrue(self.lib.test_ble_flash_pending())
        self.assertEqual(self.lib.test_ble_writes(), 0)
        self.assertEqual(self.lib.test_ble_monotonic() - started, 10000)
        self.assertEqual(self.lib.test_ble_watchdog_feeds(), feeds_before)
        out = ctypes.create_string_buffer(15)
        self.assertEqual(self.lib.test_ble_receipt(out), 0)
        self.assertEqual(self.lib.test_ble_activations(), 0)

    def test_progress_allows_one_hundred_retry_delays_beyond_ten_seconds(self):
        self.image = self.image[:240]
        self.dat = init_packet(self.image)
        self.begin()
        self.stage(0, 240)
        started = self.lib.test_ble_monotonic()
        # Model 100 genuine retry progress events spanning 15 seconds. Idle
        # foreground polls do not advance the backend's progress epoch.
        self.lib.test_ble_flash_timing(15000, 150, False)
        self.control(b'\x04')
        self.assertGreaterEqual(self.lib.test_ble_monotonic() - started, 15000)
        self.assertEqual(self.lib.test_ble_resets(), 0)
        self.assertEqual(self.lib.test_ble_writes(), 1)
        self.assertFalse(self.lib.test_ble_flash_pending())
        self.assertFalse(self.lib.test_ble_failed())
        self.assertEqual(self.select(2)[1], 240)
        self.assertEqual(ctypes.string_at(self.lib.test_ble_flash(), 240), self.image[:240])

    def test_flash_stall_timeout_survives_monotonic_wrap_and_rtc_resets(self):
        self.image = self.image[:240]
        self.dat = init_packet(self.image)
        self.begin()
        self.stage(0, 240)
        started = 0xFFFFFFD0
        self.lib.test_ble_set_monotonic(started)
        self.lib.test_ble_set_clock(0xFFFFE0)
        self.lib.test_ble_flash_timing(20000, 0, True)
        self.lib.test_ble_write(2, b'\x04', 1)
        self.assertEqual(self.lib.test_ble_resets(), 1)
        self.assertEqual(self.lib.test_ble_fault(), 0)
        self.assertTrue(self.lib.test_ble_flash_pending())
        self.assertEqual((self.lib.test_ble_monotonic() - started) & 0xFFFFFFFF, 10000)
        self.assertEqual(self.lib.test_ble_writes(), 0)
        self.assertEqual(self.lib.test_ble_activations(), 0)

    def test_unexpected_softdevice_error_still_faults(self):
        self.lib.test_ble_hvx_error(7)  # NRF_ERROR_INVALID_PARAM is a programming error.
        self.lib.test_ble_write(2, b'\x06\x01', 2)
        self.assertEqual(self.lib.test_ble_fault(), 7)


class SecureDfuDisconnectTest(unittest.TestCase):
    def test_main_loop_poll_is_after_event_processing_and_exit_checks(self):
        # Wiring guard supplements the executable poll tests above. The poll
        # must not be starved behind an expected incoming write/TX event.
        source = (ROOT / 'lib/sdk11/components/libraries/bootloader_dfu/bootloader.c').read_text()
        loop = source[source.index('static void wait_for_events(void)'):]
        loop = loop[:loop.index('bool bootloader_app_is_valid')]
        self.assertLess(loop.index('app_sched_execute();'), loop.index('dfu_transport_ble_poll();'))
        self.assertLess(loop.index('return;'), loop.index('dfu_transport_ble_poll();'))
        self.assertIn('#ifdef DUAL_BLE_DFU', loop)
        transport = (ROOT / 'lib/sdk11/components/libraries/bootloader_dfu/dfu_transport_ble.c').read_text()
        poll = transport[transport.index('void dfu_transport_ble_poll(void)'):]
        poll = poll[:poll.index('void dfu_secure_connection_policy')]
        self.assertIn('IS_CONNECTED()', poll)
        self.assertIn('!m_tear_down_in_progress', poll)
        self.assertIn('secure_dfu_ble_poll(secure_dfu_ble_legacy_active() ? &m_dfu : &m_secure_dfu)', poll)

    def test_close_tolerates_already_disconnected_peer_in_both_profiles(self):
        # Execute the shared transport's actual close function and timeout case;
        # the full BLE harness above mocks this backend boundary.
        source = (ROOT / 'lib/sdk11/components/libraries/bootloader_dfu/dfu_transport_ble.c').read_text()
        from ble_recovery_test import function
        peer = function(source, 'static void disconnect_peer(')
        poll = function(source, 'void dfu_transport_ble_poll(void)')
        close = source[source.index('uint32_t dfu_transport_ble_close()'):]
        close = close[:close.index('\n#ifdef CFG_DEBUG')]
        timeout = source[source.index('        case BLE_GATTS_EVT_TIMEOUT:'):]
        timeout = timeout[:timeout.index('        case BLE_GAP_EVT_ADV_SET_TERMINATED:')]
        activate = source[source.index('        case BLE_DFU_ACTIVATE_N_RESET:'):]
        activate = activate[:activate.index('        case BLE_DFU_SYS_RESET:')]
        prefix = r'''
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include "nrf_error.h"
#include "ble_err.h"
#define BLE_HCI_REMOTE_USER_TERMINATED_CONNECTION 0x13
#define BLE_DFU_ACTIVATE_N_RESET 2
#define BLE_GATTS_EVT_TIMEOUT 1
#define BLE_GATT_TIMEOUT_SRC_PROTOCOL 0
#define IS_CONNECTED() (m_conn_handle != 0xffffu)
#define APP_ERROR_CHECK(error) do { \
    uint32_t code = (error); \
    if (code != NRF_SUCCESS) { fault = code; longjmp(fault_reset, 1); } \
} while (0)
static jmp_buf fault_reset;
static uint16_t m_conn_handle;
static bool m_tear_down_in_progress, activate_pending, flash_busy;
static uint32_t injected, fault, activations, now, link_checked_ms, sends;
static uint32_t board_millis(void) { return now; }
static bool pstorage_write_pending(void) { return flash_busy; }
static unsigned m_dfu;
#ifdef DUAL_BLE_DFU
static unsigned m_secure_dfu;
static bool secure_dfu_ble_legacy_active(void) { return true; }
static void secure_dfu_ble_poll(unsigned *service) { assert(service == &m_dfu); ++sends; }
#else
static unsigned ble_dfu_poll(unsigned *service) { assert(service == &m_dfu); ++sends; return 0; }
#endif
static uint32_t dfu_image_activate(void) {
  assert(m_tear_down_in_progress); ++activations; return NRF_SUCCESS;
}
static void dfu_reset(void) { assert(false); }
static void restore_ble_connection_policy(void) {}
static void advertising_stop(void) {}
static uint32_t sd_ble_gap_disconnect(uint16_t handle, uint8_t reason) {
  (void)handle; (void)reason; return injected;
}
'''
        timeout_wrapper = r'''
static void handle_timeout(void) {
  struct { struct { struct { struct { struct { uint8_t src; } timeout; } params; }
           gatts_evt; } evt; } event = {0}, *p_ble_evt = &event;
  switch (BLE_GATTS_EVT_TIMEOUT) {
'''
        activate_wrapper = r'''
static void handle_activate(void) {
  switch (BLE_DFU_ACTIVATE_N_RESET) {
'''
        main = r'''
int main(void) {
  const uint32_t errors[] = {NRF_SUCCESS, BLE_ERROR_INVALID_CONN_HANDLE,
                            NRF_ERROR_INVALID_STATE, NRF_ERROR_INVALID_PARAM};
  m_conn_handle = 42;
  flash_busy = true;
  dfu_transport_ble_poll();
  assert(sends == 0);
  flash_busy = false;
  dfu_transport_ble_poll();
  assert(sends == 1);
  for (unsigned i = 0; i < 4; ++i) {
    injected = errors[i];
    const bool link_closed = injected == BLE_ERROR_INVALID_CONN_HANDLE || injected == NRF_ERROR_INVALID_STATE;
    const uint32_t expected = link_closed ? NRF_SUCCESS : injected;
    for (unsigned lost_event = 0; lost_event < 2; ++lost_event) {
      m_conn_handle = 42;
      now = UINT32_MAX - 100u;
      m_tear_down_in_progress = false;
      fault = activations = 0;
      if (setjmp(fault_reset) == 0) handle_activate();
      assert(m_tear_down_in_progress && fault == expected);
      dfu_transport_ble_poll();
      assert(!activations);
      if (lost_event) {
        now += 4999;
        dfu_transport_ble_poll();
        assert(!activations);
        ++now;
      } else {
        m_conn_handle = 0xffffu;
      }
      dfu_transport_ble_poll();
      m_conn_handle = 0xffffu;
      dfu_transport_ble_poll();
      assert(activations == (unsigned)(expected == NRF_SUCCESS));
      assert(sends == 1 && !activate_pending);
    }
    fault = 0;
    if (setjmp(fault_reset) == 0) handle_timeout();
    assert(fault == expected);
  }
  return 0;
}
'''
        code = (prefix + peer + close + poll + timeout_wrapper + timeout + '\n}}\n' +
                activate_wrapper + activate + '\n}}\n' + main)
        sdk = ROOT / 'lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include'
        with tempfile.TemporaryDirectory(prefix='otafix-disconnect-') as directory:
            for secure in (False, True):
                with self.subTest(secure=secure):
                    binary = Path(directory) / ('disconnect.exe' if os.name == 'nt' else 'disconnect')
                    flags = ['-DDUAL_BLE_DFU'] if secure else []
                    subprocess.run([os.environ.get('CC', 'gcc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                                    *flags, '-I' + str(sdk), '-x', 'c', '-', '-o', str(binary)],
                                   input=code, text=True, check=True)
                    subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main(verbosity=2)
