"""Package the full plugin host for the pinned JP DISPLAY and MAIN baselines."""

from hashlib import sha256
from pathlib import Path
import struct
import sys
import zlib

from elftools.elf.elffile import ELFFile

PATCH = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PATCH))
from build_ft8_main import pack_image, read_linked_payload, sfl_codec  # noqa: E402
from build_ft8_menu import (  # noqa: E402
    HOLE_OFFSET, HOOKS, IMAGE_BASE, LIVE_HOOK, RADIO_HOOKS, STOCK_HASH, TAIL_OFFSET,
    TX_HOOKS, branch_hooks, label_hooks,
)
from sq9pd_apply import apply_sq9pd_display  # noqa: E402

STOCK_DIR = PATCH.parent / "work/fw"
DISPLAY = "FTX-1_DISPLAY_V0110.SFL"
MAIN = "FTX-1_MAIN_V0113.SFL"
DISPLAY_HASH = "962fda27ae2f0a0deedb039b868a545ef0f6736b686c266e19f231dbe3973bba"
MAIN_HASH = "de02ce415b37ca6621ed0bac2f8e7bd63d45f3022a62868598950502ed033f5c"
HEADER_SIZE = 0x240
CRC_SALT = bytes.fromhex("8f93c635")
STAGE1_LIMIT = 0x12F14A
COPY_LIMIT = 0x2D0000
APP_POOL = 0x2BC808
PROTECTED = (
    (0, 0x2B40),             # boot/recovery and slot selection
    (0x580C, 0x6C50),       # NOR wrappers and dispatch
    (0xF898, 0xF8C0),       # factory copy routine
    (0x14140, 0x1415C),     # shutdown guard
    (0x15B44, 0x15BA4),     # config initialization
    (0x23F74, 0x23F78),     # label gate
    (0xCA62C, 0xCA630),     # DISPLAY updater entry
    (APP_POOL, APP_POOL + 4),
)


def read_baseline(name, expected):
    blob = (STOCK_DIR / name).read_bytes()
    actual = sha256(blob).hexdigest()
    if actual != expected:
        raise ValueError(f"{name}: expected SHA-256 {expected}, got {actual}")
    return blob


def decode_display(blob, codec):
    encrypted = blob[HEADER_SIZE:]
    tag, size, crc = blob[0x200:HEADER_SIZE].split()
    if (tag != b"PC" or int(size) != len(blob) or
            int(crc, 16) != zlib.crc32(encrypted + CRC_SALT)):
        raise ValueError("Invalid DISPLAY SFL header, size, or CRC")
    return bytes(codec.decode_bytes(encrypted, 0))


def read_stock_display():
    blob = read_baseline(DISPLAY, DISPLAY_HASH)
    decoded = decode_display(blob, sfl_codec())
    if sha256(decoded).hexdigest() != STOCK_HASH:
        raise ValueError("Unexpected unpacked DISPLAY V01-10 baseline")
    return blob, decoded


def read_stock_main():
    return read_baseline(MAIN, MAIN_HASH)


def display_payload(stock, elf):
    stage1 = elf.get_section_by_name(".stage1")
    tail = elf.get_section_by_name(".payload")
    if (stage1["sh_addr"] != IMAGE_BASE + HOLE_OFFSET or
            not 0 < stage1["sh_size"] <= STAGE1_LIMIT - HOLE_OFFSET):
        raise ValueError("DISPLAY stage1 exceeds its verified reuse range")
    if (tail["sh_addr"] != IMAGE_BASE + TAIL_OFFSET or
            not 0 < tail["sh_size"] <= COPY_LIMIT - TAIL_OFFSET or len(stock) > TAIL_OFFSET):
        raise ValueError("DISPLAY tail exceeds the stock boot copy window")
    for section in elf.iter_sections():
        if section["sh_flags"] & 2 and section["sh_size"] and section.name not in (".stage1", ".payload"):
            raise ValueError(f"Unexpected loadable DISPLAY section {section.name}")

    image = apply_sq9pd_display(bytearray(stock))
    end = HOLE_OFFSET + stage1["sh_size"]
    if image[HOLE_OFFSET:end] != b"\xff" * stage1["sh_size"]:
        raise ValueError("Unexpected original bytes in the DISPLAY stage1 range")
    image[HOLE_OFFSET:end] = stage1.data()
    image.extend(bytes(TAIL_OFFSET - len(image)))
    image.extend(tail.data())
    patches = HOOKS + (LIVE_HOOK,) + RADIO_HOOKS + TX_HOOKS
    hooks = branch_hooks(elf, patches, vectors=True) + label_hooks(elf, mode_plugins=True)
    for spec in hooks[1::2]:
        offset, original, replacement = spec.split(":")
        start = int(offset, 0)
        old, new = bytes.fromhex(original), bytes.fromhex(replacement)
        end = start + len(old)
        if len(old) != len(new) or image[start:end] != old:
            raise ValueError(f"DISPLAY hook original-byte mismatch at {offset}")
        image[start:end] = new
    for start, end in PROTECTED:
        if image[start:end] != stock[start:end]:
            raise ValueError(f"DISPLAY protected range changed at {IMAGE_BASE + start:#x}")
    if struct.unpack_from("<I", image, APP_POOL) != (0x60000,):
        raise ValueError("Expected the original 384 KiB DISPLAY application pool")
    return bytes(image)


def pack_display(blob, stock, build):
    with (build / "ft8_rx.elf").open("rb") as stream:
        payload = display_payload(stock, ELFFile(stream))
    codec = sfl_codec()
    encrypted = codec.encode_bytes(payload, 0)
    size = HEADER_SIZE + len(encrypted)
    crc = zlib.crc32(encrypted + CRC_SALT)
    footer = f"PC              {size:<16}{crc:08X}{'':22}\r\n".encode("ascii")
    output = blob[:0x200] + footer + encrypted
    if decode_display(output, codec) != payload:
        raise ValueError("DISPLAY SFL payload did not round-trip")
    (build / "FTX-1" / DISPLAY).write_bytes(output)
    print(f"{DISPLAY}: {len(output)} B, SHA-256 {sha256(output).hexdigest()}")


def pack_main(blob, build):
    payload, c2, edits = read_linked_payload(build / "ft8_main.elf", mode_plugins=True)
    pack_image(blob, build / "FTX-1" / MAIN, payload, c2, edits)
