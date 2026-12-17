"""Pack the nRF52840 bootloader ELF before HEX/BIN manifest and UF2 packaging."""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

try:
    from elftools.elf.elffile import ELFFile
except ImportError as exc:
    raise SystemExit("Packed bootloader builds require pyelftools. "
                     "Install it with python -m pip install -r tools/requirements-packed.txt") from exc


def encode_thumb_calls(raw):
    """ARM Thumb BCJ filter. Equal call targets get equal 22-bit immediates."""
    encoded = bytearray(raw)
    pos = 0
    while pos + 4 <= len(encoded):
        first, second = struct.unpack_from("<HH", encoded, pos)
        if first & 0xf800 == 0xf000 and second & 0xf800 == 0xf800:
            offset = ((first & 0x7ff) << 11) | (second & 0x7ff)
            target = offset + pos // 2 + 2
            struct.pack_into("<HH", encoded, pos, 0xf000 | ((target >> 11) & 0x7ff),
                             0xf800 | (target & 0x7ff))
            pos += 4
        else:
            pos += 2
    return bytes(encoded)


def pack(raw, *, thumb_calls=False, level=10):
    filtered = encode_thumb_calls(raw) if thumb_calls else raw
    upkr = shutil.which("upkr")
    if not upkr:
        raise SystemExit("Install the host packer with cargo install --git https://github.com/mikecarper/upkr --rev 89e489c18e47cda1d95c9c3e7394646c61a17cfa --locked --force upkr")
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "code").write_bytes(filtered)
        for args in (["-l", str(level), "code", "packed"], ["-u", "packed", "decoded"]):
            result = subprocess.run([upkr, "--nrf52", *args], cwd=root, capture_output=True)
            if result.returncode:
                raise RuntimeError(f"Upkr {args[0]} failed: {result.stderr.decode(errors='replace')}")
        compressed = (root / "packed").read_bytes()
        if not 0 < len(compressed) <= 0xffff or (root / "decoded").read_bytes() != filtered:
            raise ValueError("invalid Upkr stream for packed bootloader")
    return struct.pack("<IH", zlib.crc32(raw), len(compressed)) + compressed


def load_sections(elf):
    """Snapshot programmed sections by physical address, including the RAM initializers."""
    loads = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD" and s["p_filesz"]]
    sections = {}
    for section in elf.iter_sections():
        if not section["sh_flags"] & 2 or section["sh_type"] == "SHT_NOBITS" or not section["sh_size"]:
            continue
        segment, = [s for s in loads if s.section_in_segment(section)]
        address = segment["p_paddr"] + section["sh_offset"] - segment["p_offset"]
        sections[section.name] = (address, section.data())
    return sections


def pack_elf(path, objcopy):
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        expected = load_sections(elf)
        _, raw = expected.pop(".ram_code")
        symbols = elf.get_section_by_name(".symtab")
        thumb_calls = bool(symbols.get_symbol_by_name("packed_boot_restore_thumb_calls"))
        start, limit = (symbols.get_symbol_by_name(name)[0]["st_value"]
                        for name in ("__packed_start", "__packed_limit"))
        boot = elf.get_section_by_name(".flash_entry")["sh_addr"]
    payload = pack(raw, thumb_calls=thumb_calls)
    end = start + len(payload)
    if raw and end > limit:
        payload = pack(raw, thumb_calls=thumb_calls, level=11)
        end = start + len(payload)
    if not raw or end > limit:
        raise ValueError(f"invalid packed image: {len(raw)} code bytes, {end - boot} flash bytes "
                         f"used, {limit - boot} available")

    with tempfile.TemporaryDirectory(dir=path.parent) as temp:
        packed = Path(temp) / "packed.bin"
        if expected[".packed_image"][0] != start or len(expected[".packed_image"][1]) != limit - start:
            raise ValueError("packed slot does not match the linked flash boundaries")
        padded = payload.ljust(limit - start, b"\xff")
        expected[".packed_image"] = (start, padded)
        packed.write_bytes(padded)
        output = Path(temp) / path.name
        # The linker counted the resident code and data before compression.
        # Publish the final executable usage for tools that inspect these symbols.
        used = end - boot
        code_used = used - len(expected[".data"][1])
        subprocess.run([objcopy, "--set-section-flags", ".ram_code=readonly,code,contents",
                        "--update-section", f".packed_image={packed}",
                        "--strip-symbol", "CodeFlashUsed", "--add-symbol", f"CodeFlashUsed={code_used},global",
                        "--strip-symbol", "TotalFlashUsed", "--add-symbol", f"TotalFlashUsed={used},global",
                        path, output], check=True)
        with output.open("rb") as stream:
            elf = ELFFile(stream)
            if load_sections(elf) != expected or elf.get_section_by_name(".ram_code").data() != raw:
                raise ValueError("objcopy moved or changed firmware sections")
            for segment in elf.iter_segments():
                size, addr = segment["p_filesz"], segment["p_paddr"]
                if segment["p_type"] == "PT_LOAD" and size and not (
                    boot <= addr <= 0xFE000 - size or 0x10001014 <= addr <= 0x1000101C - size
                ):
                    raise ValueError(f"unexpected load segment at {addr:#x}, size {size:#x}")
        output.replace(path)
    print(f"Packed bootloader: {end - boot:,} executable flash bytes, {limit - end:,} free "
          f"({len(raw):,} SRAM code bytes stored in {len(payload):,} flash bytes)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("objcopy")
    args = parser.parse_args()
    pack_elf(args.elf, args.objcopy)
