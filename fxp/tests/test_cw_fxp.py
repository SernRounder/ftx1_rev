#!/usr/bin/env python3
"""End-to-end V2.1 Exokernel verification suite for CW.FXP (DUAL/RF, 5-step SPAN, SUB dial select+click)."""

from __future__ import annotations

import ctypes
import _ctypes
import math
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
FXP_DIR = ROOT / "fxp"
SDK_RT = FXP_DIR / "sdk_rt"
SDK_LIB = FXP_DIR / "sdk_lib"
CW_DIR = FXP_DIR / "plugins/cw_skimmer"
PATCH_PAYLOAD = ROOT / "patch/payload"
ZIG = ROOT / "work/tools/zig-x86_64-windows-0.14.1/zig.exe"
PREVIEW_DIR = ROOT / "outputs/fxp-preview-v20"

FXP_TOUCH_UP = 0
FXP_TOUCH_DOWN = 1
FXP_KEY_PRESS = 1
FXP_KEY_RELEASE = 0
FXP_KEY_SUB_DIAL = 0x0320
FXP_KEY_FUNC = 0x0322
FXP_KEY_BACK = 0x030A
FXP_DIAL_FUNC = 1
FXP_DIAL_SUB = 2
FXP_MODE_CW_U = 3

MORSE = {
    "A": ".-", "B": "-...", "C": "-.-.", "D": "-..", "E": ".", "F": "..-.",
    "G": "--.", "H": "....", "I": "..", "J": ".---", "K": "-.-", "L": ".-..",
    "M": "--", "N": "-.", "O": "---", "P": ".--.", "Q": "--.-", "R": ".-.",
    "S": "...", "T": "-", "U": "..-", "V": "...-", "W": ".--", "X": "-..-",
    "Y": "-.--", "Z": "--..", "0": "-----", "1": ".----", "2": "..---",
    "3": "...--", "4": "....-", "5": ".....", "6": "-....", "7": "--...",
    "8": "---..", "9": "----.",
}


def unload_dll(lib) -> None:
    try:
        _ctypes.FreeLibrary(lib._handle)
    except Exception:
        pass


def save_rgb565_png(fb_ptr, out_path: Path) -> int:
    w, h = 800, 480
    raw = ctypes.string_at(fb_ptr, w * h * 2)
    rgb = bytearray(w * h * 3)
    nz = 0
    for i in range(w * h):
        px = raw[2 * i] | (raw[2 * i + 1] << 8)
        if px != 0:
            nz += 1
        rgb[3 * i] = ((px >> 11) & 0x1F) * 255 // 31
        rgb[3 * i + 1] = ((px >> 5) & 0x3F) * 255 // 63
        rgb[3 * i + 2] = (px & 0x1F) * 255 // 31
    out_path.parent.mkdir(parents=True, exist_ok=True)
    Image.frombytes("RGB", (w, h), bytes(rgb)).save(out_path)
    return nz


def synth_cw_pcm(text: str, freq_hz: float, wpm: float = 20.0, amp: float = 5500.0, rate: int = 16000) -> list[int]:
    dot_n = int(round((1.2 / wpm) * rate))
    ramp_n = int(round(0.005 * rate))
    units: list[tuple[bool, int]] = [(False, 4)]
    words = text.split()
    for wi, word in enumerate(words):
        for li, ch in enumerate(word):
            code = MORSE[ch]
            for mi, sym in enumerate(code):
                if mi:
                    units.append((False, 1))
                units.append((True, 1 if sym == "." else 3))
            if li + 1 < len(word):
                units.append((False, 3))
        if wi + 1 < len(words):
            units.append((False, 7))
    units.append((False, 10))
    out: list[int] = []
    idx = 0
    for mark, u in units:
        n = max(1, u * dot_n)
        for k in range(n):
            if not mark:
                out.append(0)
            else:
                env = 1.0
                edge = min(k, n - 1 - k)
                if edge < ramp_n:
                    env = 0.5 * (1.0 - math.cos(math.pi * edge / ramp_n))
                s = amp * env * math.sin(2.0 * math.pi * freq_hz * idx / rate)
                out.append(max(-32767, min(32767, int(round(s)))))
            idx += 1
    return out


