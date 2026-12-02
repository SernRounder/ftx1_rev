"""Build the FXP-enabled MAIN V01-13 SFL image (stock JP/CHN/USA or USA/MARS wideband)."""

import argparse
import hashlib
import struct
import subprocess
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parent.parent
PATCH_DIR = ROOT / "patch"
if str(PATCH_DIR) not in sys.path:
    sys.path.insert(0, str(PATCH_DIR))

from build_ft8_main import (  # noqa: E402
    BASES,
    C2_CODE,
    C2_LIMIT,
    C4_CODE,
    C4_LIMIT,
    MAIN_APP_LIMIT,
    MAIN_CODE,
    STOCK_ZERO_END,
    branch,
    pack_image,
)
from sq9pd_apply import load_sq9pd_data  # noqa: E402

FXP_FW_DIR = Path(__file__).resolve().parent / "firmware"
FXP_RAM_LIMIT = 0x3F914  # 0x3F870 + sizeof(struct fxp_main_session) = 164 B

HOOKS = (
    (0xFFF0CC47, "05e983f9", True, "_fxp_main_timer"),
    (0xFFEA12FB, "05c2630b", True, "_fxp_main_service"),
    (0xFFED60CB, "399b082e22", False, "fxp_main_command_hook"),
    (0xFFED7AF1, "fecef16c41", True, "fxp_main_voice_status_hook"),
    (0xFFED7F3F, "b981fbe27cb40100660ffe0e1f", True, "fxp_main_status_hook"),
    (0xFFF0D076, "05a223ff", True, "_fxp_main_swr_open_hook"),
    (0xFFF0ED42, "0414efff", False, "fxp_custom_key_by_id_hook"),
    (0xFFF0EDC5, "0451daff", False, "fxp_custom_key_by_code_hook"),
    (0xFFF004F3, "04c5db00", False, "fxp_custom_softkey_enable_hook"),
    (0xFFF0F1CE, "04dff0ff", False, "fxp_custom_softkey_fmt_hook"),
)

# Single custom PLUGINS button (0xEE): sq9pd's 70 IDs + 0xEE = 71 entries (max index 70)
BTN_COUNT_EDITS = (
    (0xFFF0C7F6, "755346", "755347"),  # cmp #70, r3 -> cmp #71, r3
    (0xFFF0CFEE, "755146", "755147"),  # cmp #70, r1 -> cmp #71, r1
    (0xFFF0D03E, "755446", "755447"),  # cmp #70, r4 -> cmp #71, r4
    (0xFFF0D0B7, "754245", "754246"),  # mov.l #69, r2 -> mov.l #70, r2
)


