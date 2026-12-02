#!/usr/bin/env python3
"""End-to-end verification suite for FXP V2.1-dev Exokernel platform (Thumb-2 + NEON ARM + live sim)."""

from __future__ import annotations

import ctypes
import _ctypes
import math
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
FXP_DIR = ROOT / "fxp"
SDK_RT = FXP_DIR / "sdk_rt"
SDK_LIB = FXP_DIR / "sdk_lib"
ZIG = ROOT / "work/tools/zig-x86_64-windows-0.14.1/zig.exe"

sys.path.insert(0, str(FXP_DIR / "tools"))
import fxp_pack  # noqa: E402


def run(cmd):
    subprocess.run([str(c) for c in cmd], check=True)


def unload_dll(lib) -> None:
    try:
        _ctypes.FreeLibrary(lib._handle)
    except Exception:
        pass


def build_arm_v2_and_package(build_dir: Path) -> Path:
    print("[1/5] Cross-compiling V2.0 DSP/GFX + SDK static libs for Thumb-2 / Cortex-A9...")
    run([
        ZIG, "cc", "-target", "thumb-freestanding-eabi", "-mcpu=cortex_a9",
        "-mfloat-abi=soft", "-Oz", "-ffreestanding", "-nostdlib",
        "-Wall", "-Wextra", "-Werror", "-I", FXP_DIR / "include",
        "-c", FXP_DIR / "host/fxp_font.c", "-o", build_dir / "fxp_font_arm.o",
    ])
    for src in (FXP_DIR / "dsp/fxp_dsp.c", FXP_DIR / "host/fxp_gfx.c"):
        run([
            ZIG, "cc", "-target", "thumb-freestanding-eabihf", "-mcpu=cortex_a9",
            "-mfpu=neon", "-mfloat-abi=softfp", "-ffp-contract=off", "-mstrict-align",
            "-Oz", "-ffreestanding", "-nostdlib", "-Wall", "-Wextra", "-Werror",
            "-I", FXP_DIR / "include", "-c", src, "-o", build_dir / f"{src.stem}_arm.o",
        ])

    common_arm = [
        ZIG, "cc", "-target", "thumb-freestanding-eabihf", "-mcpu=cortex_a9",
        "-mfpu=neon", "-mfloat-abi=softfp", "-ffp-contract=off", "-mstrict-align",
        "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-unwind-tables",
        "-ffunction-sections", "-fdata-sections", "-Oz", "-Wall", "-Wextra", "-Werror",
        "-I", FXP_DIR / "include", "-I", SDK_RT, "-I", SDK_LIB,
    ]
    rt_obj = build_dir / "fxp_sdk_rt_arm.o"
    tlsf_obj = build_dir / "fxp_tlsf_arm.o"
    run([*common_arm, "-c", SDK_RT / "fxp_sdk_rt.c", "-o", rt_obj])
    run([*common_arm, "-c", SDK_LIB / "fxp_tlsf.c", "-o", tlsf_obj])
    sdk_lib = build_dir / "libfxp_v2.a"
    run([ZIG, "ar", "rcs", sdk_lib, rt_obj, tlsf_obj])

    print("[2/5] Cross-compiling V2.0 SPECTRUM.FXP (FXP2 / ABI 0x0201)...")
    ex_dir = FXP_DIR / "examples/spectrum_modem"
    elf = build_dir / "spectrum_v2.elf"
    ld_script = FXP_DIR / "ld/fxp_plugin.ld"
    run([
        *common_arm,
        "-nostdlib", "-Wl,--gc-sections", "-Wl,--no-undefined",
        f"-Wl,-T,{ld_script}", "-Wl,-e,fxp_plugin_entry",
        ex_dir / "spectrum_modem.c", sdk_lib, "-o", elf,
    ])
    fxp_path = build_dir / "SPECTRUM.FXP"
    fxp_pack.build_fxp(elf, ex_dir / "manifest.json", fxp_path)
    insp = fxp_pack.inspect_fxp(fxp_path)
    assert insp["crc_ok"] and insp["format_version"] == 3 and insp["target_abi"] == "0x0201"
    print(f"      PASS: V2.0 FXP2 ABI=0x0201 verified; SPECTRUM code={insp['code_size']}B bss={insp['bss_size']}B")
    return fxp_path


def build_sim_dlls(build_dir: Path) -> tuple[Path, Path]:
    print("[3/5] Compiling V2.0 host simulator DLL & native SPECTRUM DLL...")
    sim_dll = build_dir / "fxp_sim_v2.dll"
    plugin_dll = build_dir / "specmodem_v2.dll"
    run([
        ZIG, "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
        "-Wall", "-Wextra", "-Werror", "-I", FXP_DIR / "include", "-I", SDK_LIB,
        FXP_DIR / "tests/sim_harness.c",
        FXP_DIR / "host/fxp_font.c",
        FXP_DIR / "host/fxp_gfx.c",
        FXP_DIR / "dsp/fxp_dsp.c",
        SDK_LIB / "fxp_tlsf.c",
        "-o", sim_dll,
    ])
    run([
        ZIG, "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
        "-Wall", "-Wextra", "-Werror", "-Wl,--export-all-symbols",
        "-I", FXP_DIR / "include", "-I", SDK_RT, "-I", SDK_LIB,
        FXP_DIR / "examples/spectrum_modem/spectrum_modem.c",
        SDK_RT / "fxp_sdk_rt.c",
        SDK_LIB / "fxp_tlsf.c",
        "-o", plugin_dll,
    ])
    return sim_dll, plugin_dll


