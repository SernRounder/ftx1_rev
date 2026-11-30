#!/usr/bin/env python3
"""End-to-end V2.0 Exokernel verification suite for FT8.FXP (ABI 0x0200, 8 kHz, multi-pass subtraction)."""

from __future__ import annotations

import ctypes
import _ctypes
import math
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
FXP_DIR = ROOT / "fxp"
SDK_RT = FXP_DIR / "sdk_rt"
SDK_LIB = FXP_DIR / "sdk_lib"
FT8_DIR = FXP_DIR / "plugins/ft8"
FT8_LIB = ROOT / "work/ft8_lib"
ZIG = ROOT / "work/tools/zig-x86_64-windows-0.14.1/zig.exe"
OUT_FXP = ROOT / "outputs/fxp-v2.0/sd/FTX-1/PLUGINS/FT8.FXP"
PREVIEW_DIR = ROOT / "outputs/fxp-preview-v20"
TEST_WAV = ROOT / "downloads/210703_133430.wav"

EXPECTED_MESSAGES = {
    "A92EE F5PSR -14",
    "CQ F5RXL IN94",
    "K1JT HA0DU KN07",
    "N1JFU EA6EE R-07",
    "N1PJT HB9CQK -10",
    "W1FC F5BZB -08",
    "WM3PEN EA6VQ -09",
    "XE2X HA2NP RR73",
}

FXP_TOUCH_UP = 0
FXP_TOUCH_DOWN = 1
FXP_KEY_PRESS = 1
FXP_KEY_RELEASE = 0
FXP_KEY_BACK = 0x030A
FXP_DIAL_SUB = 2


def unload_dll(lib) -> None:
    try:
        _ctypes.FreeLibrary(lib._handle)
    except Exception:
        pass


def save_rgb565_png(fb_ptr: ctypes.POINTER(ctypes.c_uint16), out_path: Path) -> int:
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


def load_wav_8k(path: Path) -> list[int]:
    with wave.open(str(path), "rb") as wf:
        rate = wf.getframerate()
        raw = wf.readframes(wf.getnframes())
    src = list(struct.unpack(f"<{len(raw) // 2}h", raw))
    if rate == 8000:
        return src
    out_len = (len(src) * 8000) // rate
    out = [0] * out_len
    for i in range(out_len):
        pos = (i * rate) / 8000.0
        idx = int(pos)
        frac = pos - idx
        s0 = src[idx]
        s1 = src[idx + 1] if idx + 1 < len(src) else s0
        out[i] = int(s0 + (s1 - s0) * frac + 0.5)
    return out


def compile_sim_and_plugin(build_dir: Path) -> tuple[Path, Path]:
    build_dir.mkdir(parents=True, exist_ok=True)
    sim_dll = build_dir / "fxp_sim_v2.dll"
    ft8_dll = build_dir / "ft8_v2.dll"

    subprocess.run([
        str(ZIG), "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
        "-Wall", "-Wextra", "-Werror",
        f"-I{FXP_DIR / 'include'}", f"-I{SDK_LIB}",
        str(FXP_DIR / "tests/sim_harness.c"),
        str(FXP_DIR / "host/fxp_font.c"),
        str(FXP_DIR / "host/fxp_gfx.c"),
        str(FXP_DIR / "dsp/fxp_dsp.c"),
        str(SDK_LIB / "fxp_tlsf.c"),
        "-o", str(sim_dll),
    ], check=True)

    objs: list[Path] = []
    for src in (
        FT8_DIR / "ft8_app.c",
        FT8_DIR / "ft8_dsp.c",
        FT8_DIR / "ft8_log.c",
        FT8_DIR / "ft8_ui_canvas.c",
        FT8_DIR / "js8_codec.c",
        SDK_RT / "fxp_sdk_rt.c",
        SDK_LIB / "fxp_tlsf.c",
    ):
        obj = build_dir / f"{src.stem}.obj"
        subprocess.run([
            str(ZIG), "cc", "-target", "x86_64-windows-gnu", "-O2",
            "-DFT8_RADIO", "-DFT8_SIM_TEST", "-Wall", "-Wextra", "-Werror",
            f"-I{FXP_DIR / 'include'}", f"-I{SDK_RT}", f"-I{SDK_LIB}", f"-I{FT8_LIB}",
            "-c", str(src), "-o", str(obj),
        ], check=True)
        objs.append(obj)

    for src in (
        FT8_LIB / "ft8/constants.c",
        FT8_LIB / "ft8/crc.c",
        FT8_LIB / "ft8/decode.c",
        FT8_LIB / "ft8/encode.c",
        FT8_LIB / "ft8/ldpc.c",
        FT8_LIB / "ft8/message.c",
        FT8_LIB / "ft8/text.c",
    ):
        obj = build_dir / f"{src.stem}.obj"
        subprocess.run([
            str(ZIG), "cc", "-target", "x86_64-windows-gnu", "-O2", "-w",
            "-DFT8_RADIO",
            f"-I{SDK_RT / 'libc_shim'}", f"-I{SDK_RT}", "-include", str(SDK_RT / "compat_libc.h"),
            f"-I{FT8_LIB}",
            "-c", str(src), "-o", str(obj),
        ], check=True)
        objs.append(obj)

    subprocess.run([
        str(ZIG), "cc", "-target", "x86_64-windows-gnu", "-shared",
        "-Wl,--export-all-symbols", *(str(o) for o in objs), "-o", str(ft8_dll),
    ], check=True)
    return sim_dll, ft8_dll


