#!/usr/bin/env python3
"""FXP V2.0 .FXP ELF packager, CRC32 sealer, and inspector."""

from __future__ import annotations

import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

from elftools.elf.elffile import ELFFile
from PIL import Image, ImageDraw


FXP_MAGIC = 0x32505846  # "FXP2"
FXP_FORMAT_VERSION = 3
FXP_ABI_VERSION = 0x0200

FXP_PLUGIN_LOAD_BASE = 0x60100000
FXP_PLUGIN_MAX_IMAGE = 384 * 1024  # 384 KiB max elastic slot

MANIFEST_FMT = "<IHH20s28s16s12s52sHH5I16H288s8I"
assert struct.calcsize(MANIFEST_FMT) == 512

CATEGORIES = {
    "modem": 0,
    "decoder": 1,
    "analyzer": 2,
    "logger": 3,
    "utility": 4,
}


def rgb888_to_565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3)


def pack_fixed_cstr(text: str, size: int) -> bytes:
    raw = text.encode("ascii", errors="replace")[: size - 1]
    return raw + b"\x00" * (size - len(raw))


def generate_default_icon(category: int, title: str) -> tuple[list[int], bytes]:
    """Generate a 24x24 4bpp icon tailored to the plugin category."""
    img = Image.new("RGBA", (24, 24), (24, 30, 42, 255))
    d = ImageDraw.Draw(img)
    accent = [
        (0, 185, 255, 255),
        (60, 220, 120, 255),
        (255, 175, 20, 255),
        (190, 130, 255, 255),
        (220, 230, 245, 255),
    ][category % 5]
    d.rounded_rectangle((1, 1, 22, 22), radius=4, fill=(22, 32, 48, 255), outline=accent, width=1)
    if category == 0:
        bars = [4, 7, 11, 15, 10, 6]
        for i, bh in enumerate(bars):
            x = 4 + i * 3
            d.rectangle((x, 19 - bh, x + 1, 19), fill=accent if i != 2 else (255, 180, 32, 255))
        d.line([(4, 7), (8, 4), (12, 8), (16, 4), (19, 6)], fill=(255, 255, 255, 255), width=1)
    elif category == 2:
        d.line([(3, 15), (20, 15)], fill=(38, 175, 95, 255), width=1)
        pts = [(3, 6), (6, 11), (9, 15), (12, 18), (15, 14), (18, 9), (20, 5)]
        d.line(pts, fill=accent, width=2)
        d.rectangle((11, 17, 13, 19), fill=(255, 180, 32, 255))
    else:
        ch = (title[:1] or "F").upper()
        d.text((8, 6), ch, fill=accent)
    return encode_icon_24x24_4bpp(img)


