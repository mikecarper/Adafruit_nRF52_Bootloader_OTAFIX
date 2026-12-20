#!/usr/bin/env python3
"""Run the signed RAK4631 Auto battery bench procedure over simulated BLE and flash."""
import asyncio
import ctypes
import hashlib
from pathlib import Path
import random
import struct
import subprocess
import sys
from types import SimpleNamespace
import unittest
from unittest import mock
import zipfile
import zlib

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

from secure_dfu_ble_test import BleReceiver, ROOT
from generate_secure_dfu_test import APP_END, init_packet
from secure_dfu_target import target
import otafix_secure_ble_dfu_test as uploader


class Rak4631BatteryDfuTest(BleReceiver):
    board = 'wiscore_rak4631_auto'

    @classmethod
    def setUpClass(cls):
        profile = target(cls.board)
        cls.flash_bytes = APP_END - profile['app_base']
        cls.signing_key = ec.generate_private_key(ec.SECP256R1())
        super().setUpClass()
        directory = Path(cls.temp.name)
        private = directory / 'test-private.pem'
        private.write_bytes(cls.signing_key.private_bytes(
            serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
        cls.public = directory / 'test-public.pem'
        key = cls.signing_key.public_key()
        cls.public.write_bytes(key.public_bytes(serialization.Encoding.PEM,
                                                serialization.PublicFormat.SubjectPublicKeyInfo))

        # Distinct bytes throughout the load range expose skipped/duplicated
        # objects. Exercise the package generator's erased-byte tail as well.
        vectors = struct.pack('<II', 0x20030000, profile['app_base'] + 9)
        application = vectors + random.Random(4631).randbytes(729_528 - len(vectors) - 8)
        binary = directory / 'application.bin'
        binary.write_bytes(application)
        cls.image = application + b'\xff' * 8
        cls.archive = directory / 'rak4631-auto.zip'
        public = key.public_numbers()

        def coordinate(value):
            return ','.join(f'0x{b:02x}' for b in value.to_bytes(32, 'big'))

        cls.generator = [sys.executable, str(ROOT / 'tools/generate_secure_dfu_test.py'), '--rak4631-battery']
        cls.signing_args = ['--sign-key', str(private),
                            '--expected-qx', coordinate(public.x), '--expected-qy', coordinate(public.y)]
        subprocess.run([*cls.generator, '--board', cls.board, '--application', str(binary),
                        '--output', str(cls.archive), *cls.signing_args],
                       check=True, stdout=subprocess.DEVNULL)

    def setUp(self):
        self.lib.test_ble_reset()
        self.drop_at = None
        self.data_checksums = []
        self.data_executes = []
        self.log = mock.Mock()

    def test_battery_package_cli(self):
        directory = Path(self.temp.name)
        binary = directory / 'case.bin'
        archive = directory / 'case.zip'
        with zipfile.ZipFile(self.archive) as signed:
            self.assertEqual(signed.read('application.bin'), self.image)
        # This vector would become valid if the generator padded before
        # checking the original executable (12 bytes).
        vector_in_padding = struct.pack('<III', 0x20030000, target(self.board)['app_base'] + 17, 0)
        for label, board, content, signing, error in (
            ('wrong board', 'wiscore_rak4631_board', self.image[:12], self.signing_args, 'signed RAK4631 Auto'),
            ('unsigned', self.board, self.image[:12], [], 'signed RAK4631 Auto'),
            ('too large', self.board, self.image + bytes(4), self.signing_args, 'exceeds the 729,528-byte'),
            ('vector in padding', self.board, vector_in_padding, self.signing_args, 'invalid application reset vector'),
        ):
            with self.subTest(label=label):
                binary.write_bytes(content)
                result = subprocess.run([*self.generator, '--board', board, '--application', str(binary),
                                         '--output', str(archive), *signing], capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(error, result.stderr)
                self.assertFalse(archive.exists())

    def run_bench(self):
        board = self
        address = 'AA:BB:CC:DD:EE:FF'
        name = '4631_DFU'
        device = SimpleNamespace(address=address, name=name)
        advertisement = SimpleNamespace(local_name=name, service_uuids=[uploader.SERVICE])
        scanner = SimpleNamespace(discover=mock.AsyncMock(return_value={address: (device, advertisement)}))
        self.discover = scanner.discover

        class Client:
            def __init__(self, device, disconnected_callback, **kwargs):
                self.disconnected_callback = disconnected_callback
                self._backend = object()
                self.services = SimpleNamespace(get_characteristic=lambda _: SimpleNamespace(
                    max_write_without_response_size=244))
                self.selected = 0
                self.offset = 0

            async def __aenter__(self):
                self.is_connected = True
                board.lib.test_ble_connection(True)
                return self

            async def __aexit__(self, *exc):
                board.lib.test_ble_connection(False)

            async def start_notify(self, characteristic, callback):
                board.assertEqual(characteristic, uploader.CONTROL)
                self.notify = callback
                board.write(3, b'\x01\x00')

            async def write_gatt_char(self, characteristic, data, response):
                board.assertTrue(self.is_connected)
                if characteristic == uploader.CONTROL:
                    board.assertTrue(response)
                    if data[0] in (1, 6):  # CREATE / SELECT
                        self.selected = data[1]
                    receipt = board.write(2, data, deliver=False)
                else:
                    board.assertEqual(characteristic, uploader.DATA)
                    board.assertFalse(response)
                    board.assertLessEqual(len(data), 244)
                    if self.selected == 2:
                        self.offset += len(data)
                    receipt = board.write(4, data, deliver=False)
                if receipt:
                    if self.selected == 2:
                        if receipt[:3] == b'\x60\x03\x01':
                            board.data_checksums.append(struct.unpack('<II', receipt[3:]))
                        elif receipt == b'\x60\x04\x01':
                            board.data_executes.append(self.offset)
                    self.notify(None, receipt)
                    board.lib.test_ble_tx_complete(board.lib.test_ble_tx_pending())
                if board.lib.test_ble_activations() or self.offset == board.drop_at:
                    self.is_connected = False
                    board.lib.test_ble_connection(False)
                    self.disconnected_callback(self)

        args = SimpleNamespace(package=self.archive, sha256=hashlib.sha256(self.archive.read_bytes()).hexdigest(),
                               rak4631_battery=True, public_key=self.public, board=self.board, name=name,
                               address=address, packet_size=244, disconnect_at=None)
        with mock.patch.dict(sys.modules, bleak=SimpleNamespace(BleakClient=Client, BleakScanner=scanner)), \
                mock.patch.object(uploader, 'log', self.log):
            asyncio.run(asyncio.wait_for(uploader.run(args), timeout=15))

    def test_full_signed_transfer_from_empty_receiver(self):
        self.run_bench()
        self.discover.assert_awaited_once()
        events = {call.args[0]: call.kwargs for call in self.log.call_args_list}
        self.assertEqual(events['DATA_START']['offset'], 0)
        self.assertEqual(events['ERASE_BOUNDARY_CROSSED']['bytes'], 8192)
        self.assertEqual(self.log.call_args.args, ('TRANSFER_CONFIRMED',))
        self.assertTrue(self.log.call_args.kwargs['final_execute_confirmed'])
        self.assertTrue(self.log.call_args.kwargs['disconnect_observed'])
        self.assertEqual(self.log.call_args.kwargs['application_size'], 729_528)
        self.assertEqual(self.data_checksums[-1], (729_528, zlib.crc32(self.image)))
        self.assertEqual(self.data_executes, [*range(4096, 729_528, 4096), 729_528])
        self.assertEqual(self.lib.test_ble_begins(), 1)
        self.assertEqual(self.lib.test_ble_finishes(), 1)
        self.assertEqual(self.lib.test_ble_activations(), 1)
        self.assertTrue(self.lib.test_ble_completed())
        self.assertFalse(self.lib.test_ble_failed())
        self.assertEqual(ctypes.string_at(self.lib.test_ble_flash(), len(self.image)), self.image)

    def test_rejected_commands_keep_signed_only_receiver_ready_for_signed_retry(self):
        hw = target(self.board)['hw_version']
        other_key = ec.generate_private_key(ec.SECP256R1())
        for name, dat in (
                ('unsigned Legacy', bytes.fromhex('5200ffffffffffff0100b600f1b3')),
                ('unsigned Secure', init_packet(self.image, hw_version=hw)),
                ('wrong signer', init_packet(self.image, hw_version=hw, signing_key=other_key))):
            with self.subTest(command=name):
                self.lib.test_ble_connection(True)
                self.write(3, b'\x01\x00')
                self.write(2, b'\x01\x01' + struct.pack('<I', len(dat)))
                self.write(4, dat)
                self.assertEqual(self.write(2, b'\x04'), b'\x60\x04\x05')
                self.lib.test_ble_connection(False)
                self.assertFalse(self.lib.secure_dfu_ble_has_session())
                self.assertEqual(self.lib.test_ble_resets(), 0)
                self.assertEqual(self.lib.test_ble_begins(), 0)
                self.assertEqual(self.lib.test_ble_writes(), 0)

        # Reconnect without resetting the receiver and complete the owner's update.
        self.run_bench()
        self.assertEqual(self.lib.test_ble_begins(), 1)
        self.assertEqual(self.lib.test_ble_finishes(), 1)
        self.assertEqual(self.lib.test_ble_activations(), 1)
        self.assertEqual(ctypes.string_at(self.lib.test_ble_flash(), len(self.image)), self.image)

    def test_preexisting_session_is_rejected_before_any_new_erase(self):
        with zipfile.ZipFile(self.archive) as archive:
            command = archive.read('application.dat')
        for object_type in ('command', 'data'):
            with self.subTest(object_type=object_type):
                self.lib.test_ble_reset()
                self.lib.test_ble_connection(True)
                self.write(3, b'\x01\x00')
                self.write(2, b'\x01\x01' + struct.pack('<I', len(command)))
                if object_type == 'command':
                    self.write(4, command[:20])
                else:
                    self.write(4, command)
                    self.assertEqual(self.write(2, b'\x04'), b'\x60\x04\x01')
                    self.write(2, b'\x01\x02' + struct.pack('<I', 4096))
                    self.write(4, self.image[:244])
                self.lib.test_ble_connection(False)
                starts = self.lib.test_ble_begins()
                with self.assertRaisesRegex(RuntimeError, 'fresh DFU session|empty 4 KiB DFU data session'):
                    self.run_bench()
                self.discover.assert_awaited_once()
                self.assertEqual(self.lib.test_ble_begins(), starts)
                self.assertEqual(self.lib.test_ble_activations(), 0)

    def test_disconnect_cannot_resume_or_confirm_the_battery_run(self):
        self.drop_at = 4096
        with self.assertRaisesRegex(RuntimeError, 'disconnected'):
            self.run_bench()
        self.discover.assert_awaited_once()
        self.assertFalse(any(call.args[0] == 'TRANSFER_CONFIRMED' for call in self.log.call_args_list))
        self.assertEqual(self.lib.test_ble_finishes(), 0)
        self.assertEqual(self.lib.test_ble_activations(), 0)


if __name__ == '__main__':
    unittest.main(verbosity=2)
