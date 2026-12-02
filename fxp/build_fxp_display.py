"""Build the FXP v2.0 DISPLAY V01-10 firmware SFL (Exokernel: L2 MMU + L5 Double-Buffer + GFX/DSP)."""

import argparse
import hashlib
import json
import struct
import subprocess
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parent.parent
PATCH_DIR = ROOT / "patch"
FXP_DIR = Path(__file__).resolve().parent
FXP_FW_DIR = FXP_DIR / "firmware"
FXP_HOST_DIR = FXP_DIR / "host"
FXP_DSP_DIR = FXP_DIR / "dsp"

if str(PATCH_DIR) not in sys.path:
    sys.path.insert(0, str(PATCH_DIR))

from build_ft8_menu import (  # noqa: E402
    HOLE_OFFSET,
    IMAGE_BASE,
    STOCK_HASH,
    TAIL_OFFSET,
    VECTOR_OFFSET,
    ZIG,
    arm_branch,
    run as run_cmd,
)

HOOKS = (
    (0x038868, "eaa700eb", True,  "func_menu_tile"),
    (0x0232E0, "f0472de9", False, "fxp_touch"),
    (0x02387C, "578a02ea", False, "fxp_panel_hit"),
    (0x0438F4, "bff9ffeb", True,  "fxp_ui_loop_hook"),
    (0x043AE8, "2fb401fa", True,  "fxp_pre_swap"),
    (0x0128B0, "f0402de9", False, "fxp_key_send_hook"),
    (0x014EB0, "38402de9", False, "fxp_enc_hook"),
    (0x045170, "cfffffeb", True,  "fxp_audio_capture"),
    (0x0452B4, "c00086e5", False, "fxp_dma_tx_source"),
    (0x063DBC, "000081e5", False, "fxp_dma_tx_done"),
    (0x0C9D00, "55feffeb", True,  "fxp_uart_readback"),
    (0x07C448, "040084e5", False, "fxp_heap_hook"),
    (0x05FD48, "bb5c00eb", True,  "fxp_pool_hook"),
    (0x0448B8, "050050e3", False, "fxp_fb_get"),
    (0x04500C, "e07000eb", True,  "fxp_scope_capture"),
    (0x0BF700, "0010c0e5", False, "fxp_vfp_irq_sw"),
    (0x0BF880, "0000d0e5", False, "fxp_vfp_svc_sw"),
    (0x0BF9B4, "0040c0e5", False, "fxp_vfp_ext_sw"),
)


def read_display_sfl(sfl_path: Path) -> bytes:
    """Decode a DISPLAY V01-10 .SFL file back into its flat ARM image."""
    spec_path = ROOT / "work/tools/ft710-internals/decode_sfl.py"
    import importlib.util

    spec = importlib.util.spec_from_file_location("decode_sfl", spec_path)
    sfl = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(sfl)
    data = sfl_path.read_bytes()
    kind, _, offset, _ = sfl.detect_format(data)
    if kind != "display":
        raise ValueError(f"Expected DISPLAY SFL, got {kind}")
    return sfl.decode_bytes(data[offset:], 0)


def check_protected_regions(img: bytes, stock: bytes) -> None:
    """Assert zero bytes inside DISPLAY protected.json ranges were modified."""
    pjson = ROOT / "ftx1-firmware/baselines/DISPLAY/V0110/protected.json"
    if not pjson.exists():
        return
    meta = json.loads(pjson.read_text(encoding="utf-8"))
    entries = meta if isinstance(meta, list) else meta.get("regions", meta.get("protected", []))
    for item in entries:
        start_s = item.get("start") or item.get("begin")
        end_s = item.get("end") or item.get("limit")
        if start_s is None or end_s is None:
            continue
        start = int(start_s, 0) if isinstance(start_s, str) else int(start_s)
        end = int(end_s, 0) if isinstance(end_s, str) else int(end_s)
        off0 = start - IMAGE_BASE if start >= IMAGE_BASE else start
        off1 = end - IMAGE_BASE if end >= IMAGE_BASE else end
        if img[off0:off1] != stock[off0:off1]:
            name = item.get("name", f"{start:#x}..{end:#x}")
            raise ValueError(f"Protected DISPLAY region modified: {name} ({start:#x}..{end:#x})")