def encode_icon_24x24_4bpp(img: Image.Image) -> tuple[list[int], bytes]:
    rgb = img.convert("RGB").resize((24, 24), Image.Resampling.BILINEAR)
    pal_img = rgb.quantize(colors=16, method=Image.Quantize.MEDIANCUT)
    raw_pal = pal_img.getpalette() or []
    palette_565 = []
    for i in range(16):
        r = raw_pal[i * 3] if i * 3 + 2 < len(raw_pal) else 0
        g = raw_pal[i * 3 + 1] if i * 3 + 2 < len(raw_pal) else 0
        b = raw_pal[i * 3 + 2] if i * 3 + 2 < len(raw_pal) else 0
        palette_565.append(rgb888_to_565(r, g, b))
    px = list(getattr(pal_img, "get_flattened_data", pal_img.getdata)())
    packed = bytearray(288)
    for y in range(24):
        for x in range(0, 24, 2):
            hi = px[y * 24 + x] & 0x0F
            lo = px[y * 24 + x + 1] & 0x0F
            packed[y * 12 + (x // 2)] = (hi << 4) | lo
    return palette_565, bytes(packed)


def extract_elf_payload(elf_path: Path, expected_base: int) -> tuple[bytes, int, bool]:
    """Extract contiguous flat code+data binary, BSS size, and is_arm32."""
    with elf_path.open("rb") as f:
        elf = ELFFile(f)
        is_arm32 = elf.header["e_machine"] == "EM_ARM"
        if is_arm32 and elf.header["e_entry"] != expected_base:
            raise ValueError(f"ELF entry {elf.header['e_entry']:#x} != load_base {expected_base:#x}")

        load_segs = [
            s for s in elf.iter_segments()
            if s["p_type"] == "PT_LOAD" and s["p_memsz"] > 0
        ]
        file_segs = [s for s in load_segs if s["p_filesz"] > 0]
        if not file_segs:
            raise ValueError("ELF contains no loadable PT_LOAD segments")

        min_addr = min(s["p_vaddr"] for s in file_segs)
        max_end = max(s["p_vaddr"] + s["p_filesz"] for s in file_segs)
        max_mem_end = max(s["p_vaddr"] + s["p_memsz"] for s in load_segs)
        if min_addr != expected_base:
            raise ValueError(f"ELF lowest PT_LOAD vaddr {min_addr:#x} != {expected_base:#x}")

        code_size = (max_end - min_addr + 3) & ~3
        mem_size = (max_mem_end - min_addr + 3) & ~3
        if mem_size > FXP_PLUGIN_MAX_IMAGE:
            raise ValueError(f"Plugin image + BSS ({mem_size} B) exceeds 384 KiB elastic slot ({FXP_PLUGIN_MAX_IMAGE} B)")

        image = bytearray(code_size)
        for seg in file_segs:
            off = seg["p_vaddr"] - min_addr
            data = seg.data()
            image[off : off + len(data)] = data

        bss_size = mem_size - code_size
    return bytes(image), bss_size, is_arm32


def validate_entry_table(code: bytes, load_base: int, is_arm32: bool) -> None:
    if not is_arm32:
        return
    if len(code) < 12:
        raise ValueError("Code image smaller than ARM32 V2.0 fxp_plugin_entry (12 B)")
    abi_ver, struct_size, on_main = struct.unpack_from("<3I", code, 0)
    if abi_ver != FXP_ABI_VERSION:
        raise ValueError(f"Plugin entry ABI {abi_ver:#x} != {FXP_ABI_VERSION:#x}")
    if struct_size != 12:
        raise ValueError(f"Unexpected ARM32 fxp_plugin_entry size {struct_size}")
    if on_main == 0:
        raise ValueError("Plugin on_main callback must not be NULL")
    target = on_main & ~1
    if not (load_base + 12 <= target < load_base + len(code)):
        raise ValueError(f"on_main {on_main:#x} outside loaded code [{load_base:#x}..{load_base + len(code):#x})")
    if not (on_main & 1) and (target & 3):
        raise ValueError(f"ARM on_main {on_main:#x} not 4-byte aligned")


def build_fxp(
    elf_path: Path,
    manifest_path: Path,
    out_path: Path,
    icon_path: Path | None = None,
) -> dict:
    meta = json.loads(manifest_path.read_text(encoding="utf-8"))
    load_base = int(meta.get("load_base", FXP_PLUGIN_LOAD_BASE))
    code, bss_size, is_arm32 = extract_elf_payload(elf_path, load_base)
    validate_entry_table(code, load_base, is_arm32)

    cat_raw = meta.get("category", "utility")
    category = CATEGORIES[str(cat_raw).lower()] if isinstance(cat_raw, str) else int(cat_raw)

    if icon_path is not None:
        palette_565, icon_bytes = encode_icon_24x24_4bpp(Image.open(icon_path))
    else:
        palette_565, icon_bytes = generate_default_icon(category, meta["title"])

    code_offset = 512
    payload = code
    payload_crc = zlib.crc32(payload) & 0xFFFFFFFF

    hdr_wo_crc = struct.pack(
        MANIFEST_FMT,
        FXP_MAGIC,
        FXP_FORMAT_VERSION,
        FXP_ABI_VERSION,
        pack_fixed_cstr(meta["id"], 20),
        pack_fixed_cstr(meta["title"], 28),
        pack_fixed_cstr(meta.get("author", "FTX-1 DEV"), 16),
        pack_fixed_cstr(meta.get("version", "2.0.0"), 12),
        pack_fixed_cstr(meta.get("summary", ""), 52),
        category,
        0,
        load_base,
        0,
        code_offset,
        len(code),
        bss_size,
        *palette_565,
        icon_bytes,
        0, 0, 0, 0, 0, 0,
        payload_crc,
        0,
    )
    header_crc = zlib.crc32(hdr_wo_crc[:-4]) & 0xFFFFFFFF
    header = hdr_wo_crc[:-4] + struct.pack("<I", header_crc)
    assert len(header) == 512

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(header + payload)
    return {
        "out": str(out_path),
        "total_bytes": 512 + len(payload),
        "code_bytes": len(code),
        "bss_bytes": bss_size,
        "header_crc32": f"{header_crc:#010x}",
        "payload_crc32": f"{payload_crc:#010x}",
    }


def inspect_fxp(fxp_path: Path) -> dict:
    raw = fxp_path.read_bytes()
    if len(raw) < 512:
        raise ValueError(f"{fxp_path} shorter than 512 B manifest")
    fields = struct.unpack_from(MANIFEST_FMT, raw, 0)
    magic, fmt_ver, abi_ver = fields[0], fields[1], fields[2]
    if magic != FXP_MAGIC:
        raise ValueError(f"Invalid FXP magic: {magic:#x}")
    if fmt_ver != FXP_FORMAT_VERSION or abi_ver != FXP_ABI_VERSION:
        raise ValueError(f"Unexpected V2.0 header versions: fmt={fmt_ver}, abi={abi_ver:#x}")
    calc_hdr_crc = zlib.crc32(raw[:508]) & 0xFFFFFFFF
    stored_hdr_crc = fields[-1]
    if calc_hdr_crc != stored_hdr_crc:
        raise ValueError(f"Header CRC mismatch: calc={calc_hdr_crc:#010x} != stored={stored_hdr_crc:#010x}")
    calc_pay_crc = zlib.crc32(raw[512:]) & 0xFFFFFFFF
    stored_pay_crc = fields[-2]
    if calc_pay_crc != stored_pay_crc:
        raise ValueError(f"Payload CRC mismatch: calc={calc_pay_crc:#010x} != stored={stored_pay_crc:#010x}")

    return {
        "id": fields[3].split(b"\x00", 1)[0].decode("ascii", "replace"),
        "title": fields[4].split(b"\x00", 1)[0].decode("ascii", "replace"),
        "author": fields[5].split(b"\x00", 1)[0].decode("ascii", "replace"),
        "version": fields[6].split(b"\x00", 1)[0].decode("ascii", "replace"),
        "summary": fields[7].split(b"\x00", 1)[0].decode("ascii", "replace"),
        "format_version": fmt_ver,
        "target_abi": f"{abi_ver:#06x}",
        "load_base": f"{fields[10]:#010x}",
        "code_offset": fields[12],
        "code_size": fields[13],
        "bss_size": fields[14],
        "crc_ok": True,
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_pack = sub.add_parser("pack", help="Pack an ELF + manifest into a V2.0 .FXP file")
    p_pack.add_argument("--elf", type=Path, required=True)
    p_pack.add_argument("--manifest", type=Path, required=True)
    p_pack.add_argument("--icon", type=Path, default=None, help="Optional PNG/BMP icon (converted to 24x24 4bpp)")
    p_pack.add_argument("-o", "--out", type=Path, required=True)

    p_ins = sub.add_parser("inspect", help="Verify CRCs and print V2.0 .FXP manifest stats")
    p_ins.add_argument("fxp_file", type=Path)

    args = ap.parse_args(argv)
    if args.cmd == "pack":
        info = build_fxp(args.elf, args.manifest, args.out, args.icon)
        print(json.dumps(info, indent=2))
    elif args.cmd == "inspect":
        print(json.dumps(inspect_fxp(args.fxp_file), indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
