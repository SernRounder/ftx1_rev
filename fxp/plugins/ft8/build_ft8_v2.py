#!/usr/bin/env python3
"""Build an FXP2 FT8/FT4/JS8 plugin and its JS8 SD dictionary."""

from __future__ import annotations

import argparse
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
FXP_DIR = ROOT / "fxp"
FT8_DIR = Path(__file__).resolve().parent
FT8_LIB = ROOT / "work/ft8_lib"
ZIG = ROOT / "work/tools/zig-x86_64-windows-0.14.1/zig.exe"
SDK_OUT = ROOT / "outputs/fxp-v2.1-dev/sdk"
OUT_FXP = ROOT / "outputs/fxp-v2.1-dev/sd/FTX-1/PLUGINS/FT8.FXP"


def build_ft8_v2(out_fxp: Path, bdir: Path, sdk_libs: tuple[Path, Path]) -> None:
    bdir.mkdir(parents=True, exist_ok=True)
    elf = bdir / "ft8_app.elf"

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
        "-DFT8_RADIO",
        f"-I{FXP_DIR / 'include'}",
        f"-I{FXP_DIR / 'sdk_rt'}",
        f"-I{FXP_DIR / 'sdk_lib'}",
        f"-I{FT8_LIB}",
    ]

    objs: list[Path] = []
    for src in (FT8_DIR / "ft8_app.c", FT8_DIR / "ft8_log.c", FT8_DIR / "ft8_ui_canvas.c"):
        obj = bdir / f"{src.stem}.o"
        subprocess.run(
            [*common_arm, "-Oz", "-Wall", "-Wextra", "-Werror", "-Wframe-larger-than=1024", "-c", str(src), "-o", str(obj)],
            check=True,
        )
        objs.append(obj)

    dsp_obj = bdir / "ft8_dsp.o"
    subprocess.run(
        [*common_arm, "-O2", "-Wall", "-Wextra", "-Werror", "-Wframe-larger-than=1024",
         "-c", str(FT8_DIR / "ft8_dsp.c"), "-o", str(dsp_obj)],
        check=True,
    )
    objs.append(dsp_obj)

    for source, max_frame in (("ft8_deep.c", 1024), ("js8_codec.c", 4096)):
        obj = bdir / f"{Path(source).stem}.o"
        subprocess.run(
            [*common_arm, "-O2", "-Wall", "-Wextra", "-Werror", f"-Wframe-larger-than={max_frame}",
             "-c", str(FT8_DIR / source), "-o", str(obj)],
            check=True,
        )
        objs.append(obj)

    lib_srcs = [
        FT8_LIB / "ft8/constants.c",
        FT8_LIB / "ft8/crc.c",
        FT8_LIB / "ft8/decode.c",
        FT8_LIB / "ft8/encode.c",
        FT8_LIB / "ft8/ldpc.c",
        FT8_LIB / "ft8/message.c",
        FT8_LIB / "ft8/text.c",
    ]
    for src in lib_srcs:
        obj = bdir / f"{src.stem}.o"
        subprocess.run(
            [
                *common_arm,
                "-O2", "-w",
                f"-I{FXP_DIR / 'sdk_rt/libc_shim'}",
                "-include", str(FXP_DIR / "sdk_rt/compat_libc.h"),
                "-c", str(src), "-o", str(obj),
            ],
            check=True,
        )
        objs.append(obj)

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
            "--manifest", str(FT8_DIR / "manifest.json"),
            "-o", str(out_fxp),
        ],
        check=True,
    )

    hdr = out_fxp.read_bytes()[:512]
    code_offset, code_size, bss_size = struct.unpack_from("<III", hdr, 0x94)
    _ = code_offset
    assert code_size + bss_size <= 384 * 1024, "FT8.FXP exceeds 384 KiB elastic slot"
    print(f"[+] Built V2.0 FT8.FXP: code={code_size} B, bss={bss_size} B -> {out_fxp}")


def main() -> int:
    from build_js8_dictionary import build_js8_dictionary

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sd-root", type=Path, default=OUT_FXP.parents[2], help="Output SD-card root")
    parser.add_argument("--js8-source", type=Path, help="Local JS8Call v3.0.3 source checkout")
    args = parser.parse_args()
    rt_lib = SDK_OUT / "libfxp_sdk_rt.a"
    tlsf_lib = SDK_OUT / "libfxp_tlsf.a"
    assert rt_lib.exists() and tlsf_lib.exists(), f"Missing V2.0 SDK libs in {SDK_OUT}"
    plugin_dir = args.sd_root / "FTX-1/PLUGINS"
    build_js8_dictionary(plugin_dir / "DATA/ft8/JSC", args.js8_source)
    build_ft8_v2(plugin_dir / OUT_FXP.name, ROOT / "work/fxp_build/fxp_v20_ft8", (rt_lib, tlsf_lib))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
