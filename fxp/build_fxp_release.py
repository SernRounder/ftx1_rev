"""Build the ready-to-flash FXP v2.1-dev release directory under outputs/fxp-v2.1-dev/."""

import argparse
import hashlib
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FXP_DIR = Path(__file__).resolve().parent
OUT_DIR = ROOT / "outputs/fxp-v2.1-dev"

if str(FXP_DIR) not in sys.path:
    sys.path.insert(0, str(FXP_DIR))

from build_fxp_display import ZIG, build_display_sfl  # noqa: E402
from build_fxp_main import build_main_sfl  # noqa: E402
from plugins.cw_skimmer.build_cw_v2 import build_cw_v2  # noqa: E402
from plugins.ft8.build_ft8_v2 import build_ft8_v2  # noqa: E402
from plugins.ft8.build_js8_dictionary import build_js8_dictionary  # noqa: E402


def build_static_sdk_libs(bdir: Path) -> tuple[Path, Path]:
    """Compile standalone V2.1-dev static libraries libfxp_sdk_rt.a and libfxp_tlsf.a."""
    bdir.mkdir(parents=True, exist_ok=True)
    arm_cflags = [
        str(ZIG),
        "cc",
        "-target",
        "thumb-freestanding-eabihf",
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
        "-Oz",
        "-Wall",
        "-Wextra",
        "-Werror",
        f"-I{FXP_DIR / 'include'}",
        f"-I{FXP_DIR / 'sdk_rt'}",
        f"-I{FXP_DIR / 'sdk_lib'}",
    ]
    rt_obj = bdir / "fxp_sdk_rt.o"
    rt_lib = bdir / "libfxp_sdk_rt.a"
    subprocess.run([*arm_cflags, "-c", str(FXP_DIR / "sdk_rt/fxp_sdk_rt.c"), "-o", str(rt_obj)], check=True)
    if rt_lib.exists():
        rt_lib.unlink()
    subprocess.run([str(ZIG), "ar", "rcs", str(rt_lib), str(rt_obj)], check=True)

    tlsf_obj = bdir / "fxp_tlsf.o"
    tlsf_lib = bdir / "libfxp_tlsf.a"
    subprocess.run([*arm_cflags, "-c", str(FXP_DIR / "sdk_lib/fxp_tlsf.c"), "-o", str(tlsf_obj)], check=True)
    if tlsf_lib.exists():
        tlsf_lib.unlink()
    subprocess.run([str(ZIG), "ar", "rcs", str(tlsf_lib), str(tlsf_obj)], check=True)
    return rt_lib, tlsf_lib


def build_plugin_fxp_v2(
    ex_dir: Path,
    c_name: str,
    out_fxp: Path,
    sdk_libs: tuple[Path, Path],
    bdir: Path,
    extra_srcs: list[Path] | None = None,
    extra_cflags: list[str] | None = None,
    max_code_bytes: int | None = None,
    optimization: str = "-Oz",
) -> None:
    """Compile and pack a Thumb-2 + NEON (softfp) V2.1-dev .FXP plugin."""
    bdir.mkdir(parents=True, exist_ok=True)
    elf = bdir / f"{Path(c_name).stem}.elf"

    common_arm = [
        str(ZIG),
        "cc",
        "-target",
        "thumb-freestanding-eabihf",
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
        *(extra_cflags or []),
        f"-I{FXP_DIR / 'include'}",
        f"-I{FXP_DIR / 'sdk_rt'}",
        f"-I{FXP_DIR / 'sdk_lib'}",
    ]

    objs: list[Path] = []
    for src in [ex_dir / c_name, *(extra_srcs or [])]:
        obj = bdir / f"{src.stem}.o"
        subprocess.run(
            [*common_arm, optimization, "-Wall", "-Wextra", "-Werror", "-c", str(src), "-o", str(obj)],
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
            "-o",
            str(elf),
        ],
        check=True,
    )

    out_fxp.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [
            sys.executable,
            "-B",
            str(FXP_DIR / "tools/fxp_pack.py"),
            "pack",
            "--elf",
            str(elf),
            "--manifest",
            str(ex_dir / "manifest.json"),
            "-o",
            str(out_fxp),
        ],
        check=True,
    )

    hdr = out_fxp.read_bytes()[:512]
    code_offset, code_size, bss_size = struct.unpack_from("<III", hdr, 0x94)
    _ = code_offset
    if max_code_bytes is not None and code_size + bss_size > max_code_bytes:
        raise ValueError(
            f"{out_fxp.name}: code + BSS {code_size + bss_size} B exceeds V2.1-dev budget {max_code_bytes} B"
        )
    print(f"[+] Packed {out_fxp.name}: code={code_size} B, bss={bss_size} B")