def compile_fxp_main(toolchain: Path, build_dir: Path):
    build_dir.mkdir(parents=True, exist_ok=True)

    def run(program: str, *args):
        exe = toolchain / f"rx-elf-{program}.exe"
        subprocess.run([str(exe), *map(str, args)], check=True)

    asm = build_dir / "fxp_main.s"
    obj = build_dir / "fxp_main.o"
    hooks = build_dir / "fxp_main_hooks.o"
    elf = build_dir / "fxp_main.elf"

    run(
        "gcc",
        "-S",
        "-Os",
        "-fno-tree-tail-merge",
        "-fno-tree-dominator-opts",
        "-fno-tree-reassoc",
        "-fno-jump-tables",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-ffreestanding",
        "-fno-unwind-tables",
        "-I",
        str(FXP_FW_DIR),
        str(FXP_FW_DIR / "fxp_main.c"),
        "-o",
        str(asm),
    )
    run("as", str(asm), "-o", str(obj))
    run("as", str(FXP_FW_DIR / "fxp_main_hooks.S"), "-o", str(hooks))
    run("ld", "--relax", "-T", str(FXP_FW_DIR / "fxp_main.ld"), str(hooks), str(obj), "-o", str(elf))

    with elf.open("rb") as f:
        ef = ELFFile(f)
        payload = ef.get_section_by_name(".payload")
        c2 = ef.get_section_by_name(".c2")
        if payload["sh_addr"] != MAIN_CODE:
            raise ValueError("Unexpected MAIN payload address")
        if not payload["sh_size"] or MAIN_CODE + payload["sh_size"] > MAIN_APP_LIMIT:
            raise ValueError(
                f"FXP MAIN payload ({payload['sh_size']} B) exceeds limit ({MAIN_APP_LIMIT - MAIN_CODE} B)"
            )
        if not c2 or c2["sh_addr"] != C2_CODE:
            raise ValueError("Unexpected C2 payload address")
        if not c2["sh_size"] or C2_CODE + c2["sh_size"] > C2_LIMIT:
            raise ValueError(
                f"FXP C2 payload ({c2['sh_size']} B) exceeds limit ({C2_LIMIT - C2_CODE} B)"
            )
        for sec in ef.iter_sections():
            if sec.name not in (".payload", ".c2", ".c4") and (sec["sh_flags"] & 2) and sec["sh_size"]:
                raise ValueError(f"Unexpected loadable section {sec.name}")

        c4 = ef.get_section_by_name(".c4")
        if not c4 or c4["sh_addr"] != C4_CODE or not 0 < c4["sh_size"] <= C4_LIMIT - C4_CODE:
            raise ValueError("Unexpected C4 payload address or size")
        c4_data = c4.data()
        payload_data = payload.data()
        c2_data = c2.data()
        symtab = ef.get_section_by_name(".symtab")

        edits = {
            STOCK_ZERO_END: (struct.pack("<I", 0x3F440), struct.pack("<I", FXP_RAM_LIMIT))
        }
        for address, expected, link, symbol in HOOKS:
            original = bytes.fromhex(expected)
            target = symtab.get_symbol_by_name(symbol)[0]["st_value"]
            in_main = MAIN_CODE <= target < MAIN_CODE + len(payload_data)
            in_c2 = C2_CODE <= target < C2_CODE + len(c2_data)
            if not (in_main or in_c2):
                raise ValueError(f"{symbol} ({target:#x}) outside MAIN/C2 payloads")
            edits[address] = (original, branch(address, target, link, len(original)))

        btn_table = symtab.get_symbol_by_name("_fxp_custom_btn_table")[0]["st_value"]
        count = 71
        if not C2_CODE <= btn_table <= C2_CODE + len(c2_data) - count:
            raise ValueError(f"_fxp_custom_btn_table ({btn_table:#x}) outside C2 payload")
        expected_table = bytes.fromhex(load_sq9pd_data()["main"]["button_table_70_hex"]) + b"\xee"
        actual_table = c2_data[btn_table - C2_CODE : btn_table - C2_CODE + count]
        if actual_table != expected_table:
            raise ValueError("Unexpected 71-entry custom button table contents")
        if btn_table < 0xFF800000:
            raise ValueError(f"C2 table address {btn_table:#x} cannot be sign-extended from 24 bits")
        edits[0xFFF0CFF5] = (
            bytes.fromhex("fbe22ae6f0ff"),
            b"\xfb\xe2" + struct.pack("<I", btn_table),
        )
        edits[0xFFF0D297] = (
            bytes.fromhex("fbee2ae6f0"),
            b"\xfb\xee" + btn_table.to_bytes(4, "little")[:3],
        )
        for address, old_hex, new_hex in BTN_COUNT_EDITS:
            edits[address] = (bytes.fromhex(old_hex), bytes.fromhex(new_hex))

        return payload_data, c2_data, c4_data, edits


def build_main_sfl(baseline_path: Path, out_path: Path, toolchain: Path, build_dir: Path) -> None:
    baseline = baseline_path.read_bytes()
    if hashlib.sha256(baseline).hexdigest() not in BASES:
        raise ValueError(f"Unsupported MAIN V01-13 baseline: {baseline_path}")
    payload_data, c2_data, c4_data, edits = compile_fxp_main(toolchain, build_dir)
    pack_image(baseline, out_path, payload_data, c2_data, edits, c4_payload=c4_data)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--baseline", type=Path, default=ROOT / "work/fw/FTX-1_MAIN_V0113.SFL")
    ap.add_argument("--toolchain", type=Path, default=ROOT / "work/tools/ftx1-gnurx/selected/bin")
    ap.add_argument("--build-dir", type=Path, default=ROOT / "work/fxp_build/main")
    ap.add_argument("-o", "--out", type=Path, required=True)
    args = ap.parse_args()
    build_main_sfl(args.baseline, args.out, args.toolchain, args.build_dir)


if __name__ == "__main__":
    main()
