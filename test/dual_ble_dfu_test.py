"""Exercise the BLE protocol boundaries in the same dual-service test build."""
import binascii
import hashlib
import os
from pathlib import Path
import subprocess
import struct
import tempfile
import unittest
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

from ble_recovery_test import CORE, ROOT, function
from secure_dfu_ble_test import signed_receiver_flags
from otafix_bootloader import derive_dfu_key


class DualBleDfuTests(unittest.TestCase):
    def test_both_services_advertise_register_and_route_their_protocol(self):
        self.check_gatt([])

    def test_signed_only_routes_legacy_and_explicit_dual_service_sessions(self):
        self.check_gatt(signed_receiver_flags(ec.generate_private_key(ec.SECP256R1())))

    def check_gatt(self, flags):
        transport = (CORE / 'dfu_transport_ble.c').read_text()
        signatures = ('static void dis_string_add(', 'static void device_information_init(',
                      'static void services_init(', 'static void advertising_add(',
                      'static void advertising_init(', 'void ble_evt_dispatch(')
        methods = '\n'.join(function(transport, sig) for sig in signatures)
        fixture = (ROOT / 'test/fixtures/dual_ble_gatt.c').read_text().replace('@TRANSPORT@', methods)
        legacy = ROOT / 'lib/sdk11/components/ble/ble_services/ble_dfu'
        sdk = ROOT / 'lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include'
        includes = [ROOT/'test/secure_dfu_ble_stubs', ROOT/'src', legacy, CORE,
                    ROOT/'lib/sdk11/components/ble/common', ROOT/'lib/sdk/components/libraries/util',
                    ROOT/'lib/nrfx/mdk', ROOT/'src/cmsis/include', sdk, sdk/'nrf52']
        with tempfile.TemporaryDirectory(prefix='dual-ble-gatt-') as directory:
            main = Path(directory) / 'gatt.c'
            main.write_text(fixture)
            exe = main.with_suffix('.exe' if os.name == 'nt' else '')
            subprocess.run([os.environ.get('CC', 'gcc'), '-std=c11', '-O2',
                            '-Wno-pointer-to-int-cast', '-DNRF52840_XXAA', '-DS140',
                            '-D__STATIC_INLINE=static inline', '-D__REV(value)=__builtin_bswap32(value)',
                            '-DSVCALL_AS_NORMAL_FUNCTION', '-DDFU_APP_DATA_RESERVED=0xA000',
                            '-DBLEGATT_ATT_MTU_MAX=247', '-DTEST_BLE_FLASH_BYTES=10000',
                            '-DSECURE_DFU_HW_VERSION=0x3401', '-DTEST_DUAL_GATT', '-DDUAL_BLE_DFU',
                            *flags, *['-I' + str(p) for p in includes], str(main), str(legacy/'ble_dfu.c'),
                            str(ROOT/'test/secure_dfu_ble_host.c'), str(ROOT/'src/secure_dfu.c'),
                            str(ROOT/'src/sha256.c'), str(ROOT/'src/usb/uf2/bootloader_image.c'), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True, timeout=10)
            subprocess.run([str(exe), "legacy"], check=True, timeout=10)
            for mode in ("legacy", "dual"):
                subprocess.run([str(exe), mode, "switch"], check=True, timeout=10)

    def test_signed_bank_prepares_authenticated_secure_and_legacy_transfers(self):
        bank = (CORE / 'dfu_single_bank.c').read_text()
        # Use the receiver through INIT and DATA, up to the independent final
        # image validation. The test supplies the flash and an ephemeral key.
        start = bank.index('static bool m_secure_transfer')
        bank = '#ifdef DUAL_BLE_DFU\n' + bank[start:bank.index('void dfu_reset(void)')]
        # Redirect memory-mapped reads to the same arrays used by the fake devices.
        bank = bank.replace('(const void *)(uintptr_t)(MBR_SIZE + m_data_received)', 'stack_image + m_data_received')
        bank = bank.replace('(const uint8_t *)MBR_SIZE, m_sd_prefix', 'stack_image, m_sd_prefix')
        bank = bank.replace('(const uint8_t *)mp_storage_handle_active->block_id', 'received_image()')
        bank = bank.replace('(uint8_t *)mp_storage_handle_active->block_id', 'received_image()')
        fixture = (ROOT / 'test/fixtures/dual_ble_bank.c').read_text()
        # Recreate the signing key as a field user would after provisioning.
        password = os.urandom(16).hex()
        public = derive_dfu_key(password).public_key().public_numbers()
        key = derive_dfu_key(password)
        other_key = derive_dfu_key(password + '-different')
        key_flags = [f'-DSIGNED_FW_Q{axis}=' + ','.join(map(str, n.to_bytes(32, 'big')))
                     for axis, n in [('X', public.x), ('Y', public.y)]]
        digest = hashlib.sha256(struct.pack('<II', 0x20004000, 0x26005)).digest()
        meta = struct.pack('<HHIHHII32s', 0x52, 52840, 1, 1, 0xfffe, 2, 8, digest)
        r, s = decode_dss_signature(key.sign(meta, ec.ECDSA(hashes.SHA256())))
        signed = meta + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')
        fixture = fixture.replace('@SIGNED_INIT@', ','.join(map(str, signed)))
        large = bytearray(i & 255 for i in range(4096 + 28))
        large[:8] = struct.pack('<II', 0x20004000, 0x26005)
        meta = struct.pack('<HHIHHII32s', 0x52, 52840, 1, 1, 0xfffe, 2,
                           len(large), hashlib.sha256(large).digest())
        r, s = decode_dss_signature(key.sign(meta, ec.ECDSA(hashes.SHA256())))
        large_init = meta + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')
        fixture = fixture.replace('@LARGE_INIT@', ','.join(map(str, large_init)))
        for prefix in (0, 252):
            image = bytes([0x55])*prefix + bytes([0x33])*40960
            meta = struct.pack('<HHIHHII32s', 0x52, 52840, 1, 1, 0xfffe, 2,
                               len(image), hashlib.sha256(image).digest())
            r, s = decode_dss_signature(key.sign(meta, ec.ECDSA(hashes.SHA256())))
            init = meta + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')
            fixture = fixture.replace(f'@BL_INIT_{prefix}@', ','.join(map(str, init)))
            r, s = decode_dss_signature(other_key.sign(meta, ec.ECDSA(hashes.SHA256())))
            plain = meta[:12] + struct.pack('<H', binascii.crc_hqx(image, 0xffff))
            fixture = fixture.replace(f'@CRC_BL_INIT_{prefix}@', ','.join(map(str, plain)))
            wrong = meta + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')
            fixture = fixture.replace(f'@WRONG_BL_INIT_{prefix}@', ','.join(map(str, wrong)))
        tinycrypt = ROOT/'lib/tinycrypt/lib'
        sdk = ROOT / 'lib/softdevice/s140_nrf52_6.1.1/s140_nrf52_6.1.1_API/include'
        includes = [CORE, ROOT/'src', ROOT/'lib/sdk/components/libraries/util',
                    ROOT/'lib/nrfx/mdk', ROOT/'src/cmsis/include', sdk, sdk/'nrf52',
                    tinycrypt/'include', ROOT/'lib/sdk/components/libraries/crc16']
        with tempfile.TemporaryDirectory(prefix='dual-ble-bank-') as directory:
            exe = Path(directory) / ('bank.exe' if os.name == 'nt' else 'bank')
            for policy in ('-DSIGNED_FW', '-DDFU_VERIFY_SIGNATURES', '-DDFU_ACCEPT_SIGNED_FORMAT'):
                verify = policy != '-DDFU_ACCEPT_SIGNED_FORMAT'
                defines = key_flags if verify else []
                crypto = [str(tinycrypt/'source'/name) for name in ('ecc.c', 'ecc_dsa.c', 'utils.c')] if verify else []
                subprocess.run([os.environ.get('CC', 'gcc'), '-std=c11', '-O2',
                                '-Wno-pointer-to-int-cast', '-Wno-implicit-function-declaration',
                                '-DNRF52840_XXAA', '-DS140', '-D__STATIC_INLINE=static inline',
                                '-D__REV(value)=__builtin_bswap32(value)',
                                '-DSVCALL_AS_NORMAL_FUNCTION', '-DDFU_APP_DATA_RESERVED=0xA000',
                                policy, '-DDUAL_BLE_DFU', '-DSDK_COMMON_H__', '-DCRC16_ENABLED=1',
                                '-include', 'nordic_common.h',
                                *defines, *['-I' + str(p) for p in includes],
                                '-x', 'c', '-', str(ROOT/'src/dfu_init.c'), str(ROOT/'src/sha256.c'),
                                str(ROOT/'lib/sdk/components/libraries/crc16/crc16.c'),
                                str(ROOT/'src/usb/uf2/bootloader_image.c'),
                                *crypto,
                                '-o', str(exe)],
                               input=fixture.replace('@BANK@', bank), text=True, check=True)
                subprocess.run([str(exe)], check=True, timeout=10)


if __name__ == '__main__':
    unittest.main()