def tap(sim, x: int, y: int) -> None:
    sim.sim_touch(x, y, FXP_TOUCH_DOWN)
    sim.sim_advance_ms(25)
    sim.sim_touch(x, y, FXP_TOUCH_UP)
    sim.sim_advance_ms(30)


def wait_for(pred, sim, max_steps: int = 100, step_ms: int = 20) -> bool:
    for _ in range(max_steps):
        if pred():
            return True
        sim.sim_advance_ms(step_ms)
    return bool(pred())


def main() -> None:
    sys.path.insert(0, str(FXP_DIR / "tools"))
    import fxp_pack

    assert OUT_FXP.exists(), f"Missing {OUT_FXP}; run fxp/plugins/ft8/build_ft8_v2.py first"
    assert TEST_WAV.exists(), f"Missing {TEST_WAV}"
    info = fxp_pack.inspect_fxp(OUT_FXP)
    assert info["crc_ok"] and info["format_version"] == 3 and info["target_abi"] == "0x0200", f"Bad FXP info: {info}"
    assert info["code_size"] <= 128 * 1024
    print(f"[1/7] FT8.FXP V2.0 verified: format=FXP2 abi={info['target_abi']} code={info['code_size']}B bss={info['bss_size']}B")

    with tempfile.TemporaryDirectory(prefix="ft8_v20_", ignore_cleanup_errors=True) as tmp:
        bdir = Path(tmp)
        sim_dll, ft8_dll = compile_sim_and_plugin(bdir)
        sd_root = bdir / "sd_root"
        (sd_root / "PLUGINS").mkdir(parents=True, exist_ok=True)
        (sd_root / "LOG").mkdir(parents=True, exist_ok=True)
        (sd_root / "LOG/FXP_LOG.ADI").write_text(
            "<ADIF_VER:5>3.1.4 <EOH>\n"
            "<CALL:5>JA1AA <QSO_DATE:8>20261127 <TIME_ON:6>010203 <BAND:3>20M <MODE:3>FT8 <EOR>\n",
            encoding="ascii",
        )

        sim = ctypes.CDLL(str(sim_dll))
        sim.sim_init.argtypes = [ctypes.c_char_p]
        sim.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
        sim.sim_start_plugin_dll.restype = ctypes.c_int
        sim.sim_stop_plugin.restype = ctypes.c_int
        sim.sim_advance_ms.argtypes = [ctypes.c_uint32]
        sim.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
        sim.sim_touch.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
        sim.sim_key.argtypes = [ctypes.c_int, ctypes.c_int]
        sim.sim_dial.argtypes = [ctypes.c_int, ctypes.c_int]
        sim.sim_front_fb.restype = ctypes.POINTER(ctypes.c_uint16)
        sim.sim_flip_count.restype = ctypes.c_uint32
        sim.sim_last_buf_id.restype = ctypes.c_uint8
        sim.sim_vfo_a_hz.restype = ctypes.c_uint64
        sim.sim_tx_samples.restype = ctypes.c_size_t

        ft8 = ctypes.CDLL(str(ft8_dll))
        ft8.ft8_sim_decode_count.argtypes = [ctypes.c_int]
        ft8.ft8_sim_decode_count.restype = ctypes.c_int
        ft8.ft8_sim_decode_row.argtypes = [
            ctypes.c_int, ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
        ]
        ft8.ft8_sim_decode_row.restype = ctypes.c_int
        ft8.ft8_sim_rx_hz.restype = ctypes.c_uint
        ft8.ft8_sim_tx_hz.restype = ctypes.c_uint
        ft8.ft8_sim_cur_page.restype = ctypes.c_int
        ft8.ft8_sim_align_state.restype = ctypes.c_int
        ft8.ft8_sim_utc_ms.restype = ctypes.c_uint64
        ft8.ft8_sim_time_offset_ms.restype = ctypes.c_int
        ft8.ft8_sim_split_seen.restype = ctypes.c_int
        ft8.ft8_sim_split_active.restype = ctypes.c_int
        ft8.ft8_sim_filter_hz.restype = ctypes.c_uint
        ft8.ft8_sim_sample_rate.restype = ctypes.c_uint
        ft8.ft8_sim_tx_capture_count.restype = ctypes.c_size_t
        ft8.ft8_sim_tx_capture_ptr.restype = ctypes.POINTER(ctypes.c_int16)
        ft8.ft8_sim_my_call.restype = ctypes.c_char_p
        ft8.ft8_sim_decode_runs.restype = ctypes.c_uint32
        ft8.ft8_sim_worked_check.argtypes = [ctypes.c_char_p, ctypes.c_uint64]
        ft8.ft8_sim_worked_check.restype = ctypes.c_int

        try:
            sim.sim_init(str(sd_root).encode("utf-8"))
            assert sim.sim_start_plugin_dll(str(ft8_dll).encode("utf-8")) == 0
            assert wait_for(lambda: sim.sim_flip_count() >= 1, sim, 100, 16), "FT8 V2.0 did not render initial frame"
            assert ft8.ft8_sim_sample_rate() == 8000, f"Expected 8000 Hz, got {ft8.ft8_sim_sample_rate()}"
            assert ft8.ft8_sim_filter_hz() == 3000, f"Expected 3000 Hz filter, got {ft8.ft8_sim_filter_hz()}"
            assert ft8.ft8_sim_worked_check(b"JA1AA", 14074000) == 1, "Pre-loaded ADIF JA1AA not marked worked"
            assert ft8.ft8_sim_worked_check(b"JA1AA", 7074000) == 0, "JA1AA should not be worked on 40m"
            print("[2/7] FT8 V2.0 launched cleanly @ 8kHz / 3kHz filter + direct ADIF index OK")

            # [3/7] Reference WAV @ 8 kHz + background decode task
            pcm = load_wav_8k(TEST_WAV)
            chunk = 640  # 80 ms @ 8 kHz
            arr_t = ctypes.c_int16 * chunk
            seen_bufs = {sim.sim_last_buf_id()}
            for off in range(0, len(pcm), chunk):
                blk = pcm[off : off + chunk]
                if len(blk) < chunk:
                    blk = blk + [0] * (chunk - len(blk))
                sim.sim_push_pcm(arr_t(*blk), chunk)
                sim.sim_advance_ms(80)
                seen_bufs.add(sim.sim_last_buf_id())

            assert wait_for(lambda: ft8.ft8_sim_decode_runs() >= 1 and ft8.ft8_sim_decode_count(0) >= len(EXPECTED_MESSAGES), sim, 150, 25), (
                f"Timeout waiting for decodes: runs={ft8.ft8_sim_decode_runs()} cnt={ft8.ft8_sim_decode_count(0)}"
            )
            assert seen_bufs == {0, 1}, f"Expected L5 ping-pong buffers {{0, 1}}, got {seen_bufs}"

            decoded = set()
            buf = ctypes.create_string_buffer(64)
            snr = ctypes.c_int()
            hz = ctypes.c_int()
            for i in range(ft8.ft8_sim_decode_count(0)):
                if ft8.ft8_sim_decode_row(0, i, buf, 64, ctypes.byref(snr), ctypes.byref(hz)) == 0:
                    decoded.add(buf.value.decode("ascii"))
            missing = EXPECTED_MESSAGES - decoded
            assert not missing, f"Missing FT8 decodes at 8 kHz: {missing}; got={sorted(decoded)}"
            assert save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_operate.png") > 50_000
            print(f"[3/7] 8 kHz Worker decoded {len(decoded)}/{len(EXPECTED_MESSAGES)}: {sorted(decoded)}")

            # [4/7] UI pages, waterfall tap, SUB dial, SYNC DT, Band QSY & Save CFG
            tap(sim, 380, 36 + 100)
            wf_hz = ft8.ft8_sim_rx_hz()
            assert 900 <= wf_hz <= 1700, f"Unexpected waterfall tap hz={wf_hz}"
            sim.sim_dial(FXP_DIAL_SUB, 2)
            assert wait_for(lambda: ft8.ft8_sim_rx_hz() == wf_hz + 20, sim, 40, 16)

            tap(sim, 465, 456)  # Softbar slot 3 -> Page 3 BANDS & SYNC
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 3, sim, 40, 16)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_bands.png")

            tap(sim, 199, 456)  # Softbar slot 1 -> SYNC DT
            assert wait_for(lambda: ft8.ft8_sim_time_offset_ms() != 0, sim, 40, 16), "SYNC DT did not update offset"
            tap(sim, 66, 456)   # BACK to Page 1
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 1, sim, 40, 16)
            print("[4/7] Controls, Page 3 SYNC DT & Direct-Draw pages verified")

            # [5/7] Fake-It Split (TX audio = 1000 Hz) + 8 kHz audio task TX + loopback RX
            tap(sim, 260, 36 + 100)  # waterfall tap around ~1000 Hz
            assert wait_for(lambda: ft8.ft8_sim_tx_hz() < 1500, sim, 30, 16)
            tap(sim, 332, 456)  # Softbar slot 2 -> Page 2 TX & QUEUE
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 2, sim, 40, 16)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_tx.png")
            tap(sim, 332, 456)  # Softbar slot 2 on Page 2 -> CALL CQ
            tap(sim, 66, 456)   # BACK to Page 1

            # Wait up to 31s sim time for next slot boundary + TX completion
            for _ in range(400):
                sim.sim_advance_ms(80)
                if ft8.ft8_sim_tx_capture_count() >= 101120 and ft8.ft8_sim_split_active() == 0:
                    sim.sim_advance_ms(40)
                    break

            n_tx = ft8.ft8_sim_tx_capture_count()
            assert n_tx >= 101120, f"Expected >= 101120 TX samples, got {n_tx}"
            assert ft8.ft8_sim_split_seen() == 1, "Expected Fake-It Split active for <1500 Hz TX"
            assert ft8.ft8_sim_split_active() == 0, "Split must be restored after TX"
            tx_ptr = ft8.ft8_sim_tx_capture_ptr()
            tx_pcm = [tx_ptr[i] for i in range(n_tx)]

            # Align to start of 15-second UTC slot before loopback RX
            while (ft8.ft8_sim_utc_ms() % 15000) >= 80:
                sim.sim_advance_ms(40)
            runs_before = ft8.ft8_sim_decode_runs()
            mix_len = max(len(tx_pcm), 13600 * 8)
            mix = [0] * mix_len
            for i, s in enumerate(tx_pcm):
                mix[i] = max(-32768, min(32767, int(s * 0.4)))
            for off in range(0, mix_len, chunk):
                blk = mix[off : off + chunk]
                if len(blk) < chunk:
                    blk = blk + [0] * (chunk - len(blk))
                sim.sim_push_pcm(arr_t(*blk), chunk)
                sim.sim_advance_ms(80)

            assert wait_for(lambda: ft8.ft8_sim_decode_runs() > runs_before, sim, 150, 25), "Loopback decode did not complete"
            got_self = False
            for col in (0, 1):
                for i in range(ft8.ft8_sim_decode_count(col)):
                    if ft8.ft8_sim_decode_row(col, i, buf, 64, ctypes.byref(snr), ctypes.byref(hz)) == 0:
                        if "BG5XYZ" in buf.value.decode("ascii"):
                            got_self = True
            assert got_self, "TX->RX 8 kHz loopback decode failed"
            print(f"[5/7] Fake-It Split + 8 kHz Task TX ({n_tx} samp) + Loopback Decode PASS")

            # [6/7] Auto Slot Align: toggle cancel, rising-edge lock, falling-edge lock, 30s timeout
            tap(sim, 465, 456)  # Page 3
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 3, sim, 40, 16)

            # 6a. Toggle on & off
            tap(sim, 332, 456)
            assert wait_for(lambda: ft8.ft8_sim_align_state() == 1, sim, 30, 16), "AUTO ALIGN did not enter WAIT"
            tap(sim, 332, 456)
            assert wait_for(lambda: ft8.ft8_sim_align_state() == 0, sim, 30, 16), "Second tap did not cancel WAIT"

            # 6b. Rising-edge auto-align via button at (690, 161)
            while (ft8.ft8_sim_utc_ms() % 15000) >= 80:
                sim.sim_advance_ms(40)
            off_before = ft8.ft8_sim_time_offset_ms()
            tap(sim, 690, 161)
            assert wait_for(lambda: ft8.ft8_sim_align_state() == 1, sim, 30, 16)
            quiet = [int(80 * math.sin(2.0 * math.pi * 1000.0 * i / 8000.0)) for i in range(chunk)]
            loud = [int(5000 * math.sin(2.0 * math.pi * 1500.0 * i / 8000.0)) for i in range(chunk)]
            for _ in range(35):   # 35 * 80ms = 2800ms quiet
                sim.sim_push_pcm(arr_t(*quiet), chunk)
                sim.sim_advance_ms(80)
            for _ in range(10):   # 800ms loud FT8 burst
                sim.sim_push_pcm(arr_t(*loud), chunk)
                sim.sim_advance_ms(80)
                if ft8.ft8_sim_align_state() == 0:
                    break
            assert ft8.ft8_sim_align_state() == 0, "Rising-edge AUTO ALIGN did not lock"
            delta_off = ft8.ft8_sim_time_offset_ms() - off_before
            assert -2650 <= delta_off <= -1950, f"Unexpected rising-edge align delta={delta_off} ms"

            # 6c. Falling-edge auto-align
            while (ft8.ft8_sim_utc_ms() % 15000) >= 80:
                sim.sim_advance_ms(40)
            off_before = ft8.ft8_sim_time_offset_ms()
            tap(sim, 332, 456)
            assert wait_for(lambda: ft8.ft8_sim_align_state() == 1, sim, 30, 16)
            for _ in range(15):   # 1200ms loud
                sim.sim_push_pcm(arr_t(*loud), chunk)
                sim.sim_advance_ms(80)
            for _ in range(10):   # quiet after fall
                sim.sim_push_pcm(arr_t(*quiet), chunk)
                sim.sim_advance_ms(80)
                if ft8.ft8_sim_align_state() == 0:
                    break
            assert ft8.ft8_sim_align_state() == 0, "Falling-edge AUTO ALIGN did not lock"
            assert ft8.ft8_sim_time_offset_ms() != off_before, "Falling-edge AUTO ALIGN did not adjust UTC"

            # 6d. 30-second timeout on flat noise
            off_before = ft8.ft8_sim_time_offset_ms()
            tap(sim, 332, 456)
            assert wait_for(lambda: ft8.ft8_sim_align_state() == 1, sim, 30, 16)
            for _ in range(390):  # 31.2s flat noise
                sim.sim_push_pcm(arr_t(*quiet), chunk)
                sim.sim_advance_ms(80)
                if ft8.ft8_sim_align_state() == 0:
                    break
            assert ft8.ft8_sim_align_state() == 0, "AUTO ALIGN did not time out after 30s"
            assert ft8.ft8_sim_time_offset_ms() == off_before, "Timeout should not modify UTC"
            tap(sim, 66, 456)  # BACK to Page 1
            print("[6/7] Auto Slot Align (toggle, rising-edge, falling-edge, 30s timeout) PASS")

            # [7/7] Clean self-teardown + config.bin persistence on relaunch
            assert sim.sim_stop_plugin() == 0, "FT8 V2.0 did not exit cleanly with 0"
            cfg_bin = sd_root / "PLUGINS/DATA/ft8/config.bin"
            assert cfg_bin.exists() and cfg_bin.stat().st_size > 0, "config.bin not saved"

            assert sim.sim_start_plugin_dll(str(ft8_dll).encode("utf-8")) == 0
            assert wait_for(lambda: sim.sim_flip_count() >= 1, sim, 100, 16)
            assert ft8.ft8_sim_my_call() == b"BG5XYZ"
            assert sim.sim_stop_plugin() == 0
            print("[7/7] [PASS] test_ft8_fxp V2.0 complete (clean exit + SD config persistence)")
        finally:
            unload_dll(ft8)
            unload_dll(sim)


if __name__ == "__main__":
    main()