def build_sstv_v2(out_fxp: Path, build_dir: Path, sdk_libs: tuple[Path, Path]) -> None:
    sstv_dir = FXP_DIR / "plugins/sstv"
    build_plugin_fxp_v2(
        sstv_dir, "sstv_app.c", out_fxp, sdk_libs, build_dir,
        extra_srcs=[sstv_dir / name for name in ("sstv_bmp.c", "sstv_canvas.c", "sstv_dsp.c")],
        # Keep the DISPLAY code slot at 64 KiB so one full-size PD290 image fits.
        max_code_bytes=64 * 1024,
        optimization="-O2",
    )


def build_aprs_v2(out_fxp: Path, build_dir: Path, sdk_libs: tuple[Path, Path]) -> None:
    aprs_dir = FXP_DIR / "plugins/aprs_hf"
    build_plugin_fxp_v2(
        aprs_dir, "aprs_app.c", out_fxp, sdk_libs, build_dir,
        extra_srcs=[aprs_dir / name for name in ("aprs_packet.c", "aprs_modem.c", "aprs_ui.c")],
        max_code_bytes=64 * 1024,
        optimization="-O2",
    )


def write_readme(out_dir: Path) -> None:
    readme = """# FXP v2.1-dev (Trusted Single-Plugin Exokernel)

## 兼容性与 CAT 限制

这是离线构建的开发测试版，尚未实机验证。MAIN V01-13、DISPLAY V01-10 和本包所有插件须成套使用。ABI 从 `0x0200` 升至 `0x0201`，不兼容旧插件；第三方插件必须用新版 SDK 重新编译，不能只改包头。

插件通过 `radio.cat_cmd` 在 DISPLAY 与 MAIN 之间传递单条以 `;` 结尾的 ASCII CAT 命令。统一的是传输接口，不代表所有 CAT 操作都被开放。MAIN 拒绝未经许可的操作，尤其是直接触发发射的命令；排队成功不代表命令已执行。保持原厂地区发射限制，仅包含基于原厂频段的 MAIN 镜像。

## 架构定位
FXP v2.1-dev 面向单机善意单插件场景重构：DISPLAY 固件仅保留 MMU/5-FB 无损切换、原始空闲内存裸区移交、L5 真双缓冲与基础加速绘图、Seqlock 无锁时间、音频/输入环及薄封装原厂 NORTi/FatFs/电台网关；UI 框架与动态堆/栈划分完全交由插件按需自主管理。

## 文件清单
- `FTX-1_DISPLAY_V0110.SFL`：DISPLAY V01-10 Exokernel 固件（`FXP2` v3 / ABI `0x0201`）
- `FTX-1_MAIN_V0113.SFL`：MAIN V01-13 固件（TX/CW-only PA 硬件保险丝，RX 态永不误踢）
- `sdk/libfxp_sdk_rt.a`、`sdk/libfxp_tlsf.a`：供插件按需静态链接的运行时与 TLSF 分配器
- `sd/FTX-1/PLUGINS/SPECTRUM.FXP`：V2.1-dev 参考插件（自建 `FXP_PRIO_BG` 后台 FFT 任务 + 16 KiB 自备栈 + L5 双缓冲直绘）
- `sd/FTX-1/PLUGINS/FT8.FXP`：FT8、FT4 和 JS8 Normal 收发插件
- `sd/FTX-1/PLUGINS/DATA/ft8/JSC/`：JS8 压缩文本接收字典
- `sd/FTX-1/PLUGINS/CW.FXP`：CW Skimmer 收发插件
- `sd/FTX-1/PLUGINS/SSTV.FXP`：SSTV 八模式收发（Robot 36、Martin M1/M2、Scottie S1/S2、PD120、PD180、PD290）
- `sd/FTX-1/PLUGINS/SWR.FXP`：SWR 101 点扫频、最低点调谐与 CSV 导出
- `sd/FTX-1/PLUGINS/APRS.FXP`：HF APRS 300 波特 AX.25 接收、解码和手动发射
- `SHA256SUMS.txt`：全部发布产物 SHA-256 校验值

## HF APRS

从 `FUNC → PLUGINS → HF APRS` 启动。在 `SETUP` 选择 30 米波段预设。在 `COMPOSE` 编辑状态、定向短消息或位置包，预览后可手动发射。

## SSTV

从 `FUNC → PLUGINS → SSTV Multimode` 启动。可在 `FILES` 预览 BMP 或选择测试卡，再用 `SEND` 发射。收图完成后用 `SAVE BMP` 保存，也可在 `SETUP` 开启自动保存。BMP 沿用 SD 卡的 `FTX-1/PLUGINS/DATA/sstv/SSTV/` 目录。

当前 SSTV 构建通过离线验证，实机与射频链路待验证。

## SWR

从 `FUNC → PLUGINS → SWR Scanner` 启动。用 `SPAN` 选择 50 kHz、100 kHz、500 kHz 或 1 MHz，再按 `SCAN` 开始扫频。触摸曲线或转动 MAIN、SUB 旋钮可移动光标，`TUNE MIN` 将 VFO A 调到最低 SWR 点。扫描时按 `STOP` 或 `BACK` 可停止。

`SAVE CSV` 将 101 个频点写入 SD 卡的 `FTX-1/PLUGINS/DATA/swrscan/`。同一中心频率的后续导出使用编号后缀。SWR 已通过离线验证，实机射频扫频待验证。
"""
    (out_dir / "README.md").write_text(readme, encoding="utf-8")