def _verify_soft_float_isr(obj_path: Path) -> None:
    """Ensure fxp_display.o contains no VFP/NEON instructions (safe for Plane 0 ISRs)."""
    from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs

    with obj_path.open("rb") as f:
        ef = ELFFile(f)
        symtab = ef.get_section_by_name(".symtab")
        map_by_shndx: dict[int, list[tuple[int, str]]] = {}
        if symtab is not None:
            for sym in symtab.iter_symbols():
                name = sym.name.split(".", 1)[0]
                if name in ("$a", "$t", "$d"):
                    shndx = sym["st_shndx"]
                    if isinstance(shndx, int):
                        map_by_shndx.setdefault(shndx, []).append((sym["st_value"], name))
        for spans in map_by_shndx.values():
            spans.sort(key=lambda x: x[0])

        cs_arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
        cs_thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        for shndx, sec in enumerate(ef.iter_sections()):
            if not (sec["sh_flags"] & 4):  # SHF_EXECINSTR
                continue
            code = sec.data()
            spans = map_by_shndx.get(shndx) or [(0, "$t")]
            for idx, (off0, kind) in enumerate(spans):
                off1 = spans[idx + 1][0] if idx + 1 < len(spans) else len(code)
                if kind == "$d" or off1 <= off0:
                    continue
                cs = cs_arm if kind == "$a" else cs_thumb
                for insn in cs.disasm(code[off0:off1], off0):
                    mnem = insn.mnemonic.lower()
                    if mnem.startswith("v"):
                        raise ValueError(
                            f"ISR safety violation: VFP/NEON insn '{insn.mnemonic} {insn.op_str}' "
                            f"found in soft-float object {obj_path.name} ({sec.name}+0x{insn.address:x})"
                        )