def make_rf_frame(span_hz: float, peaks_hz: list[tuple[float, int]], noise_floor: int = 48, frame_i: int = 0) -> bytes:
    """Create a synthetic 800-bin RF scope frame with CW carrier peaks at signed Hz offsets."""
    bins = bytearray(800)
    for b in range(800):
        n = ((b * 37 + frame_i * 73) % 13) - 6
        bins[b] = max(0, min(255, noise_floor + n))
    for off_hz, amp in peaks_hz:
        center_b = int(round(400.0 + (off_hz / span_hz) * 800.0))
        for d in range(-4, 5):
            bi = center_b + d
            if 0 <= bi < 800:
                v = int(noise_floor + amp * math.exp(-0.45 * d * d))
                if v > bins[bi]:
                    bins[bi] = min(255, v)
    return bytes(bins)


def wait_for(pred, sim, tries: int = 60, step_ms: int = 20) -> bool:
    for _ in range(tries):
        if pred():
            return True
        sim.sim_advance_ms(step_ms)
    return pred()


def tap(sim, x: int, y: int) -> None:
    sim.sim_touch(x, y, FXP_TOUCH_DOWN)
    sim.sim_advance_ms(20)
    sim.sim_touch(x, y, FXP_TOUCH_UP)
    sim.sim_advance_ms(20)


def press_key(sim, code: int) -> None:
    sim.sim_key(code, FXP_KEY_PRESS)
    sim.sim_advance_ms(20)
    sim.sim_key(code, FXP_KEY_RELEASE)
    sim.sim_advance_ms(20)