def write_checksums(out_dir: Path, files: list[Path]) -> None:
    lines = []
    for p in sorted(files):
        rel = p.relative_to(out_dir).as_posix()
        digest = hashlib.sha256(p.read_bytes()).hexdigest()
        lines.append(f"{digest}  {rel}")
    (out_dir / "SHA256SUMS.txt").write_text("\n".join(lines) + "\n", encoding="ascii")


def build_release_files(out_dir: Path, build_dir: Path) -> list[Path]:
    toolchain = ROOT / "work/tools/ftx1-gnurx/selected/bin"
    sdk_libs = build_static_sdk_libs(build_dir / "sdk_v21")
    sdk_rt_lib, tlsf_lib = sdk_libs

    sdk_out = out_dir / "sdk"
    sdk_out.mkdir(parents=True, exist_ok=True)
    out_rt = sdk_out / "libfxp_sdk_rt.a"
    out_tlsf = sdk_out / "libfxp_tlsf.a"
    shutil.copy2(sdk_rt_lib, out_rt)
    shutil.copy2(tlsf_lib, out_tlsf)

    disp_sfl = out_dir / "FTX-1_DISPLAY_V0110.SFL"
    main_stock_sfl = out_dir / "FTX-1_MAIN_V0113.SFL"
    plugin_dir = out_dir / "sd/FTX-1/PLUGINS"
    spec_fxp = plugin_dir / "SPECTRUM.FXP"
    ft8_fxp = plugin_dir / "FT8.FXP"
    cw_fxp = plugin_dir / "CW.FXP"
    sstv_fxp = plugin_dir / "SSTV.FXP"
    aprs_fxp = plugin_dir / "APRS.FXP"
    swr_fxp = plugin_dir / "SWR.FXP"

    build_display_sfl(disp_sfl, build_dir=build_dir / "display")
    build_main_sfl(
        ROOT / "work/fw/FTX-1_MAIN_V0113.SFL",
        main_stock_sfl,
        toolchain,
        build_dir / "main_stock",
    )

    produced = [disp_sfl, main_stock_sfl, out_rt, out_tlsf, spec_fxp, ft8_fxp, cw_fxp, sstv_fxp, swr_fxp, aprs_fxp]

    build_plugin_fxp_v2(
        FXP_DIR / "examples/spectrum_modem",
        "spectrum_modem.c",
        spec_fxp,
        sdk_libs,
        build_dir / "fxp_v21_spectrum_modem",
    )
    build_ft8_v2(ft8_fxp, build_dir / "fxp_v21_ft8", sdk_libs)
    produced.extend(build_js8_dictionary(plugin_dir / "DATA/ft8/JSC"))
    build_cw_v2(cw_fxp, build_dir / "fxp_v21_cw", sdk_libs)
    build_sstv_v2(sstv_fxp, build_dir / "fxp_v21_sstv", sdk_libs)
    build_aprs_v2(aprs_fxp, build_dir / "fxp_v21_aprs", sdk_libs)
    build_plugin_fxp_v2(
        FXP_DIR / "plugins/swr_scan", "swr_scan.c", swr_fxp,
        sdk_libs, build_dir / "fxp_v21_swr_scan",
    )

    for plugin in (spec_fxp, ft8_fxp, cw_fxp, sstv_fxp, swr_fxp, aprs_fxp):
        if struct.unpack_from("<IHH", plugin.read_bytes()) != (0x32505846, 3, 0x0201):
            raise ValueError(f"{plugin.name}: expected FXP2 format 3 / ABI 0x0201")
    write_readme(out_dir)
    produced.append(out_dir / "README.md")
    write_checksums(out_dir, produced)
    return produced + [out_dir / "SHA256SUMS.txt"]


def build_release(out_dir: Path, build_dir: Path) -> None:
    out_dir.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="fxp-release-", dir=out_dir.parent) as temp:
        stage_dir = Path(temp)
        for source in build_release_files(stage_dir, build_dir):
            destination = out_dir / source.relative_to(stage_dir)
            destination.parent.mkdir(parents=True, exist_ok=True)
            source.replace(destination)
    print(f"[+] FXP v2.1-dev release ready in {out_dir}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--aprs-only", action="store_true", help="pack APRS.FXP without building firmware")
    parser.add_argument("--out-dir", type=Path)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "work/fxp_build")
    args = parser.parse_args()
    if args.aprs_only:
        out = args.out_dir or ROOT / "outputs/fxp-v2.1-dev-aprs"
        sdk_libs = build_static_sdk_libs(args.build_dir / "aprs_sdk_v21")
        build_aprs_v2(out / "sd/FTX-1/PLUGINS/APRS.FXP", args.build_dir / "fxp_v21_aprs", sdk_libs)
    else:
        build_release(args.out_dir or OUT_DIR, args.build_dir)


if __name__ == "__main__":
    main()
