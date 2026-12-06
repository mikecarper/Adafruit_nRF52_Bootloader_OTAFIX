"""Exercise Nordic-format signed packets against the firmware's real verifier."""
import ctypes
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from generate_secure_dfu_test import init_packet
from secure_dfu_target import target


class SignedSecureDfuTest(unittest.TestCase):
    policy = '-DSIGNED_FW'

    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix='otafix-signed-dfu-')
        cls.addClassCleanup(tmp.cleanup)
        library = Path(tmp.name) / ('protocol.dll' if os.name == 'nt' else 'protocol.so')
        # The unused Legacy CRC and TinyCrypt key-generation paths still need
        # to resolve these symbols when loaded as a host shared library.
        stubs = Path(tmp.name) / 'stubs.c'
        stubs.write_text('#include <stdint.h>\n'
                         'uint16_t crc16_compute(const uint8_t *p, uint32_t n, const uint16_t *c) '
                         '{ (void)p; (void)n; (void)c; return 0; }\n'
                         'int default_CSPRNG(uint8_t *p, unsigned n) { (void)p; (void)n; return 0; }\n')
        cls.key = ec.generate_private_key(ec.SECP256R1())
        public = cls.key.public_key().public_numbers()
        keys = [
            f'-DSIGNED_FW_Q{name}=' + ','.join(f'0x{b:02x}' for b in value.to_bytes(32, 'big'))
            for name, value in [('X', public.x), ('Y', public.y)]
        ]
        cls.profile = target('heltec_t096')
        softdevice = 'lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include'
        tinycrypt = 'lib/tinycrypt/lib'
        includes = [
            'src', 'lib/sdk11/components/libraries/bootloader_dfu',
            'lib/sdk/components/libraries/util', 'lib/sdk/components/libraries/crc16',
            'lib/nrfx/mdk', 'src/cmsis/include', softdevice, softdevice + '/nrf52', tinycrypt + '/include',
        ]
        subprocess.run([
            os.environ.get('CC', 'gcc'), '-std=c11', '-O2', '-shared', '-fPIC',
            '-Wno-pointer-to-int-cast', '-Wno-implicit-function-declaration',
            '-DNRF52840_XXAA', '-DS140', '-DSVCALL_AS_NORMAL_FUNCTION', '-DDFU_APP_DATA_RESERVED=0xA000',
            cls.policy, f'-DTEST_APP_BASE={cls.profile["app_base"]}u', f'-DSECURE_DFU_HW_VERSION={cls.profile["hw_version"]}', *keys,
            *['-I' + include for include in includes],
            'src/secure_dfu.c', 'src/usb/uf2/bootloader_image.c', 'src/dfu_init.c', 'src/sha256.c', 'test/secure_dfu_host.c', str(stubs),
            *(tinycrypt + '/source/' + name for name in ('ecc.c', 'ecc_dsa.c', 'utils.c')),
            '-o', str(library),
        ], cwd=ROOT, check=True)
        cls.lib = ctypes.CDLL(str(library))
        if os.name == 'nt':
            import _ctypes
            cls.addClassCleanup(lambda: _ctypes.FreeLibrary(cls.lib._handle))
        for name in ('test_control', 'test_packet'):
            fn = getattr(cls.lib, name)
            fn.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
            fn.restype = ctypes.c_size_t
        cls.lib.test_flash.restype = ctypes.c_void_p
        cls.lib.test_completed.restype = ctypes.c_bool
        cls.lib.dfu_init_prevalidate.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint8, ctypes.c_uint32]
        cls.lib.dfu_init_prevalidate.restype = ctypes.c_uint32
        cls.lib.dfu_init_postvalidate.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint16)]
        cls.lib.dfu_init_postvalidate.restype = ctypes.c_uint32

    def setUp(self):
        self.lib.test_reset()
        self.image = struct.pack('<II', 0x20030000, self.profile['app_base'] + 9) + bytes(range(256))
        self.dat = init_packet(self.image, **self.profile, signing_key=self.key)

    def call(self, name, data):
        out = ctypes.create_string_buffer(15)
        length = getattr(self.lib, name)(data, len(data), out)
        return out.raw[:length]

    def control(self, data, status=1):
        self.assertEqual(self.call('test_control', data)[:3], bytes([0x60, data[0], status]))

    def command(self, dat, status=1):
        self.control(b'\x01\x01' + struct.pack('<I', len(dat)))
        self.call('test_packet', dat)
        self.control(b'\x04', status)

    def test_rejected_envelopes_leave_the_old_application_intact(self):
        unsigned = init_packet(self.image, **self.profile)
        wrong_key = init_packet(self.image, **self.profile, signing_key=ec.generate_private_key(ec.SECP256R1()))
        wrong_board = init_packet(self.image, **target('heltec_t114'), signing_key=self.key)
        wrong_signature = self.dat[:-1] + bytes([self.dat[-1] ^ 1])
        # Change only the signed firmware version. It passes the metadata
        # range checks and must fail cryptographic verification.
        init_start = self.dat.index(b'\x08\x01\x10', 6)
        wrong_metadata = self.dat[:init_start + 1] + b'\x02' + self.dat[init_start + 2:]
        for dat in (wrong_key, wrong_board, wrong_signature, wrong_metadata, self.dat[:-1],
                    wrong_signature + unsigned, unsigned + wrong_signature):
            with self.subTest(dat=dat):
                self.lib.test_reset()
                self.command(dat, 5)
                self.assertEqual(self.lib.test_begins(), 0)
                self.assertEqual(ctypes.string_at(self.lib.test_flash(), len(self.image)), b'\xa5' * len(self.image))

    def test_only_the_image_bound_by_the_signature_activates(self):
        self.check_transfer(self.dat)

    def test_unsigned_package(self):
        dat = init_packet(self.image, **self.profile)
        self.command(dat, 5)
        self.assertEqual(self.lib.test_begins(), 0)

    def check_transfer(self, dat):
        for corrupt in (False, True):
            with self.subTest(corrupt=corrupt):
                self.lib.test_reset()
                self.command(dat)
                self.assertEqual(self.lib.test_begins(), 0)
                self.control(b'\x01\x02' + struct.pack('<I', len(self.image)))
                payload = self.image[:-1] + bytes([self.image[-1] ^ corrupt])
                self.call('test_packet', payload[:160])
                self.call('test_packet', payload[160:])
                self.control(b'\x04', 5 if corrupt else 1)
                self.assertEqual(self.lib.test_begins(), 1)
                self.assertEqual(self.lib.test_completed(), not corrupt)

    def test_signed_legacy_usb_recovery_validates_the_application(self):
        metadata = struct.pack('<HHIHHII32s', 0x52, 52840, 1, 1, 0xfffe, 2, len(self.image),
                               hashlib.sha256(self.image).digest())
        r, s = decode_dss_signature(self.key.sign(metadata, ec.ECDSA(hashes.SHA256())))
        packet = metadata + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')
        self.assertNotEqual(self.lib.dfu_init_prevalidate(packet, len(packet), 4, len(self.image) + 4), 0)
        self.assertEqual(self.lib.dfu_init_prevalidate(packet, len(packet), 4, len(self.image)), 0)
        crc = ctypes.c_uint16()
        self.assertEqual(self.lib.dfu_init_postvalidate(self.image, len(self.image), ctypes.byref(crc)), 0)
        corrupt = self.image[:-1] + bytes([self.image[-1] ^ 1])
        self.assertNotEqual(self.lib.dfu_init_postvalidate(corrupt, len(corrupt), ctypes.byref(crc)), 0)


class MixedSecureDfuTest(SignedSecureDfuTest):
    policy = '-DDFU_VERIFY_SIGNATURES'

    def test_unsigned_package(self):
        self.check_transfer(init_packet(self.image, **self.profile))


if __name__ == '__main__':
    unittest.main(verbosity=2)
