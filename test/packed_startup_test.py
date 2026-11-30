"""Exercise a packed nRF52840 boot image on a Cortex-M4 using Unicorn 2.x.

Run with --elf bootloader.elf --image bootloader.bin. Requires pyelftools and
unicorn. Only the BIN is loaded into simulated flash. The ELF supplies the
expected addresses and bytes, including the original, non-loadable RAM code.
"""
import argparse
from pathlib import Path
import struct
import unittest
import zlib
from binascii import crc_hqx

try:
    from elftools.elf.elffile import ELFFile
    from unicorn import (
        Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_WRITE,
        UC_MODE_MCLASS, UC_MODE_THUMB, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE,
    )
    from unicorn.arm_const import (
        UC_CPU_ARM_CORTEX_M4, UC_ARM_REG_LR, UC_ARM_REG_MSP, UC_ARM_REG_PC,
        UC_ARM_REG_PRIMASK, UC_ARM_REG_PSP, UC_ARM_REG_SP, UC_ARM_REG_XPSR,
    )
except ImportError as error:
    if __name__ == "__main__":
        raise SystemExit("Packed startup tests require pyelftools and unicorn 2.x") from error
    raise unittest.SkipTest("optional Cortex-M4 emulator is unavailable") from error


FLASH = 0xF4000
END = 0xFE000
SRAM = 0x20000000
WORK = 0x20008000
SRAM_END = 0x20040000
AIRCR = 0xE000ED0C
SENTINEL = bytes(range(256)) * ((SRAM_END - SRAM) // 256)


def word(value):
    return struct.pack("<I", value)


class PackedStartup(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not hasattr(cls, "image"):
            raise unittest.SkipTest("run this optional test with --elf and --image")

    @classmethod
    def load_build(cls, elf_path, bin_path):
        cls.image = bin_path.read_bytes()
        if len(cls.image) != END - FLASH:
            raise ValueError("expected the fixed-size nRF52840 bootloader BIN")
        with elf_path.open("rb") as stream:
            elf = ELFFile(stream)
            cls.symbols = {s.name: s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols()}
            arena = elf.get_section_by_name(".mota_arena")
            cls.arena_size = arena["sh_size"] if arena else 0
            cls.reserved_ram = [(SRAM, WORK)]
            if cls.arena_size:
                cls.reserved_ram.append((SRAM_END - cls.arena_size, SRAM_END))
            cls.code = elf.get_section_by_name(".ram_code").data()
            cls.data = elf.get_section_by_name(".data").data()
            entry = elf.get_section_by_name(".flash_entry")
            cls.flash_entry = entry["sh_addr"], entry.data()
        cls.vectors = struct.unpack_from("<64I", cls.image)

    def machine(self, image, *, ram_execute=True):
        cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        cpu.mem_map(FLASH, END - FLASH, UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(FLASH, bytes(image))
        ram_protection = UC_PROT_READ | UC_PROT_WRITE
        cpu.mem_map(SRAM, SRAM_END - SRAM, ram_protection | (UC_PROT_EXEC if ram_execute else 0))
        cpu.mem_write(SRAM, SENTINEL)
        # Configured board, no pending NFC or pin-reset fuse programming.
        cpu.mem_map(0x10000000, 0x2000, UC_PROT_READ)  # FICR/UICR
        cpu.mem_map(0x40000000, 0x30000)              # peripheral registers
        cpu.mem_map(0xE000E000, 0x1000)               # System Control Block
        cpu.reg_write(UC_ARM_REG_XPSR, 0x01000000)
        cpu.reg_write(UC_ARM_REG_SP, self.vectors[0])
        return cpu

    def reset(self, cpu):
        main_address = self.symbols["main"] & ~1
        events = []

        def reached_main(emu, address, size, _):
            events.append("main")
            emu.emu_stop()

        def reset_or_retained_write(emu, access, address, size, value, _):
            if address == AIRCR and size == 4 and value >> 16 == 0x05FA and value & 4:
                events.append("system-reset")
            else:
                events.append(f"unexpected write at {address:#x}")
            emu.emu_stop()

        cpu.hook_add(UC_HOOK_CODE, reached_main, begin=main_address, end=main_address)
        for first, end in self.reserved_ram:
            cpu.hook_add(UC_HOOK_MEM_WRITE, reset_or_retained_write, begin=first, end=end - 1)
        cpu.hook_add(UC_HOOK_MEM_WRITE, reset_or_retained_write, begin=AIRCR, end=AIRCR)
        cpu.emu_start(self.vectors[1], 0, timeout=10_000_000, count=20_000_000)
        return events

    def test_reset_expands_the_program(self):
        cpu = self.machine(self.image)
        self.assertIn(self.arena_size, (0, 65536))
        stack_top = SRAM_END - self.arena_size
        self.assertEqual(self.symbols["__mota_ram_end__"], SRAM_END)
        self.assertEqual(self.symbols["__mota_ram_start__"], stack_top)
        self.assertEqual(self.symbols["__StackTop"], stack_top)
        self.assertEqual(self.vectors[0], stack_top)
        self.assertEqual(self.vectors[1], self.symbols["Reset_Handler"] | 1)
        self.assertEqual(self.reset(cpu), ["main"])
        self.assertEqual(cpu.reg_read(UC_ARM_REG_SP), stack_top)
        code_address = self.symbols["__ram_code_start"]
        self.assertEqual(code_address + len(self.code), self.symbols["__ram_code_end"])
        self.assertLessEqual(self.symbols["__HeapLimit"], code_address)
        self.assertLessEqual(code_address + len(self.code), self.symbols["__StackLimit"])
        self.assertEqual(cpu.mem_read(code_address, len(self.code)), self.code)
        self.assertEqual(cpu.mem_read(self.symbols["__data_start__"], len(self.data)), self.data)
        bss = self.symbols["__bss_end__"] - self.symbols["__bss_start__"]
        self.assertEqual(cpu.mem_read(self.symbols["__bss_start__"], bss), bytes(bss))
        for start, end in self.reserved_ram:
            self.assertEqual(cpu.mem_read(start, end - start), SENTINEL[start - SRAM:end - SRAM])

        # A handler can live in flash or in checked, expanded executable RAM.
        for index, handler in enumerate(self.vectors[1:], 1):
            if not handler:   # Architecturally reserved exception / IRQ number.
                continue
            self.assertEqual(handler & 1, 1, f"vector {index} lacks the Thumb bit")
            address = handler - 1
            regions = [self.flash_entry, (code_address, self.code)]
            expected = next((code[address - start:address - start + 2] for start, code in regions
                             if start <= address < start + len(code) - 1), None)
            self.assertIsNotNone(expected, f"vector {index} points outside executable code")
            self.assertEqual(cpu.mem_read(address, 2), expected)

    def test_interrupt_state_during_direct_handoff(self):
        for inherited in (0, 1):
            with self.subTest(primask=inherited):
                cpu = self.machine(self.image)
                cpu.reg_write(UC_ARM_REG_PRIMASK, inherited)
                masks = []
                unpack = self.symbols["packed_boot_init"] & ~1
                cpu.hook_add(UC_HOOK_CODE, lambda emu, *args: masks.append(emu.reg_read(UC_ARM_REG_PRIMASK)),
                             begin=unpack, end=unpack)
                self.assertEqual(self.reset(cpu), ["main"])
                self.assertEqual(masks, [1])
                self.assertEqual(cpu.reg_read(UC_ARM_REG_PRIMASK), inherited)

    def test_inherited_watchdog_serviced_while_unpacking(self):
        # A large final stored block exercises DEFLATE's byte-copy loop. Its
        # deliberately short output makes the reset path stop after inflation.
        stored = b'x' * 10000
        payload = b'\x01' + struct.pack('<HH', len(stored), 0xffff ^ len(stored)) + stored
        header = struct.pack('<IH', zlib.crc32(stored), len(payload))
        offset = self.symbols["__packed_start"] - FLASH
        stored_image = bytearray(self.image)
        stored_image[offset:offset + len(header) + len(payload)] = header + payload
        for label, image, size, expected in [
            ('packed firmware', self.image, len(self.code), 'main'),
            ('stored block', stored_image, len(stored), 'system-reset'),
        ]:
            with self.subTest(label=label):
                self.check_watchdog(image, size, expected)

    def check_watchdog(self, image, size, expected):
        cpu = self.machine(image)
        wdt = 0x40010000
        cpu.mem_write(wdt + 0x400, word(1))       # RUNSTATUS
        cpu.mem_write(wdt + 0x508, word(0x81))    # application enabled RR0 and RR7
        reloads = []
        progress = [0]
        code_start = self.symbols["__ram_code_start"]

        def observe_output(emu, access, address, length, value, data):
            progress[0] = max(progress[0], address + length - code_start)

        cpu.hook_add(UC_HOOK_MEM_WRITE, observe_output, begin=code_start, end=code_start + size - 1)
        cpu.hook_add(UC_HOOK_MEM_WRITE,
                     lambda emu, access, addr, size, value, data: reloads.append((addr, value, progress[0])),
                     begin=wdt + 0x600, end=wdt + 0x61F)
        self.assertEqual(self.reset(cpu), [expected])
        offsets = [at for addr, _, at in reloads if addr == wdt + 0x600]
        self.assertEqual(reloads, [(addr, 0x6E524635, at)
                                   for at in offsets for addr in (wdt + 0x600, wdt + 0x61C)])
        self.assertEqual(offsets[0], 0)
        self.assertEqual(progress[0], size)
        self.assertTrue(all(0 <= b - a <= 4096 + 257 for a, b in zip(offsets, [*offsets[1:], size])))

    def test_corrupt_payload_never_executes(self):
        offset = self.symbols["__packed_start"] - FLASH
        stored, = struct.unpack_from('<H', self.image, offset + 4)
        for name, relative, bad in [("CRC", 0, bytes([self.image[offset] ^ 1])),
                                    ("empty stream", 4, b"\x00\x00"),
                                    ("outside flash", 4, b"\xff\xff"),
                                    ("truncated stream", 4, struct.pack('<H', stored - 1)),
                                    ("trailing data", 4, struct.pack('<H', stored + 1))]:
            with self.subTest(case=name):
                image = bytearray(self.image)
                image[offset + relative:offset + relative + len(bad)] = bad
                # Disable RAM execution. Branching into the invalid program will
                # raise an emulator error even if a later instruction requests reset.
                self.assertEqual(self.reset(self.machine(image, ram_execute=False)), ["system-reset"])

    def test_application_peer_handoff_without_bootloader_ram(self):
        # The running application may have overwritten every byte of the RAM
        # program. The forwarded SVC and all of its callees must run from flash.
        peer, dest, frame = 0x20010000, 0x20007F80, 0x20012000
        app_page = 0x40000  # Application space with either supported S140 version.
        caller = app_page + 0x100
        record = bytes(range(60))
        for psp in (False, True):
            with self.subTest(psp=psp):
                cpu = self.machine(self.image, ram_execute=False)
                cpu.mem_map(app_page, 4096, UC_PROT_READ | UC_PROT_EXEC)
                cpu.mem_write(caller, bytes.fromhex("00df00be"))  # SVC #0; BKPT
                cpu.mem_write(peer, record)
                cpu.mem_write(frame, struct.pack("<8I", peer, 0, 0, 0, 0, 0, caller + 2, 0x01000000))
                exc_return = 0xFFFFFFFD if psp else 0xFFFFFFF9
                cpu.reg_write(UC_ARM_REG_XPSR, 0x0100000B)
                cpu.reg_write(UC_ARM_REG_MSP, frame + 0x200 if psp else frame)
                cpu.reg_write(UC_ARM_REG_PSP, frame if psp else frame + 0x200)
                cpu.reg_write(UC_ARM_REG_LR, exc_return)
                cpu.hook_add(UC_HOOK_INTR, lambda emu, number, user: emu.emu_stop())
                self.assertEqual(self.vectors[11], self.symbols["SVC_Handler"] | 1)
                cpu.emu_start(self.vectors[11], 0, count=5000)
                self.assertIn(cpu.reg_read(UC_ARM_REG_PC), (exc_return & ~1, caller + 2))
                self.assertEqual(cpu.mem_read(frame, 4), word(0))  # NRF_SUCCESS
                self.assertEqual(cpu.mem_read(dest, 62), record + struct.pack("<H", crc_hqx(record, 0xFFFF)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", required=True, type=Path)
    parser.add_argument("--image", required=True, type=Path)
    args = parser.parse_args()
    PackedStartup.load_build(args.elf, args.image)
    unittest.main(argv=[__file__])
