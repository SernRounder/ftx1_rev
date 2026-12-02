#!/usr/bin/env python3
"""Build ONLY outputs/fxp-v2.1-dev/sd/FTX-1/PLUGINS/CW.FXP (ABI 0x0201 / FXP2)."""

from __future__ import annotations

import os
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
FXP_DIR = ROOT / "fxp"
CW_DIR = Path(__file__).resolve().parent
PATCH_PAYLOAD = ROOT / "patch/payload"
ZIG = ROOT / "work/tools/zig-x86_64-windows-0.14.1/zig.exe"
SDK_OUT = ROOT / "outputs/fxp-v2.1-dev/sdk"
OUT_FXP = ROOT / "outputs/fxp-v2.1-dev/sd/FTX-1/PLUGINS/CW.FXP"


def build_cw_v2(out_fxp: Path, bdir: Path, sdk_libs: tuple[Path, Path]) -> None:
    bdir.mkdir(parents=True, exist_ok=True)
    elf = bdir / "cw_skimmer.elf"

    common_arm = [
        str(ZIG),
        "cc",
        "-target", "thumb-freestanding-eabihf",
        "-mcpu=cortex_a9",
        "-mfpu=neon",
        "-mfloat-abi=softfp",
        "-ffp-contract=off",
        "-mstrict-align",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-stack-protector",
        "-fno-unwind-tables",
        "-ffunction-sections",
        "-fdata-sections",
        "-DCW_SKIMMER_HOST=1",
        f"-I{FXP_DIR / 'include'}",
        f"-I{FXP_DIR / 'sdk_rt'}",
        f"-I{FXP_DIR / 'sdk_lib'}",
        f"-I{PATCH_PAYLOAD}",
    ]

    objs: list[Path] = []
    for src in (CW_DIR / "cw_skimmer_app.c", CW_DIR / "cw_ui.c"):
        obj = bdir / f"{src.stem}.o"
        subprocess.run(
            [*common_arm, "-Oz", "-Wall", "-Wextra", "-Werror", "-Wframe-larger-than=1024", "-c", str(src), "-o", str(obj)],
            check=True,
        )
        objs.append(obj)

    skim_obj = bdir / "cw_skimmer.o"
    subprocess.run(
        [*common_arm, "-O2", "-w", "-c", str(PATCH_PAYLOAD / "cw_skimmer.c"), "-o", str(skim_obj)],
        check=True,
    )
    objs.append(skim_obj)

    subprocess.run(
        [
            *common_arm,
            "-nostdlib",
            "-Wl,-e,fxp_plugin_entry",
            "-Wl,--gc-sections",
            "-Wl,--no-undefined",
            f"-Wl,-T,{FXP_DIR / 'ld/fxp_plugin.ld'}",
            *(str(o) for o in objs),
            *(str(lib) for lib in sdk_libs),
            "-o", str(elf),
        ],
        check=True,
    )

    out_fxp.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [
            sys.executable, "-B", str(FXP_DIR / "tools/fxp_pack.py"),
            "pack",
            "--elf", str(elf),
            "--manifest", str(CW_DIR / "manifest.json"),
            "-o", str(out_fxp),
        ],
        check=True,
    )

    hdr = out_fxp.read_bytes()[:512]
    _code_offset, code_size, bss_size = struct.unpack_from("<III", hdr, 0x94)
    assert code_size + bss_size <= 384 * 1024, f"CW.FXP slot={code_size + bss_size} exceeds 384 KiB"
    print(f"[+] Built V2.0 CW.FXP: code={code_size} B, bss={bss_size} B -> {out_fxp}")


def main() -> int:
    os.environ.setdefault("ZIG_GLOBAL_CACHE_DIR", str(ROOT / "work/zig_global"))
    os.environ.setdefault("ZIG_LOCAL_CACHE_DIR", str(ROOT / "work/zig_local"))
    rt_lib = SDK_OUT / "libfxp_sdk_rt.a"
    tlsf_lib = SDK_OUT / "libfxp_tlsf.a"
    assert rt_lib.exists() and tlsf_lib.exists(), f"Missing V2.0 SDK libs in {SDK_OUT}"
    build_cw_v2(OUT_FXP, ROOT / "work/fxp_build/fxp_v20_cw", (rt_lib, tlsf_lib))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
