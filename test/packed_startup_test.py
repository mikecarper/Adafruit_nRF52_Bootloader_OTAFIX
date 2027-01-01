"""Exercise a packed nRF52840 boot image on a Cortex-M4 using Unicorn 2.x.

Run with --elf bootloader.elf --image bootloader.bin. Requires pyelftools and
unicorn. Only the BIN is loaded into simulated flash. The ELF supplies the
expected addresses and bytes, including the original, non-loadable RAM code.
"""
import argparse
from pathlib import Path
import struct
import sys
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
        UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    )
except ImportError as error:
    if __name__ == "__main__":
        raise SystemExit("Packed startup tests require pyelftools and unicorn 2.x") from error
    raise unittest.SkipTest("optional Cortex-M4 emulator is unavailable") from error


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import pack_boot_code


FLASH = 0xF4000
END = 0xFE000
SRAM = 0x20000000
WORK = 0x20008000
SRAM_END = 0x20040000
AIRCR = 0xE000ED0C
RESETREAS = 0x40000400
GPREGRET = 0x4000051C
RESET_WORD = 0x20007F7C
FRESH_RESET = 0x5A1AD2
MIXED_RESET = 0x5A1AD3
EARLY_RESET = 0x5A1AD4
DOUBLE_RESET = 0x5A1AD5
START_APP = 0x4EE5677E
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
            # GCC adds partition-specific suffixes to file-local symbols.
            for name, address in list(cls.symbols.items()):
                if ".lto_priv." in name:
                    cls.symbols.setdefault(name.split(".lto_priv.")[0], address)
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
        cpu.mem_map(0x50000000, 0x2000)               # GPIO ports for activity indicators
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
            # No writes during unpack. After main, status may touch only
            # the exact retained diagnostic and sealed last-result records.
            if events == ["main"]:
                for name, length in (("dfu_previous", 12), ("dfu_result", 8)):
                    record = self.symbols.get(name)
                    if record and record <= address and address + size <= record + length:
                        return
            if address == AIRCR and size == 4 and value >> 16 == 0x05FA and value & 4:
                events.append("system-reset")
            else:
                events.append(f"unexpected write at {address:#x}")
            emu.emu_stop()

        cpu.hook_add(UC_HOOK_CODE, reached_main, begin=main_address, end=main_address)
        for first, end in self.reserved_ram:
            cpu.hook_add(UC_HOOK_MEM_WRITE, reset_or_retained_write, begin=first, end=end - 1)
        cpu.hook_add(UC_HOOK_MEM_WRITE, reset_or_retained_write, begin=AIRCR, end=AIRCR)
        cpu.emu_start(self.vectors[1], 0, timeout=10_000_000, count=35_000_000)
        return events

    def test_two_pin_resets_during_unpack(self):
        # Reset again while the first boot is still decoding, well before
        # main and the whole-application CRC. Only the tap word may change.
        cpu = self.machine(self.image)
        cpu.mem_write(RESETREAS, word(1))
        cpu.mem_write(RESET_WORD, word(0))
        main = self.symbols["main"] & ~1
        cpu.emu_start(self.vectors[1], main, count=1_000_000, timeout=2_000_000)
        self.assertNotEqual(cpu.reg_read(UC_ARM_REG_PC), main)
        pending = bytes(cpu.mem_read(RESET_WORD, 4))
        self.assertEqual(pending, word(EARLY_RESET))
        # A pin reset preserves SRAM but restarts the CPU and peripherals.
        second = self.machine(self.image)
        second.mem_write(SRAM, bytes(cpu.mem_read(SRAM, SRAM_END - SRAM)))
        second.mem_write(RESETREAS, word(1))
        second.emu_start(self.vectors[1], main, count=35_000_000, timeout=10_000_000)
        self.assertEqual(second.reg_read(UC_ARM_REG_PC), main)
        self.assertEqual(second.mem_read(RESET_WORD, 4), word(DOUBLE_RESET))
        for emu in (cpu, second):
            retained = bytes(emu.mem_read(SRAM, WORK - SRAM))
            self.assertEqual(retained[:RESET_WORD - SRAM], SENTINEL[:RESET_WORD - SRAM])
            self.assertEqual(retained[RESET_WORD + 4 - SRAM:], SENTINEL[RESET_WORD + 4 - SRAM:WORK - SRAM])

        # Sticky pin plus a new fault is ambiguous. It is not a second tap.
        # Once its pin bit is cleared, two further fresh pin edges are needed.
        for reason in (3, 5):
            for initial in (0, EARLY_RESET, DOUBLE_RESET):
                with self.subTest(reason=reason, initial=initial):
                    markers = (MIXED_RESET, FRESH_RESET, DOUBLE_RESET)
                    previous = initial
                    for expected in markers:
                        emu = self.machine(self.image)
                        emu.mem_write(RESETREAS, word(reason))
                        emu.mem_write(RESET_WORD, word(previous))
                        writes = []
                        emu.hook_add(UC_HOOK_MEM_WRITE,
                                     lambda _cpu, _access, _address, _size, value, _: writes.append(value),
                                     begin=RESETREAS, end=RESETREAS + 3)
                        emu.emu_start(self.vectors[1], main, count=250_000, timeout=1_000_000)
                        self.assertEqual(emu.mem_read(RESET_WORD, 4), word(expected))
                        if expected in (MIXED_RESET, FRESH_RESET, DOUBLE_RESET):
                            self.assertEqual(writes, [1])
                        previous = expected

        # A software reset or explicit handoff disarms the pending first tap.
        for reason, request, marker, expected in ((0, 0, pending, 0),
                                                   (2, 0, pending, 0),
                                                   (4, 0, pending, 0),
                                                   (1, 0xB1, pending, 0),
                                                   (1, 0x6D, pending, 0),
                                                   (1, 0, word(START_APP), START_APP),
                                                   (1, 0, word(DOUBLE_RESET), DOUBLE_RESET)):
            with self.subTest(reason=reason, request=request, marker=marker):
                emu = self.machine(self.image)
                emu.mem_write(RESETREAS, word(reason))
                emu.mem_write(GPREGRET, word(request))
                emu.mem_write(RESET_WORD, marker)
                emu.emu_start(self.vectors[1], main, count=250_000, timeout=1_000_000)
                self.assertEqual(emu.mem_read(RESET_WORD, 4), word(expected))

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

    def call_firmware(self, cpu, name, *args, count=3_000_000):
        for register, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            cpu.reg_write(register, value)
        cpu.reg_write(UC_ARM_REG_LR, WORK | 1)
        cpu.emu_start(self.symbols[name] | 1, WORK, count=count, timeout=3_000_000)
        self.assertEqual(cpu.reg_read(UC_ARM_REG_PC), WORK)
        return cpu.reg_read(UC_ARM_REG_R0)

    def test_combined_bank_reader_after_reset(self):
        if b"MC2BANK1" not in self.image:
            self.skipTest("no external banks on this board")
        self.assertIn(b"MOTABLDR", self.image)
        self.assertNotIn(b"MC2SLOT1", self.image)
        self.assertIn("ota_delta_check_and_apply", self.symbols)
        cpu = self.machine(self.image)
        self.assertEqual(self.reset(cpu), ["main"])
        # Only memory reads are allowed for slot discovery. A valid map
        # must match this particular loader's application base and CRC.
        cpu.mem_map(0, FLASH, UC_PROT_READ)
        cpu.mem_map(END, 0x100000 - END, UC_PROT_READ)
        cpu.mem_write(0, b"\xff" * FLASH)
        cpu.mem_write(END, b"\xff" * (0x100000 - END))
        # GP37 fixes the app base at build time. Other profiles derive it
        # from the installed S140 header. Model the exact SoftDevice in
        # the BLM2 trailer before trying either slot record.
        self.assertEqual(self.image[-32:-24], b"BLM2SOFT")
        family, _, app_base = struct.unpack_from("<HHI", self.image, -16)
        self.assertEqual(family, 140)
        self.assertIn(app_base, (0x26000, 0x27000))
        cpu.mem_write(0x3004, word(0x51B1E5DB) + word(app_base))
        resident = self.symbols.get("resident_is_sd")
        if resident:
            cpu.mem_write(resident, b"\x01")

        def available(slot):
            return self.call_firmware(cpu, "ota_slot_available", slot)

        self.assertEqual(available(0), 0)
        hits = 0
        for base in (0x26000, 0x27000):
            # wb_map, active slot B, both seals, CRC32 and completed flag.
            data = struct.pack("<5I", 0x314e4257, base, 0x51, 1, 2)
            data += b"".join(word(16 + 8 * i) for i in range(416))
            data += word(1) + bytes(64)
            record = data + word(zlib.crc32(data)) + word(0)
            cpu.mem_write(0xff100, record)
            if not available(0):
                continue
            hits += 1
            self.assertEqual(base, app_base)
            self.assertEqual(available(1), 1)
            if resident:
                cpu.mem_write(resident, b"\x00")
                self.assertEqual(available(0), 0)
                cpu.mem_write(resident, b"\x01")
            cpu.mem_write(0xff100 + 12, word(42))
            self.assertEqual(available(1), 0)
        self.assertEqual(hits, 1)

    def test_boot_slot_inflater_after_reset(self):
        if "slot_output" not in self.symbols:
            self.skipTest("no compressed slots on this board")
        self.assertTrue(any(tag in self.image for tag in (b"MC2EXTZ1", b"MC2X1DZ1", b"MC2T1DZ1")))
        cpu = self.machine(self.image)
        self.assertEqual(self.reset(cpu), ["main"])
        addr = self.symbols["tinf_uncompress"] & ~1
        self.assertTrue(self.symbols["__ram_code_start"] <= addr < self.symbols["__ram_code_end"])
        plain = bytes(range(256)) * 8
        encoder = zlib.compressobj(wbits=-15)
        compressed = encoder.compress(plain) + encoder.flush()
        source, dest = self.symbols["slot_input"], self.symbols["slot_output"]
        length = cpu.reg_read(UC_ARM_REG_SP) - 8
        cpu.reg_write(UC_ARM_REG_SP, length)
        cpu.mem_write(source, compressed)
        cpu.mem_write(length, word(len(plain)))
        self.assertEqual(self.call_firmware(cpu, "tinf_uncompress", dest, length, source, len(compressed)), 0)
        self.assertEqual(cpu.mem_read(length, 4), word(len(plain)))
        self.assertEqual(cpu.mem_read(dest, len(plain)), plain)

    def test_write_pulses_leave_a_dark_gap_under_load(self):
        if "epd_label" in self.symbols and "led_duty_cycles" not in self.symbols:
            cpu = self.machine(self.image)
            self.assertEqual(self.reset(cpu), ["main"])
            pulses = []

            def led(emu, access, address, size, value, context):
                if value == 1 << 7:
                    pulses.append(address == 0x5000080c)

            cpu.hook_add(UC_HOOK_MEM_WRITE, led, begin=0x50000808, end=0x5000080c)
            for tick in range(121):
                self.call_firmware(cpu, "board_dfu_progress", tick + 1, 200)
                self.call_firmware(cpu, "SysTick_Handler")
            self.assertEqual(pulses, [True] * 60 + [False] * 60 + [True])
            return
        if not {"board_dfu_progress", "write_pulse_ticks", "led_duty_cycles"} <= self.symbols.keys():
            self.skipTest("requires a linked write indicator and status LED")
        cpu = self.machine(self.image)
        self.assertEqual(self.reset(cpu), ["main"])
        samples = []
        for tick in range(121):
            self.call_firmware(cpu, "board_dfu_progress", tick + 1, 200)
            self.call_firmware(cpu, "SysTick_Handler")
            samples.append(int.from_bytes(cpu.mem_read(self.symbols["led_duty_cycles"], 2), "little"))
        # Active-high and active-low boards have opposite PWM polarity.
        self.assertIn(samples[0], (0, 255))
        self.assertEqual(samples, [samples[0]] * 60 + [255 - samples[0]] * 60 + [samples[0]])
        if "write_percent" in self.symbols:
            self.assertEqual(cpu.mem_read(self.symbols["write_percent"], 4), word(60))

        if {"ui_state", "_systick_count"} <= self.symbols.keys():
            # Sample the middle of each 128 ms half-pulse. A stalled transfer
            # gets two pulses, a failure three, a committed handoff steady on.
            for state, pattern in ((2, "10100000"), (3, "10101000"), (10, "11111111")):
                cpu.mem_write(self.symbols["ui_state"], bytes([state]))
                for step, lit in enumerate(pattern):
                    cpu.mem_write(self.symbols["_systick_count"], word(64 + 128 * step))
                    self.call_firmware(cpu, "SysTick_Handler")
                    duty = int.from_bytes(cpu.mem_read(self.symbols["led_duty_cycles"], 2), "little")
                    self.assertEqual(duty, samples[0] if lit == "1" else 255 - samples[0])

    def glyphs(self, cpu, text, width):
        data = b"".join(cpu.mem_read(self.symbols["font8"] + (ord(c) - 32) * 6, 6) for c in text)
        self.assertLessEqual(len(data), width)
        return data.center(width, b"\0")

    def idle_modes(self, cpu):
        # A USB probe can switch to BLE without changing the DFU state.
        # The MeshCore USB lock follows its settings to the inactive volume.
        cpu.mem_map(0xe3000, 0x1000, UC_PROT_READ)
        cpu.mem_map(0xed000, 0x1000, UC_PROT_READ)
        for ble, locked in ((0, False), (1, False), (0, False), (1, True)):
            if locked:
                cpu.mem_write(0xed000 + 52, b"MCULOCK1")
            cpu.mem_write(self.symbols["_ota_dfu"], bytes([ble]))
            yield ble, locked
        if b"MC2MTS01" in self.image:
            cpu.mem_write(0xed000 + 52, bytes(8))
            cpu.mem_write(0xe3000 + 180, b"MCULOCK1")
            for ble in (0, 1):
                cpu.mem_write(self.symbols["_ota_dfu"], bytes([ble]))
                yield ble, bool(ble)

    def test_oled_mode_hints(self):
        required = {"oled_twim_transfer", "present", "_ota_dfu", "board_display_poll", "font8"}
        if not required <= self.symbols.keys():
            self.skipTest("requires a status OLED")
        cpu = self.machine(self.image)
        self.assertEqual(self.reset(cpu), ["main"])
        cpu.mem_write(self.symbols["present"], b"\x01")
        writes = []

        def transfer(emu, address, size, context):
            writes.append(emu.mem_read(emu.reg_read(UC_ARM_REG_R0), emu.reg_read(UC_ARM_REG_R1)))
            emu.reg_write(UC_ARM_REG_R0, 1)
            emu.reg_write(UC_ARM_REG_PC, emu.reg_read(UC_ARM_REG_LR))

        address = self.symbols["oled_twim_transfer"] & ~1
        cpu.hook_add(UC_HOOK_CODE, transfer, begin=address, end=address)
        for ble, locked in self.idle_modes(cpu):
            writes.clear()
            self.call_firmware(cpu, "board_display_poll")
            self.assertEqual(len(writes), 2)
            # RAK uses page 4 on its 64-pixel panel, Muzi uses page 9.
            hint = {0xb4: "BLE: No USB, RST x2", 0xb9: "BLE: Hold USER + RST"}[writes[0][1]]
            if ble:
                hint = "USB locked" if locked else (
                    "USB: Hold USER + RST" if writes[0][1] == 0xb9 else "USB: Tap RESET twice")
            self.assertEqual(writes[1], b"\x40" + self.glyphs(cpu, hint, 120))

    def test_display_spi_timeout_leaves_recovery_running(self):
        if "epd_label" in self.symbols and "display_failed" not in self.symbols:
            # Both variants pulse LEDs directly. Only the GPIO display omits the SPIM timeout latch.
            self.check_compact_epaper()
            return
        if "tft_cmd" not in self.symbols or "board_display_init" not in self.symbols:
            self.skipTest("requires the SPI display driver")
        for failed_transfer in (0, 1, 2):
            with self.subTest(failed_transfer=failed_transfer):
                self.check_display_transfer(failed_transfer)

    def check_compact_epaper(self):
        cpu = self.machine(self.image)
        self.assertEqual(self.reset(cpu), ["main"])
        pins = 0
        packets, bits, pulses = [], [], []

        def write(emu, access, address, size, value, context):
            nonlocal pins
            if address in (0x50000808, 0x5000080c) and value == 1 << 7:
                pulses.append(address == 0x5000080c)  # Active-low green LED on P1.07.
            if address not in (0x50000508, 0x5000050c):
                return
            pins = pins | value if address == 0x50000508 else pins & ~value
            if value == 1 << 19 and pins & value:  # Sample MOSI on rising SCK.
                self.assertFalse(pins & (1 << 22))
                bits.append((pins >> 20) & 1)
                if len(bits) == 8:
                    byte = sum(bit << (7 - i) for i, bit in enumerate(bits))
                    bits.clear()
                    if pins & (1 << 21):
                        packets[-1][1].append(byte)
                    else:
                        packets.append((byte, bytearray()))

        cpu.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x50000508, end=0x5000080c)
        for mode in (1, 2):
            cpu.mem_write(self.symbols["epd_label"], bytes([mode]))
            cpu.mem_write(self.symbols["_systick_count"], word(mode * 1000))
            packets.clear()
            # GPIO clocks both full 192x176 planes in software.
            self.call_firmware(cpu, "board_display_poll", count=9_000_000)
            self.assertFalse(bits)
            planes = [data for cmd, data in packets if cmd in (0x24, 0x26)]
            glyphs = cpu.mem_read(self.symbols["dfu_wait_labels"] + 42 * (mode - 1), 42)
            expected = bytearray(b"\xff" * (24 * 176))
            for y in range(28):
                for x in range(168):
                    if glyphs[x // 4] & (1 << (y // 4)):
                        expected[24 * (74 + y) + (x + 12) // 8] &= ~(128 >> ((x + 12) % 8))
            self.assertEqual(planes, [expected, expected])
        for tick in range(121):
            self.call_firmware(cpu, "board_dfu_progress", tick + 1, 200)
            self.call_firmware(cpu, "SysTick_Handler")
        self.assertEqual(pulses, [True] * 60 + [False] * 60 + [True])

    def check_display_transfer(self, failed_transfer):
        cpu = self.machine(self.image)
        self.assertEqual(self.reset(cpu), ["main"])
        spim = 0x40003000
        start, stop, stopped, end, enable = [spim + offset for offset in (0x10, 0x14, 0x104, 0x118, 0x500)]
        cpu.mem_write(enable, word(7))
        starts, stops, lines = [], [], []

        def transfer(emu, access, address, size, value, context):
            if address == start:
                starts.append(value)
                pointer, length = struct.unpack("<II", emu.mem_read(spim + 0x544, 8))
                if length > 4:
                    lines.append(emu.mem_read(pointer, length))
                if len(starts) != failed_transfer:
                    emu.mem_write(end, word(1))
            elif address == stop:
                stops.append(value)
                # Also exercise a peripheral that never acknowledges STOP.
                if failed_transfer == 2:
                    emu.mem_write(stopped, word(1))

        cpu.hook_add(UC_HOOK_MEM_WRITE, transfer, begin=start, end=stop)

        for _ in range(2):
            self.call_firmware(cpu, "tft_cmd", 0x36, SRAM + 4, 1)
        if failed_transfer:
            self.assertEqual(stops, [1])
            self.assertEqual(cpu.mem_read(enable, 4), word(0))
            self.assertEqual(self.call_firmware(cpu, "board_display_init"), 0)
            self.assertEqual(len(starts), failed_transfer)
        else:
            self.assertEqual(len(starts), 4)
            self.assertFalse(stops)

        required = {"board_dfu_progress", "board_display_poll", "display_present", "font8", "_systick_count"}
        if not required <= self.symbols.keys():
            return
        cpu.mem_write(self.symbols["display_present"], b"\x01")
        epaper = "epd_label" in self.symbols

        def check_text(text):
            # Decode the actual monochrome glyphs from SPI pixel data.
            if failed_transfer:
                self.assertEqual(len(starts), failed_transfer)
                return
            if epaper:
                # The two 192x176 planes store black as a cleared bit, MSB first.
                self.assertEqual(len(lines), 2 * 176)
                self.assertEqual(lines[:176], lines[176:])
                columns = self.glyphs(cpu, text, 192)
                for bit, row in enumerate(lines[136:144]):
                    pixels = "".join("0" if c & (1 << bit) else "1" for c in columns)
                    self.assertEqual(row, int(pixels, 2).to_bytes(24, "big"))
                return
            self.assertEqual(len(lines), 8)
            columns = self.glyphs(cpu, text, 150)
            for bit, row in enumerate(lines):
                expected = b"".join(b"\xff\xff" if c & (1 << bit) else b"\0\0" for c in columns)
                self.assertEqual(row, expected)

        if "dfu_usb_countdown" in self.symbols and not epaper:
            for seconds in (30, 19, 1):
                cpu.mem_write(self.symbols["dfu_usb_countdown"], bytes([seconds]))
                lines.clear()
                self.call_firmware(cpu, "board_display_poll")
                check_text(f"USB data? BLE in {seconds:02d}s")
            cpu.mem_write(self.symbols["dfu_usb_countdown"], bytes([0]))

        if "_ota_dfu" in self.symbols:
            for tick, (ble, locked) in enumerate(self.idle_modes(cpu)):
                if epaper:
                    cpu.mem_write(self.symbols["epd_label"], bytes([1 + ble]))
                    cpu.mem_write(self.symbols["_systick_count"], word(tick * 1000))
                lines.clear()
                self.call_firmware(cpu, "board_display_poll")
                hint = "USB: Hold USER, tap RESET" if ble else "BLE: Hold USER, tap RESET"
                check_text("USB locked" if locked else hint)
                lines.clear()
                self.call_firmware(cpu, "board_display_poll")
                self.assertFalse(lines)
        if epaper:
            return

        for elapsed, percent, text in ((0, 10, "WRITING"), (2000, 25, "WRITE  12kB/s ~   6s"), (2200, 100, "")):
            lines.clear()
            cpu.mem_write(self.symbols["_systick_count"], word(elapsed))
            self.call_firmware(cpu, "board_dfu_progress", percent * 1000, 100000)
            self.call_firmware(cpu, "board_display_poll")
            if failed_transfer:
                self.assertEqual(len(starts), failed_transfer)
                continue
            bar = lines[-4:]
            del lines[-4:]
            self.assertEqual(len(bar), 4)
            width = len(bar[0]) // 2
            self.assertIn(width, (140, 200, 220))
            filled = width * percent // 100
            expected = b"\xff\xff" * filled + b"\x18\x18" * (width - filled)
            self.assertEqual(bar, [expected] * 4)
            if text:
                check_text(text)

        if "board_dfu_status" in self.symbols:
            for state, text in ((11, "VERIFYING"), (3, "UPDATE FAILED"), (1, "BLE CONNECTED"),
                                (2, "TIMED OUT"), (4, "LINK LOST"), (5, "BLE START FAILED"),
                                (6, "NO SPACE"), (7, "CHECKSUM FAILED"), (8, "BLE STALLED"),
                                (12, "RESTARTING"), (13, "VERIFIED - REBOOTING")):
                lines.clear()
                self.call_firmware(cpu, "board_dfu_status", state)
                self.call_firmware(cpu, "board_display_poll")
                check_text(text)

    def test_inherited_watchdog_serviced_while_unpacking(self):
        # A long overlapping match must service the watchdog even while
        # copying. Its deliberately short output must stop before main.
        stored = b'x' * 10000
        payload = pack_boot_code.pack(stored)
        offset = self.symbols["__packed_start"] - FLASH
        stored_image = bytearray(self.image)
        stored_image[offset:offset + len(payload)] = payload
        for label, image, size, expected in [
            ('packed firmware', self.image, len(self.code), 'main'),
            ('long match', stored_image, len(stored), 'system-reset'),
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
        self.assertTrue(all(0 <= b - a <= 4096 for a, b in zip(offsets, [*offsets[1:], size])))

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