def load_sim(sim_dll: Path):
    lib = ctypes.CDLL(str(sim_dll))
    lib.sim_init.argtypes = [ctypes.c_char_p]
    lib.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
    lib.sim_start_plugin_dll.restype = ctypes.c_int
    lib.sim_stop_plugin.restype = ctypes.c_int
    lib.sim_advance_ms.argtypes = [ctypes.c_uint32]
    lib.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
    lib.sim_touch.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
    lib.sim_key.argtypes = [ctypes.c_int, ctypes.c_int]
    lib.sim_dial.argtypes = [ctypes.c_int, ctypes.c_int]
    lib.sim_front_fb.restype = ctypes.POINTER(ctypes.c_uint16)
    lib.sim_flip_count.restype = ctypes.c_uint32
    lib.sim_last_buf_id.restype = ctypes.c_uint8
    lib.sim_vfo_a_hz.restype = ctypes.c_uint64
    lib.sim_forward_key_count.restype = ctypes.c_uint32
    lib.sim_beep_count.restype = ctypes.c_uint32
    lib.sim_tx_samples.restype = ctypes.c_size_t
    lib.sim_test_tlsf_v2.restype = ctypes.c_int
    return lib


def save_fb_png(lib, path: Path) -> int:
    raw = ctypes.string_at(lib.sim_front_fb(), 800 * 480 * 2)
    rgb = bytearray(800 * 480 * 3)
    nz = 0
    for i in range(800 * 480):
        val = raw[2 * i] | (raw[2 * i + 1] << 8)
        if val != 0:
            nz += 1
        rgb[3 * i] = ((val >> 11) & 0x1F) * 255 // 31
        rgb[3 * i + 1] = ((val >> 5) & 0x3F) * 255 // 63
        rgb[3 * i + 2] = (val & 0x1F) * 255 // 31
    path.parent.mkdir(parents=True, exist_ok=True)
    Image.frombytes("RGB", (800, 480), bytes(rgb)).save(path)
    return nz


def run_live_tests(build_dir: Path, sim_dll: Path, plugin_dll: Path):
    sd_dir = build_dir / "sd_root"
    (sd_dir / "PLUGINS").mkdir(parents=True, exist_ok=True)
    lib = load_sim(sim_dll)
    try:
        lib.sim_init(str(sd_dir).encode("utf-8"))
        assert lib.sim_test_tlsf_v2() == 0, "V2.0 TLSF multi-span pool test failed"

        print("[4/5] Running V2.0 live plugin_main loop, custom BG thread, L5 ping-pong & audio rings...")
        assert lib.sim_start_plugin_dll(str(plugin_dll).encode("utf-8")) == 0
        for _ in range(10):
            lib.sim_advance_ms(20)
        assert lib.sim_flip_count() >= 1, "Plugin did not render initial L5 frame"

        pcm_t = (ctypes.c_int16 * 512)()
        for i in range(512):
            pcm_t[i] = int(16000.0 * math.sin(2.0 * math.pi * 1450.0 * i / 16000.0))

        seen_bufs = set()
        for _ in range(12):
            lib.sim_push_pcm(pcm_t, 512)
            lib.sim_advance_ms(25)
            seen_bufs.add(lib.sim_last_buf_id())
        assert seen_bufs == {0, 1}, f"Expected L5 double-buffer alternation (0 & 1), got {seen_bufs}"
        assert save_fb_png(lib, ROOT / "work/fxp_build/spectrum_v20_sim.png") > 100_000

        # Input routing: BAND -> VFO QSY, S-DX & PWR_LOCK -> forward_key
        vfo0 = lib.sim_vfo_a_hz()
        lib.sim_key(0x0303, 1)
        lib.sim_key(0x0303, 0)
        for _ in range(5):
            lib.sim_advance_ms(20)
        assert lib.sim_vfo_a_hz() != vfo0, "BAND key did not change VFO"

        lib.sim_key(0x031F, 1)
        lib.sim_key(0x0301, 1)
        assert lib.sim_forward_key_count() == 2

        # TX tone burst via SoftBar slot 2 (x=330, y=455)
        lib.sim_touch(330, 455, 1)
        lib.sim_touch(330, 455, 0)
        for _ in range(40):
            lib.sim_advance_ms(25)
        assert lib.sim_tx_samples() > 1024, f"Expected TX PCM captured, got {lib.sim_tx_samples()}"

        # Clean SD FatFs check
        macro = sd_dir / "PLUGINS/DATA/specmodem/macros.txt"
        assert macro.exists() and b"BG5XYZ V2" in macro.read_bytes()

        # Clean exit via stop signal
        rc = lib.sim_stop_plugin()
        assert rc == 0, f"Expected clean plugin_main exit 0, got {rc}"
        print("      PASS: V2.0 Exokernel simulator checks passed!")
    finally:
        unload_dll(lib)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="fxp_v20_test_", ignore_cleanup_errors=True) as tmp:
        build_dir = Path(tmp)
        build_arm_v2_and_package(build_dir)
        sim_dll, plugin_dll = build_sim_dlls(build_dir)
        run_live_tests(build_dir, sim_dll, plugin_dll)
    print("[5/5] ALL FXP V2.1-dev PLATFORM VERIFICATIONS PASSED (0 errors).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
