#!/usr/bin/env python3
"""Render 800x480 Layer-5 UI preview PNGs from the live C99 FXP Host + Plugin."""

from __future__ import annotations

import ctypes
import math
import shutil
import sys
import tempfile
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
FXP_DIR = ROOT / "fxp"
OUT_DIR = ROOT / "outputs/fxp-preview"

sys.path.insert(0, str(FXP_DIR / "tests"))
import test_fxp_platform as t  # noqa: E402


def save_fb_png(lib, out_path: Path):
    ptr = lib.sim_render()
    raw = ctypes.string_at(ptr, 800 * 480 * 2)
    img = Image.new("RGB", (800, 480))
    px = []
    import struct
    for (c,) in struct.iter_unpack("<H", raw):
        r = ((c >> 11) & 0x1F) << 3
        g = ((c >> 5) & 0x3F) << 2
        b = (c & 0x1F) << 3
        px.append((r | (r >> 5), g | (g >> 6), b | (b >> 5)))
    img.putdata(px)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_path)
    print(f"Saved {out_path}")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="fxp_prev_", ignore_cleanup_errors=True) as tmp:
        build_dir = Path(tmp)
        _, fxp_json = t.build_arm_and_verify_dual_frontend(build_dir)
        sim_dll, plugin_dll = t.build_sim_dlls(build_dir)

        sd_dir = build_dir / "sd_root"
        plugins_dir = sd_dir / "PLUGINS"
        plugins_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(fxp_json, plugins_dir / "SPECTRUM.FXP")
        t.make_dummy_fxp(build_dir, "rtty", "RTTY / PSK31", "modem", "Dual-channel Baudot & PSK31", plugins_dir / "RTTY.FXP")
        t.make_dummy_fxp(build_dir, "wspr", "WSPR Beacon", "decoder", "Weak-signal propagation rx", plugins_dir / "WSPR.FXP")
        t.make_dummy_fxp(build_dir, "aprs", "APRS Tracker", "utility", "1200 baud packet + GPS map", plugins_dir / "APRS.FXP")
        t.make_dummy_fxp(build_dir, "sstv", "SSTV Multimode", "modem", "Robot36 / Martin1 / Scottie1", plugins_dir / "SSTV.FXP")

        lib = t.load_sim(sim_dll)
        lib.sim_init(str(sd_dir).encode("utf-8"))
        lib.sim_register_plugin_dll(b"specmodem", str(plugin_dll).encode("utf-8"))

        # 1. Launcher
        lib.sim_enter_launcher()
        save_fb_png(lib, OUT_DIR / "01_launcher.png")

        # 2. Running Spectrum Modem with live dual-tone waterfall + decoded rows
        assert lib.sim_launch_id(b"specmodem") == 0
        pcm_t = (ctypes.c_int16 * 512)()
        for f in range(42):
            f_hz = 1100.0 + 350.0 * math.sin(f * 0.18)
            for i in range(512):
                pcm_t[i] = int(
                    13000.0 * math.sin(2.0 * math.pi * f_hz * i / 16000.0)
                    + 5000.0 * math.sin(2.0 * math.pi * 2050.0 * i / 16000.0)
                )
            lib.sim_push_pcm(pcm_t, 512)
        lib.sim_advance_ms(300)
        save_fb_png(lib, OUT_DIR / "02_plugin_main.png")

        # 3. Non-blocking Volume HUD while knob rotates
        lib.sim_dial(3, 4)  # VOL +8
        save_fb_png(lib, OUT_DIR / "03_plugin_volume_hud.png")
        lib.sim_advance_ms(1600)

        # 4. System Fullscreen Touch Keyboard
        lib.sim_touch(330, 455, 1)  # CALLSIGN softkey
        save_fb_png(lib, OUT_DIR / "04_modal_keyboard.png")
        lib.sim_key(0x030A, 1)

        # 5. System SD File Picker
        lib.sim_touch(465, 455, 1)  # LOAD MACRO
        save_fb_png(lib, OUT_DIR / "05_modal_filepicker.png")
        lib.sim_key(0x030A, 1)

        # 6. Plugin Config Page
        lib.sim_touch(730, 455, 1)  # CONFIG
        save_fb_png(lib, OUT_DIR / "06_plugin_config.png")
        try:
            ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(lib._handle))
        except Exception:
            pass

    return 0


if __name__ == "__main__":
    sys.exit(main())
