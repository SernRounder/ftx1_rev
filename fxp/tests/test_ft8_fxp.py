#!/usr/bin/env python3
"""End-to-end V2.0 Exokernel verification suite for FT8.FXP (ABI 0x0201, 8 kHz, multi-pass subtraction)."""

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
OUT_FXP = ROOT / "outputs/fxp-v2.1-dev/sd/FTX-1/PLUGINS/FT8.FXP"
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
FXP_KEY_SUB_DIAL = 0x0320
FXP_KEY_FUNC = 0x0322
FXP_DIAL_MAIN = 0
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
        FT8_DIR / "ft8_deep.c",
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
    assert info["crc_ok"] and info["format_version"] == 3 and info["target_abi"] == "0x0201", f"Bad FXP info: {info}"
    assert info["code_size"] <= 128 * 1024
    print(f"[1/7] FT8.FXP V2.1-dev verified: format=FXP2 abi={info['target_abi']} code={info['code_size']}B bss={info['bss_size']}B")

    with tempfile.TemporaryDirectory(prefix="ft8_v20_", ignore_cleanup_errors=True) as tmp:
        bdir = Path(tmp)
        sim_dll, ft8_dll = compile_sim_and_plugin(bdir)
        sd_root = bdir / "sd_root"
        (sd_root / "PLUGINS").mkdir(parents=True, exist_ok=True)
        (sd_root / "LOG").mkdir(parents=True, exist_ok=True)
        (sd_root / "LOG/FXP_LOG.ADI").write_text(
            "<ADIF_VER:5>3.1.4 <EOH>\n"
            "<CALL:6>BH4QSO <QSO_DATE:8>20261120 <TIME_ON:6>110500 <BAND:3>40M <FREQ:5>7.074 <MODE:3>FT8 <RST_SENT:3>-08 <RST_RCVD:3>-11 <GRIDSQUARE:4>PM01 <EOR>\n"
            "<CALL:6>HL2LOG <QSO_DATE:8>20261121 <TIME_ON:6>121000 <BAND:3>40M <FREQ:5>7.074 <MODE:3>FT8 <RST_SENT:3>-05 <RST_RCVD:3>-09 <GRIDSQUARE:4>PM37 <EOR>\n"
            "<CALL:6>VK2LOG <QSO_DATE:8>20261122 <TIME_ON:6>132000 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-12 <RST_RCVD:3>-14 <GRIDSQUARE:4>QF56 <EOR>\n"
            "<CALL:6>ZL1LOG <QSO_DATE:8>20261123 <TIME_ON:6>143000 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-15 <RST_RCVD:3>-13 <GRIDSQUARE:4>RF73 <EOR>\n"
            "<CALL:6>DL1LOG <QSO_DATE:8>20261124 <TIME_ON:6>154000 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-10 <RST_RCVD:3>-12 <GRIDSQUARE:4>JO51 <EOR>\n"
            "<CALL:5>G3LOG <QSO_DATE:8>20261125 <TIME_ON:6>165000 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-07 <RST_RCVD:3>-09 <GRIDSQUARE:4>IO91 <EOR>\n"
            "<CALL:5>W1LOG <QSO_DATE:8>20261125 <TIME_ON:6>180000 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-14 <RST_RCVD:3>-16 <GRIDSQUARE:4>FN42 <EOR>\n"
            "<CALL:6>VE3LOG <QSO_DATE:8>20261126 <TIME_ON:6>191500 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-11 <RST_RCVD:3>-10 <GRIDSQUARE:4>FN03 <EOR>\n"
            "<CALL:6>BY1LOG <QSO_DATE:8>20261126 <TIME_ON:6>210000 <BAND:3>40M <FREQ:5>7.074 <MODE:3>FT8 <RST_SENT:3>+02 <RST_RCVD:3>-01 <GRIDSQUARE:4>OM99 <EOR>\n"
            "<CALL:5>JA1AA <QSO_DATE:8>20261127 <TIME_ON:6>010203 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-06 <RST_RCVD:3>-09 <GRIDSQUARE:4>PM95 <EOR>\n"
            "<CALL:5>F5BZB <QSO_DATE:8>20261127 <TIME_ON:6>010500 <BAND:3>20M <FREQ:6>14.074 <MODE:3>FT8 <RST_SENT:3>-10 <RST_RCVD:3>-08 <GRIDSQUARE:4>JN18 <EOR>\n",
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
        sim.sim_set_paced_tx.argtypes = [ctypes.c_uint32]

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
        ft8.ft8_sim_decode_meta.argtypes = [
            ctypes.c_int, ctypes.c_uint, ctypes.c_char_p, ctypes.c_char_p,
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
        ]
        ft8.ft8_sim_decode_meta.restype = ctypes.c_int
        ft8.ft8_sim_call_country.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        ft8.ft8_sim_grid_worked.argtypes = [ctypes.c_char_p]
        ft8.ft8_sim_grid_worked.restype = ctypes.c_int
        ft8.ft8_sim_log_state.argtypes = [
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
        ]
        ft8.ft8_sim_auto_state.restype = ctypes.c_int
        ft8.ft8_sim_full_enabled.restype = ctypes.c_int
        ft8.ft8_sim_full_count.restype = ctypes.c_int
        ft8.ft8_sim_full_done.restype = ctypes.c_int
        ft8.ft8_sim_tx_selection.restype = ctypes.c_int
        ft8.ft8_sim_tx_text.restype = ctypes.c_char_p
        ft8.ft8_sim_cfg_auto.argtypes = [
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
        ]
        ft8.ft8_sim_inject_rx.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.c_uint, ctypes.c_int]
        ft8.ft8_sim_tx_phase.restype = ctypes.c_int
        ft8.ft8_sim_focus_col.restype = ctypes.c_int
        ft8.ft8_sim_focus_row.restype = ctypes.c_int
        ft8.ft8_sim_col_scroll.argtypes = [ctypes.c_int]
        ft8.ft8_sim_col_scroll.restype = ctypes.c_int
        ft8.ft8_sim_dx_call.restype = ctypes.c_char_p

        try:
            sim.sim_init(str(sd_root).encode("utf-8"))
            assert sim.sim_start_plugin_dll(str(ft8_dll).encode("utf-8")) == 0
            assert wait_for(lambda: sim.sim_flip_count() >= 1, sim, 100, 16), "FT8 V2.0 did not render initial frame"
            # Orphan TOUCH_UP from launcher's OPEN button (Softbar slot 1 = TX NEXT) MUST NOT arm TX!
            sim.sim_touch(199, 456, FXP_TOUCH_UP)
            sim.sim_advance_ms(60)
            assert ft8.ft8_sim_tx_phase() == 0, f"Orphan launcher TOUCH_UP armed TX! tx_phase={ft8.ft8_sim_tx_phase()}"
            assert ft8.ft8_sim_sample_rate() == 8000, f"Expected 8000 Hz, got {ft8.ft8_sim_sample_rate()}"
            assert ft8.ft8_sim_filter_hz() == 3000, f"Expected 3000 Hz filter, got {ft8.ft8_sim_filter_hz()}"
            assert ft8.ft8_sim_worked_check(b"JA1AA", 14074000) == 1, "Pre-loaded ADIF JA1AA not marked worked"
            assert ft8.ft8_sim_worked_check(b"JA1AA", 7074000) == 0, "JA1AA should not be worked on 40m"
            print("[2/7] FT8 V2.0 launched cleanly @ 8kHz / 3kHz filter + orphan TOUCH_UP guard + ADIF OK")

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
            row_meta = {}
            buf = ctypes.create_string_buffer(64)
            cc_buf = ctypes.create_string_buffer(8)
            gr_buf = ctypes.create_string_buffer(8)
            snr = ctypes.c_int()
            hz = ctypes.c_int()
            km = ctypes.c_int()
            wrk = ctypes.c_int()
            hot = ctypes.c_int()
            for i in range(ft8.ft8_sim_decode_count(0)):
                if ft8.ft8_sim_decode_row(0, i, buf, 64, ctypes.byref(snr), ctypes.byref(hz)) == 0:
                    txt = buf.value.decode("ascii")
                    decoded.add(txt)
                    if ft8.ft8_sim_decode_meta(0, i, cc_buf, gr_buf, ctypes.byref(km), ctypes.byref(wrk), ctypes.byref(hot)) == 0:
                        row_meta[txt] = (cc_buf.value.decode("ascii"), gr_buf.value.decode("ascii"), km.value, wrk.value, hot.value)
            missing = EXPECTED_MESSAGES - decoded
            assert not missing, f"Missing FT8 decodes at 8 kHz: {missing}; got={sorted(decoded)}"
            assert len(decoded) >= 20, f"Deep decoder did not run (RAM pool starved?): only {len(decoded)} decodes"

            # Verify ITU country codes, distances, worked flag, and new-grid hot flag
            for sample_call, exp_cc in [
                (b"BG4XYZ", "CN"), (b"BY1PK", "CN"), (b"HL2ABC", "KR"), (b"6K2XYZ", "KR"),
                (b"DS1ABC", "KR"), (b"JA1AA", "JP"), (b"7J1ABC", "JP"), (b"VR2ABC", "HK"),
                (b"BV2ABC", "TW"), (b"DL/K1ABC", "DE"), (b"JA1AA/P", "JP"), (b"W1AW/VE3", "CA"),
                (b"F5RXL", "FR"), (b"EA6VQ", "ES"), (b"HA0DU", "HU"), (b"HB9CQK", "CH"), (b"A92EE", "BH"),
            ]:
                ft8.ft8_sim_call_country(sample_call, cc_buf)
                got_cc = cc_buf.value.decode("ascii")
                assert got_cc == exp_cc, f"Country mismatch for {sample_call!r}: got={got_cc!r}, exp={exp_cc!r}"
            assert ft8.ft8_sim_grid_worked(b"PM95") == 1 and ft8.ft8_sim_grid_worked(b"JN18") == 1
            assert ft8.ft8_sim_grid_worked(b"IN94") == 0 and ft8.ft8_sim_grid_worked(b"KN07") == 0

            # CQ F5RXL IN94 -> unworked, unworked grid IN94, CQ -> hot == 1, FR, distance > 8000 km from PM01
            m_cq = row_meta["CQ F5RXL IN94"]
            assert m_cq[0] == "FR" and m_cq[1] == "IN94" and 8000 <= m_cq[2] <= 12000 and m_cq[3] == 0 and m_cq[4] == 1, f"Bad CQ meta: {m_cq}"
            # W1FC F5BZB -08 -> worked (F5BZB in ADIF with JN18), FR, cached grid JN18 -> km > 8000, worked == 1, hot == 0
            m_wrk = row_meta["W1FC F5BZB -08"]
            assert m_wrk[0] == "FR" and m_wrk[1] == "JN18" and 8000 <= m_wrk[2] <= 12000 and m_wrk[3] == 1 and m_wrk[4] == 0, f"Bad worked meta: {m_wrk}"
            # K1JT HA0DU KN07 -> unworked grid KN07, but NOT CQ/RR/RR73 -> hot == 0
            m_qso = row_meta["K1JT HA0DU KN07"]
            assert m_qso[0] == "HU" and m_qso[1] == "KN07" and 7000 <= m_qso[2] <= 11000 and m_qso[3] == 0 and m_qso[4] == 0, f"Bad QSO meta: {m_qso}"
            # XE2X HA2NP RR73 -> HU, unworked
            m_rr = row_meta["XE2X HA2NP RR73"]
            assert m_rr[0] == "HU" and m_rr[3] == 0, f"Bad RR73 meta: {m_rr}"
            print(f"[3/7] 8 kHz Worker decoded {len(decoded)}/{len(EXPECTED_MESSAGES)} + CC/km/worked/new-grid verified")

            # [4/7] SUB dial scroll + column switch + FUNC direct QSO + MAIN dial + Page 3 SYNC DT
            sc0 = ft8.ft8_sim_col_scroll(0)
            sim.sim_dial(FXP_DIAL_SUB, -25)  # Scroll highlight up to very top of col 0
            assert wait_for(lambda: ft8.ft8_sim_focus_row() >= 0 and ft8.ft8_sim_col_scroll(0) < sc0, sim, 40, 16), (
                f"SUB dial did not scroll col 0: focus={ft8.ft8_sim_focus_row()} sc={ft8.ft8_sim_col_scroll(0)}/{sc0}"
            )
            sim.sim_advance_ms(120)
            assert save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_operate.png") > 50_000
            # Press FUNC knob -> directly initiate QSO with highlighted station!
            sim.sim_key(FXP_KEY_FUNC, FXP_KEY_PRESS)
            sim.sim_advance_ms(40)
            sim.sim_key(FXP_KEY_FUNC, FXP_KEY_RELEASE)
            assert wait_for(lambda: ft8.ft8_sim_tx_phase() == 1 and len(ft8.ft8_sim_dx_call()) > 0, sim, 40, 16), (
                f"FUNC key did not start QSO: tx_phase={ft8.ft8_sim_tx_phase()} dx={ft8.ft8_sim_dx_call()}"
            )
            # Halt TX cleanly via BACK
            sim.sim_key(FXP_KEY_BACK, FXP_KEY_PRESS)
            sim.sim_advance_ms(40)
            sim.sim_key(FXP_KEY_BACK, FXP_KEY_RELEASE)
            assert wait_for(lambda: ft8.ft8_sim_tx_phase() == 0, sim, 40, 16)
            # Press SUB dial -> toggle active focus column 0 -> 1 -> 0
            assert ft8.ft8_sim_focus_col() == 0
            sim.sim_key(FXP_KEY_SUB_DIAL, FXP_KEY_PRESS)
            sim.sim_advance_ms(40)
            sim.sim_key(FXP_KEY_SUB_DIAL, FXP_KEY_RELEASE)
            assert wait_for(lambda: ft8.ft8_sim_focus_col() == 1, sim, 40, 16)
            sim.sim_key(FXP_KEY_SUB_DIAL, FXP_KEY_PRESS)
            sim.sim_advance_ms(40)
            sim.sim_key(FXP_KEY_SUB_DIAL, FXP_KEY_RELEASE)
            assert wait_for(lambda: ft8.ft8_sim_focus_col() == 0, sim, 40, 16)

            tap(sim, 380, 36 + 100)
            assert wait_for(lambda: 900 <= ft8.ft8_sim_rx_hz() <= 1700, sim, 40, 16)
            wf_hz = ft8.ft8_sim_rx_hz()
            sim.sim_dial(FXP_DIAL_MAIN, 2)
            assert wait_for(lambda: ft8.ft8_sim_rx_hz() == wf_hz + 20, sim, 40, 16)

            tap(sim, 465, 456)  # Softbar slot 3 -> Page 3 BANDS & SYNC
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 3, sim, 40, 16)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_bands.png")

            tap(sim, 199, 456)  # Softbar slot 1 -> SYNC DT
            assert wait_for(lambda: ft8.ft8_sim_time_offset_ms() != 0, sim, 40, 16), "SYNC DT did not update offset"
            tap(sim, 66, 456)   # BACK to Page 1
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 1, sim, 40, 16)
            print("[4/7] SUB dial scroll/switch, FUNC QSO, MAIN dial & Page 3 SYNC DT verified")

            # [5/7] Fake-It Split (TX audio = 1000 Hz) + 8 kHz audio task TX + loopback RX
            sim.sim_set_paced_tx(40)
            tap(sim, 260, 36 + 100)  # waterfall tap around ~1000 Hz
            assert wait_for(lambda: ft8.ft8_sim_tx_hz() < 1500, sim, 30, 16)
            tap(sim, 332, 456)  # Softbar slot 2 -> Page 2 TX & QUEUE
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 2, sim, 40, 16)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_tx.png")
            tap(sim, 332, 456)  # Softbar slot 2 on Page 2 -> CALL CQ
            tap(sim, 66, 456)   # BACK to Page 1

            # Wait up to 56s sim time for next slot boundary + paced 12.64s TX completion
            saved_tx_live = False
            for _ in range(1400):
                sim.sim_advance_ms(40)
                if not saved_tx_live and ft8.ft8_sim_tx_phase() == 2 and ft8.ft8_sim_tx_capture_count() >= 4000:
                    sim.sim_advance_ms(120)
                    assert ft8.ft8_sim_tx_phase() == 2, "TX already ended before live capture"
                    save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_tx_live.png")
                    saved_tx_live = True
                if ft8.ft8_sim_tx_capture_count() >= 101120 and ft8.ft8_sim_split_active() == 0:
                    sim.sim_advance_ms(40)
                    break
            sim.sim_set_paced_tx(0)
            assert saved_tx_live, "Never captured live TX frame preview"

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

            # [7/8] ADIF Logbook Browser + AUTO QSO + FULL AUTO + SETUP persistence + TX freq lock
            tap(sim, 600, 456)  # Softbar slot 4 -> Page 4 SETUP
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 4, sim, 40, 16)
            # Test ADIF Logbook browsing via SUB DIAL + FUNC detail modal + band filter
            l_cnt, l_sel, l_det, l_bnd = ctypes.c_int(), ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
            ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd))
            assert l_cnt.value >= 11 and l_sel.value == 0 and l_det.value == 0 and l_bnd.value == 0
            sim.sim_dial(FXP_DIAL_SUB, 3)  # Scroll down 3 QSOs in logbook
            assert wait_for(lambda: (ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd)), l_sel.value == 3)[1], sim, 40, 16)
            sim.sim_advance_ms(120)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_setup.png")
            # Press FUNC -> open QSO detail modal
            sim.sim_key(FXP_KEY_FUNC, FXP_KEY_PRESS)
            sim.sim_advance_ms(40)
            sim.sim_key(FXP_KEY_FUNC, FXP_KEY_RELEASE)
            assert wait_for(lambda: (ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd)), l_det.value == 1)[1], sim, 40, 16)
            sim.sim_advance_ms(120)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_log_detail.png")
            # Close detail via BACK, test band filter cycle (ALL -> 40M -> 20M -> ALL)
            sim.sim_key(FXP_KEY_BACK, FXP_KEY_PRESS)
            sim.sim_advance_ms(40)
            sim.sim_key(FXP_KEY_BACK, FXP_KEY_RELEASE)
            assert wait_for(lambda: (ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd)), l_det.value == 0)[1], sim, 40, 16)
            tap(sim, 736, 60)  # Band filter pill -> 40M (3 QSOs)
            assert wait_for(lambda: (ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd)), l_bnd.value == 3 and l_cnt.value == 3)[1], sim, 40, 16)
            tap(sim, 736, 60)  # 40M -> 20M (8 QSOs)
            assert wait_for(lambda: (ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd)), l_bnd.value == 5 and l_cnt.value == 8)[1], sim, 40, 16)
            tap(sim, 736, 60)  # 20M -> ALL (11 QSOs)
            assert wait_for(lambda: (ft8.ft8_sim_log_state(ctypes.byref(l_cnt), ctypes.byref(l_sel), ctypes.byref(l_det), ctypes.byref(l_bnd)), l_bnd.value == 0 and l_cnt.value == 11)[1], sim, 40, 16)

            # Toggle ONLY NEW GRID, CHASE RR73:OFF, AUTO CQ:OFF, CQ ROUNDS 4->5 (auto-saved to SD)
            tap(sim, 110, 208)  # ONLY NEW CALL -> ONLY NEW GRID
            tap(sim, 296, 208)  # CHASE RR73:ON -> OFF
            tap(sim, 110, 256)  # AUTO CQ:ON -> OFF
            tap(sim, 344, 164)  # CQ ROUNDS + (4 -> 5)
            c_tgt, c_rr, c_acq, c_cqr = ctypes.c_int(), ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
            ft8.ft8_sim_cfg_auto(ctypes.byref(c_tgt), ctypes.byref(c_rr), ctypes.byref(c_acq), ctypes.byref(c_cqr))
            assert (c_tgt.value, c_rr.value, c_acq.value, c_cqr.value) == (1, 0, 0, 5), (
                f"SETUP toggles mismatch: {(c_tgt.value, c_rr.value, c_acq.value, c_cqr.value)}"
            )
            tap(sim, 66, 456)  # BACK to Page 1
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 1, sim, 40, 16)

            # Start FULL AUTO on Page 2, keeping TX freq locked!
            locked_tx_hz = ft8.ft8_sim_tx_hz()
            tap(sim, 332, 456)  # Page 2 TX & QUEUE
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 2, sim, 40, 16)
            tap(sim, 632, 149)  # START FULL AUTO
            assert wait_for(lambda: ft8.ft8_sim_full_enabled() == 1, sim, 30, 16)
            # Clear any existing queue from earlier WAV by stopping & verifying strict filters:
            # First inject worked grid (PM95) and RR73 (disabled) after halting existing auto QSO
            tap(sim, 728, 456)  # HALT TX stops FULL AUTO
            assert wait_for(lambda: ft8.ft8_sim_full_enabled() == 0, sim, 30, 16)
            # Relaunch clean after saving SETUP settings to verify SD persistence + clean queue!
            assert sim.sim_stop_plugin() == 0, "FT8 V2.0 did not exit cleanly with 0"
            cfg_bin = sd_root / "PLUGINS/DATA/ft8/config.bin"
            assert cfg_bin.exists() and cfg_bin.stat().st_size > 0, "config.bin not saved"

            assert sim.sim_start_plugin_dll(str(ft8_dll).encode("utf-8")) == 0
            assert wait_for(lambda: sim.sim_flip_count() >= 1, sim, 100, 16)
            assert ft8.ft8_sim_my_call() == b"BG5XYZ"
            ft8.ft8_sim_cfg_auto(ctypes.byref(c_tgt), ctypes.byref(c_rr), ctypes.byref(c_acq), ctypes.byref(c_cqr))
            assert (c_tgt.value, c_rr.value, c_acq.value, c_cqr.value) == (1, 0, 0, 5), (
                f"Persisted SETUP mismatch after relaunch: {(c_tgt.value, c_rr.value, c_acq.value, c_cqr.value)}"
            )

            # Test FULL AUTO with ONLY NEW GRID + CHASE RR73:OFF + AUTO CQ:OFF + TX FREQ LOCKED
            locked_tx_hz = ft8.ft8_sim_tx_hz()
            tap(sim, 332, 456)  # Page 2 TX & QUEUE
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 2, sim, 40, 16)
            tap(sim, 632, 149)  # START FULL AUTO
            assert wait_for(lambda: ft8.ft8_sim_full_enabled() == 1, sim, 30, 16)
            # Queue empty + AUTO CQ OFF -> stays silent (IDLE)
            assert ft8.ft8_sim_tx_phase() == 0, "AUTO CQ OFF should not arm CQ when queue empty"

            # Worked grid PM95 and RR73 (CHASE RR73 OFF) MUST be ignored
            ft8.ft8_sim_inject_rx(b"CQ JA1BB PM95", -5, 1100, 0)
            ft8.ft8_sim_inject_rx(b"W1AW HL2XYZ RR73", -4, 1200, 0)
            assert ft8.ft8_sim_tx_phase() == 0 and ft8.ft8_sim_full_count() == 0, (
                f"Filtered rows leaked into FULL AUTO: phase={ft8.ft8_sim_tx_phase()} cnt={ft8.ft8_sim_full_count()}"
            )

            # New grid OM89 CQ at 1120 Hz -> immediately picked, TX freq MUST stay locked!
            ft8.ft8_sim_inject_rx(b"CQ BG4ABC OM89", -9, 1120, 0)
            ft8.ft8_sim_inject_rx(b"CQ VR2DEF OL72", -12, 1340, 0)  # 2nd target queued
            sim.sim_advance_ms(120)
            save_rgb565_png(sim.sim_front_fb(), PREVIEW_DIR / "ft8_v20_tx.png")
            assert ft8.ft8_sim_dx_call() == b"BG4ABC", f"Expected BG4ABC, got {ft8.ft8_sim_dx_call()}"
            assert ft8.ft8_sim_tx_selection() == 0 and ft8.ft8_sim_tx_phase() == 1
            assert ft8.ft8_sim_tx_hz() == locked_tx_hz, f"TX freq moved! {ft8.ft8_sim_tx_hz()} != {locked_tx_hz}"
            assert ft8.ft8_sim_full_count() == 1

            # Complete AUTO QSO handshake: RX report -> TX3, RX RR73 -> ADIF log + TX5, TX5 done -> next target VR2DEF!
            ft8.ft8_sim_inject_rx(b"BG5XYZ BG4ABC -08", -8, 1120, 0)
            assert ft8.ft8_sim_tx_selection() == 2, f"Expected TX3, got {ft8.ft8_sim_tx_selection()}"
            assert b"R-08" in ft8.ft8_sim_tx_text(), f"Bad TX3 text: {ft8.ft8_sim_tx_text()}"
            assert ft8.ft8_sim_tx_hz() == locked_tx_hz

            ft8.ft8_sim_inject_rx(b"BG5XYZ BG4ABC RR73", -7, 1120, 0)
            assert ft8.ft8_sim_worked_check(b"BG4ABC", 14074000) == 1, "BG4ABC not logged on RR73"
            assert ft8.ft8_sim_grid_worked(b"OM89") == 1, "OM89 grid not marked worked"
            assert ft8.ft8_sim_tx_selection() == 4, f"Expected TX5 (73), got {ft8.ft8_sim_tx_selection()}"

            # Advance until TX5 finishes -> full_done == 1 and automatically advances to VR2DEF!
            assert wait_for(lambda: ft8.ft8_sim_full_done() >= 1 and ft8.ft8_sim_dx_call() == b"VR2DEF", sim, 600, 40), (
                f"FULL AUTO did not advance to VR2DEF: done={ft8.ft8_sim_full_done()} dx={ft8.ft8_sim_dx_call()}"
            )
            assert ft8.ft8_sim_tx_hz() == locked_tx_hz, "TX freq changed after FULL AUTO target switch!"

            # Finish VR2DEF QSO too so queue becomes empty, then verify AUTO CQ + CHASE RR73!
            ft8.ft8_sim_inject_rx(b"BG5XYZ VR2DEF RR73", -11, 1340, 0)
            assert wait_for(lambda: ft8.ft8_sim_full_done() >= 2 and ft8.ft8_sim_tx_phase() == 0, sim, 900, 40), (
                f"VR2DEF QSO did not finish: done={ft8.ft8_sim_full_done()} phase={ft8.ft8_sim_tx_phase()}"
            )

            # Enable ONLY NEW CALL + CHASE RR73:ON + AUTO CQ:ON on SETUP -> empty queue starts AUTO CQ -> RR73 interrupts!
            tap(sim, 728, 456)  # HALT TX
            tap(sim, 66, 456)   # Page 1
            tap(sim, 600, 456)  # Page 4 SETUP
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 4, sim, 40, 16)
            tap(sim, 110, 208)  # ONLY NEW GRID -> ONLY NEW CALL
            tap(sim, 296, 208)  # CHASE RR73:OFF -> ON
            tap(sim, 110, 256)  # AUTO CQ:OFF -> ON
            tap(sim, 66, 456)   # Page 1
            tap(sim, 332, 456)  # Page 2 TX
            assert wait_for(lambda: ft8.ft8_sim_cur_page() == 2, sim, 40, 16)
            tap(sim, 632, 149)  # START FULL AUTO -> queue empty + AUTO CQ ON -> arms FT8_TX_CQ (5)!
            assert wait_for(lambda: ft8.ft8_sim_auto_state() == 2 and ft8.ft8_sim_tx_selection() == 5, sim, 40, 16), (
                f"Expected AUTO_CQ armed: state={ft8.ft8_sim_auto_state()} sel={ft8.ft8_sim_tx_selection()}"
            )
            # Now inject an RR73 station -> FULL AUTO interrupts AUTO_CQ to chase HL2XYZ with TX freq locked!
            ft8.ft8_sim_inject_rx(b"W1AW HL2XYZ RR73", -6, 880, 0)
            assert wait_for(lambda: ft8.ft8_sim_dx_call() == b"HL2XYZ" and ft8.ft8_sim_tx_selection() == 0, sim, 40, 16), (
                f"RR73 chase failed: dx={ft8.ft8_sim_dx_call()} sel={ft8.ft8_sim_tx_selection()}"
            )
            assert ft8.ft8_sim_tx_hz() == locked_tx_hz, "TX freq changed during RR73 chase!"
            tap(sim, 728, 456)  # HALT TX cleanly
            assert sim.sim_stop_plugin() == 0
            print("[7/7] [PASS] AUTO QSO + FULL AUTO + AUTO CQ + RR73 chase + TX lock + SD config persistence PASS")
        finally:
            unload_dll(ft8)
            unload_dll(sim)


if __name__ == "__main__":
    main()