def build_dlls(bdir: Path) -> tuple[Path, Path]:
    sim_dll = bdir / "fxp_sim_v21.dll"
    cw_dll = bdir / "cw_v21.dll"
    subprocess.run([
        str(ZIG), "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
        "-Wall", "-Wextra", "-Werror",
        "-I", str(FXP_DIR / "include"), "-I", str(SDK_LIB),
        str(FXP_DIR / "tests/sim_harness.c"),
        str(FXP_DIR / "host/fxp_font.c"),
        str(FXP_DIR / "host/fxp_gfx.c"),
        str(FXP_DIR / "dsp/fxp_dsp.c"),
        str(SDK_LIB / "fxp_tlsf.c"),
        "-o", str(sim_dll),
    ], check=True)
    subprocess.run([
        str(ZIG), "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
        "-Wall", "-Wextra", "-Werror", "-DCW_SKIMMER_HOST=1", "-DCW_SIM_TEST=1",
        "-Wl,--export-all-symbols",
        "-I", str(FXP_DIR / "include"), "-I", str(SDK_RT), "-I", str(SDK_LIB),
        "-I", str(PATCH_PAYLOAD),
        str(CW_DIR / "cw_skimmer_app.c"),
        str(CW_DIR / "cw_ui.c"),
        str(PATCH_PAYLOAD / "cw_skimmer.c"),
        str(SDK_RT / "fxp_sdk_rt.c"),
        str(SDK_LIB / "fxp_tlsf.c"),
        "-o", str(cw_dll),
    ], check=True)
    return sim_dll, cw_dll


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="cw_v21_test_", ignore_cleanup_errors=True) as tmp:
        bdir = Path(tmp)
        sd_root = bdir / "sd_root"
        (sd_root / "PLUGINS").mkdir(parents=True, exist_ok=True)
        sim_dll, cw_dll = build_dlls(bdir)

        sim = ctypes.CDLL(str(sim_dll))
        cw = ctypes.CDLL(str(cw_dll))

        sim.sim_init.argtypes = [ctypes.c_char_p]
        sim.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
        sim.sim_start_plugin_dll.restype = ctypes.c_int
        sim.sim_stop_plugin.restype = ctypes.c_int
        sim.sim_advance_ms.argtypes = [ctypes.c_uint32]
        sim.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
        sim.sim_push_scope.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        sim.sim_touch.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
        sim.sim_key.argtypes = [ctypes.c_int, ctypes.c_int]
        sim.sim_dial.argtypes = [ctypes.c_int, ctypes.c_int]
        sim.sim_front_fb.restype = ctypes.POINTER(ctypes.c_uint16)
        sim.sim_flip_count.restype = ctypes.c_uint32
        sim.sim_vfo_a_hz.restype = ctypes.c_uint64
        sim.sim_set_radio_mode.argtypes = [ctypes.c_uint8]
        sim.sim_set_vfo_a_hz.argtypes = [ctypes.c_uint64]
        sim.sim_set_filter_hz.argtypes = [ctypes.c_uint16]
        sim.sim_scope_span.restype = ctypes.c_uint8
        sim.sim_scope_mode.restype = ctypes.c_uint8
        sim.sim_set_scope_state.argtypes = [ctypes.c_uint8, ctypes.c_uint8]

        cw.cw_sim_view_mode.restype = ctypes.c_int
        cw.cw_sim_rf_span_idx.restype = ctypes.c_int
        cw.cw_sim_rf_snap.restype = ctypes.c_int
        cw.cw_sim_rf_frames.restype = ctypes.c_uint32
        cw.cw_sim_focus_id.restype = ctypes.c_int
        cw.cw_sim_tx_state.restype = ctypes.c_int

        try:
            sim.sim_init(str(sd_root).encode("utf-8"))
            sim.sim_set_radio_mode(FXP_MODE_CW_U)
            sim.sim_set_vfo_a_hz(14_025_000)
            sim.sim_set_filter_hz(500)
            sim.sim_set_scope_state(5, 0)

            assert sim.sim_start_plugin_dll(str(cw_dll).encode("utf-8")) == 0
            assert wait_for(lambda: sim.sim_flip_count() >= 1, sim), "Initial frame not rendered"
            assert cw.cw_sim_view_mode() == 0, f"Expected default DUAL (0), got {cw.cw_sim_view_mode()}"
            assert cw.cw_sim_rf_span_idx() == 1, f"Expected default 10kHz (1), got {cw.cw_sim_rf_span_idx()}"
            assert cw.cw_sim_rf_snap() == 1, "Expected SNAP ON by default"
            assert wait_for(lambda: sim.sim_scope_mode() == 4 and sim.sim_scope_span() == 3, sim), (
                f"CAT init did not set W/F CENTER + 10kHz: mode={sim.sim_scope_mode()} span={sim.sim_scope_span()}"
            )
            print("[1/6] Default DUAL mode + CAT SS064/SS053 init sync PASS")

            # Push live 16 kHz CW audio + 800-bin RF spectrum frames
            pcm1 = synth_cw_pcm("CQ CQ DE JA1XYZ K", 710.0, 20.0, 6000.0)
            pcm2 = synth_cw_pcm("TEST DE BG5XYZ", 1180.0, 20.0, 4500.0)
            n_pcm = max(len(pcm1), len(pcm2))
            mixed = [
                max(-32767, min(32767, (pcm1[i] if i < len(pcm1) else 0) + (pcm2[i] if i < len(pcm2) else 0)))
                for i in range(n_pcm)
            ]
            peaks = [(-3500.0, 145), (0.0, 185), (2000.0, 195), (4100.0, 130)]
            chunk = 800
            arr_t = ctypes.c_int16 * chunk
            rf_i = 0
            for off in range(0, len(mixed), chunk):
                blk = mixed[off : off + chunk]
                if len(blk) < chunk:
                    blk = blk + [0] * (chunk - len(blk))
                sim.sim_push_pcm(arr_t(*blk), chunk)
                if (off // chunk) % 2 == 0:
                    sim.sim_push_scope(make_rf_frame(10000.0, peaks, 48, rf_i), None)
                    rf_i += 1
                sim.sim_advance_ms(30)

            assert cw.cw_sim_rf_frames() >= 15
            assert save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "cw_v21_dual.png") > 100_000
            print(f"[2/6] DUAL RF+AF streaming ({cw.cw_sim_rf_frames()} RF frames) + preview saved PASS")

            # [3/6] Verify FUNC dial / FUNC key no longer move focus or trigger click
            foc0 = cw.cw_sim_focus_id()
            sim.sim_dial(FXP_DIAL_FUNC, 1)
            press_key(sim, FXP_KEY_FUNC)
            sim.sim_advance_ms(40)
            assert cw.cw_sim_focus_id() == foc0 and cw.cw_sim_tx_state() == 0, (
                f"FUNC dial/key should be inactive: foc={cw.cw_sim_focus_id()} tx={cw.cw_sim_tx_state()}"
            )
            print("[3/6] Legacy FUNC dial/key detached PASS")

            # [4/6] SUB dial selects buttons & pressing SUB dial clicks them
            # Initial focus is CW_FOC_SK_SEND (18); +2 -> SK_SAVE (19) -> VIEW (0)
            sim.sim_dial(FXP_DIAL_SUB, 1)
            sim.sim_dial(FXP_DIAL_SUB, 1)
            assert wait_for(lambda: cw.cw_sim_focus_id() == 0, sim), f"Expected focus VIEW(0), got {cw.cw_sim_focus_id()}"

            # Press SUB dial on VIEW -> toggle DUAL(0) -> RF(1) -> DUAL(0) (only 2 modes, no merged AF!)
            press_key(sim, FXP_KEY_SUB_DIAL)
            assert wait_for(lambda: cw.cw_sim_view_mode() == 1, sim), f"Expected RF(1), got {cw.cw_sim_view_mode()}"
            for k in range(25):
                sim.sim_push_scope(make_rf_frame(10000.0, peaks, 48, k + 20), None)
                sim.sim_advance_ms(20)
            assert save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "cw_v21_rf.png") > 100_000

            press_key(sim, FXP_KEY_SUB_DIAL)
            assert wait_for(lambda: cw.cw_sim_view_mode() == 0, sim), (
                f"Expected DUAL(0) after 2nd VIEW click (no merged AF), got {cw.cw_sim_view_mode()}"
            )

            # Rotate SUB dial +1 -> SPAN (1), click SUB dial through all 5 SPAN widths
            sim.sim_dial(FXP_DIAL_SUB, 1)
            assert wait_for(lambda: cw.cw_sim_focus_id() == 1, sim)
            for want_idx, want_ss in ((2, 4), (3, 5), (4, 6), (0, 2), (1, 3)):
                press_key(sim, FXP_KEY_SUB_DIAL)
                assert wait_for(lambda wi=want_idx, ws=want_ss: cw.cw_sim_rf_span_idx() == wi and sim.sim_scope_span() == ws, sim), (
                    f"SUB click on SPAN failed: got idx={cw.cw_sim_rf_span_idx()} ss={sim.sim_scope_span()}"
                )

            # Rotate SUB dial +1 -> SNAP (2), click SUB dial to toggle OFF then back ON
            sim.sim_dial(FXP_DIAL_SUB, 1)
            assert wait_for(lambda: cw.cw_sim_focus_id() == 2, sim)
            press_key(sim, FXP_KEY_SUB_DIAL)
            assert wait_for(lambda: cw.cw_sim_rf_snap() == 0, sim)
            press_key(sim, FXP_KEY_SUB_DIAL)
            assert wait_for(lambda: cw.cw_sim_rf_snap() == 1, sim)
            print("[4/6] SUB dial rotate-select + SUB dial press-click (VIEW 2-mode, 5-step SPAN, SNAP) PASS")

            # [5/6] Peak-Snap QSY on DUAL RF tap
            for k in range(10):
                sim.sim_push_scope(make_rf_frame(10000.0, peaks, 48, k), None)
                sim.sim_advance_ms(25)
            tap(sim, 90, 36 + 22 + 114)
            assert wait_for(lambda: abs(sim.sim_vfo_a_hz() - 14_027_000) <= 60, sim), (
                f"SNAP QSY missed +2kHz peak: vfo={sim.sim_vfo_a_hz()}"
            )
            print(f"[5/6] RF tap Peak-Snap QSY PASS (VFO -> {sim.sim_vfo_a_hz()} Hz)")

            # [6/6] Clean exit restores original radio SS05(5)/SS06(0) + persists config.bin
            # Switch to RF(1) before exiting to test persistence
            sim.sim_dial(FXP_DIAL_SUB, -1)
            sim.sim_dial(FXP_DIAL_SUB, -1)
            assert wait_for(lambda: cw.cw_sim_focus_id() == 0, sim)
            press_key(sim, FXP_KEY_SUB_DIAL)
            assert wait_for(lambda: cw.cw_sim_view_mode() == 1, sim)

            assert sim.sim_stop_plugin() == 0
            assert sim.sim_scope_span() == 5 and sim.sim_scope_mode() == 0
            assert (sd_root / "PLUGINS/DATA/cwskim/config.bin").exists()

            assert sim.sim_start_plugin_dll(str(cw_dll).encode("utf-8")) == 0
            assert wait_for(lambda: sim.sim_flip_count() >= 1, sim)
            assert cw.cw_sim_view_mode() == 1 and cw.cw_sim_rf_span_idx() == 1
            assert sim.sim_stop_plugin() == 0
            print("[6/6] Clean exit Scope restoration + config.bin persistence PASS")
        finally:
            unload_dll(cw)
            unload_dll(sim)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