def build_display_sfl(out_path: Path, zig: Path = ZIG, build_dir: Path | None = None) -> None:
    stock_path = ROOT / "work/dec/display/display.bin"
    stock = stock_path.read_bytes()
    if hashlib.sha256(stock).hexdigest() != STOCK_HASH:
        raise ValueError(f"Unexpected DISPLAY baseline SHA-256 in {stock_path}")

    bdir = build_dir or (ROOT / "work/fxp_build/display")
    bdir.mkdir(parents=True, exist_ok=True)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    elf_path = bdir / "fxp_display.elf"
    hole_bin = bdir / "fxp_stage1.bin"
    tail_bin = bdir / "fxp_tail.bin"
    tail_img = bdir / "fxp_tail_padded.bin"

    common_flags = [
        "-ffreestanding",
        "-fno-builtin",
        "-fno-stack-protector",
        "-fno-unwind-tables",
        "-fno-zero-initialized-in-bss",
        "-ffunction-sections",
        "-fdata-sections",
        "-mstrict-align",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I", str(FXP_DIR / "include"),
        "-I", str(FXP_HOST_DIR),
        "-I", str(FXP_DSP_DIR),
        "-I", str(FXP_FW_DIR),
    ]

    soft_objs = []
    soft_srcs = [
        FXP_FW_DIR / "fxp_display.c",
        FXP_HOST_DIR / "fxp_font.c",
    ]
    for src in soft_srcs:
        obj = bdir / f"{src.stem}.o"
        run_cmd(
            zig, "cc",
            "-target", "thumb-freestanding-eabi",
            "-mcpu=cortex_a9",
            "-mfloat-abi=soft",
            "-Oz",
            *common_flags,
            "-c", src, "-o", obj,
        )
        soft_objs.append(obj)

    _verify_soft_float_isr(bdir / "fxp_display.o")

    neon_objs = []
    for src in (FXP_DSP_DIR / "fxp_dsp.c", FXP_HOST_DIR / "fxp_gfx.c"):
        obj = bdir / f"{src.stem}.o"
        run_cmd(
            zig, "cc",
            "-target", "thumb-freestanding-eabihf",
            "-mcpu=cortex_a9",
            "-mfpu=neon",
            "-mfloat-abi=softfp",
            "-ffp-contract=off",
            "-Oz",
            *common_flags,
            "-c", src, "-o", obj,
        )
        neon_objs.append(obj)

    hooks_obj = bdir / "fxp_display_hooks.o"
    run_cmd(
        zig, "cc",
        "-target", "arm-freestanding-eabihf",
        "-mcpu=cortex_a9",
        "-marm",
        "-mfpu=neon",
        "-mfloat-abi=softfp",
        "-g",
        "-c", FXP_FW_DIR / "fxp_display_hooks.S", "-o", hooks_obj,
    )

    run_cmd(
        zig, "cc",
        "-target", "arm-freestanding-eabi",
        "-nostdlib",
        f"-Wl,-T,{FXP_FW_DIR / 'fxp_display.ld'}",
        "-Wl,-e,fxp_display_entry",
        "-Wl,--gc-sections",
        "-Wl,--no-undefined",
        hooks_obj,
        *soft_objs,
        *neon_objs,
        "-o", elf_path,
    )

    run_cmd(zig, "objcopy", "-O", "binary", "-j", ".stage1", elf_path, hole_bin)
    run_cmd(zig, "objcopy", "-O", "binary", "-j", ".payload", elf_path, tail_bin)

    hole_bytes = hole_bin.read_bytes()
    tail_bytes = tail_bin.read_bytes()

    with elf_path.open("rb") as f:
        ef = ELFFile(f)
        s1 = ef.get_section_by_name(".stage1")
        s2 = ef.get_section_by_name(".payload")
        if s1["sh_addr"] != IMAGE_BASE + HOLE_OFFSET or len(hole_bytes) > 10970:
            raise ValueError(f"Invalid .stage1 size/addr: {len(hole_bytes)} B @ {s1['sh_addr']:#x}")
        if s2["sh_addr"] != IMAGE_BASE + TAIL_OFFSET or len(tail_bytes) > 0xD040:
            raise ValueError(f"Invalid .payload size/addr: {len(tail_bytes)} B @ {s2['sh_addr']:#x}")

        symtab = ef.get_section_by_name(".symtab")
        hooks = []
        for idx, (offset, expected, link, name) in enumerate(HOOKS):
            vec_sym = symtab.get_symbol_by_name(f"vector_{name}")[0]
            addr = vec_sym["st_value"]
            if addr != IMAGE_BASE + TAIL_OFFSET + VECTOR_OFFSET + 4 * idx:
                raise ValueError(f"Unexpected vector slot {idx} for {name}: {addr:#x}")
            br = arm_branch(IMAGE_BASE + offset, addr, link)
            hooks.extend(("--hook", f"{offset:#x}:{expected}:{br.hex()}"))

        lbl_addr = symtab.get_symbol_by_name("fxp_custom_label")[0]["st_value"]
        trampoline = bytes.fromhex("dff800f0") + struct.pack("<I", lbl_addr)
        hooks.extend(
            (
                "--hook",
                "0xc04d6:092b:0f2b",
                "--hook",
                f"0x1f3a8:bcf1080f03d80349:{trampoline.hex()}",
            )
        )

    tail_img.write_bytes(bytes(TAIL_OFFSET - len(stock)) + tail_bytes)
    subprocess.run(
        [
            sys.executable,
            "-B",
            str(PATCH_DIR / "merge_display.py"),
            "--payload",
            f"{hole_bin}@{HOLE_OFFSET:#x}",
            "--s2",
            str(tail_img),
            *hooks,
            "-o",
            str(out_path),
        ],
        check=True,
    )

    final_img = read_display_sfl(out_path)
    check_protected_regions(final_img, stock)
    print(
        f"[+] {out_path.name}: stage1={len(hole_bytes)}/10970 B, "
        f"tail={len(tail_bytes)}/{0xD040} B, protected.json OK, "
        f"SHA-256={hashlib.sha256(final_img).hexdigest()}"
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--zig", type=Path, default=ZIG)
    ap.add_argument("--build-dir", type=Path)
    ap.add_argument("-o", "--out", type=Path, default=ROOT / "work/fxp_build/FTX-1_DISPLAY_V0110.SFL")
    args = ap.parse_args()
    build_display_sfl(args.out, zig=args.zig, build_dir=args.build_dir)


if __name__ == "__main__":
    main()
