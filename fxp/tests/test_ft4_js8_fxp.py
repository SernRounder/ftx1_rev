"""Exercise FT4 and JS8 Normal through the FXP canvas and audio simulator."""

from __future__ import annotations

import argparse
import ctypes
import subprocess
import sys
import tempfile
import wave
from array import array
from pathlib import Path

from test_ft8_fxp import compile_sim_and_plugin, load_wav_8k, tap, unload_dll, wait_for

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from fxp.plugins.ft8.build_js8_dictionary import build_js8_dictionary

FT4_PERIOD = 7500
JS8_PERIOD = 15000
FT4_LEAD_SAMPLES = 3600
JS8_LEAD_SAMPLES = 3840


def write_reference_wav(path: Path, pcm: list[int], period_ms: int, lead: int) -> None:
    data = [0] * lead + pcm + [0] * (period_ms * 8 - lead - len(pcm))
    # The reference decoders consume 12 kHz WAV files.
    samples = array("h")
    for i in range(period_ms * 12):
        j, fraction = divmod(i * 2, 3)
        samples.append((data[j] * (3 - fraction) + data[min(j + 1, len(data) - 1)] * fraction) // 3)
    with wave.open(str(path), "wb") as out:
        out.setparams((1, 2, 12000, 0, "NONE", "not compressed"))
        out.writeframes(samples.tobytes())


def run_modes(work: Path, source: Path | None, wsjtx: Path | None, js8call: Path | None) -> None:
    sim_path, app_path = compile_sim_and_plugin(work)
    sd = work / "sd"
    sd.mkdir()
    (sd / "LOG").mkdir()
    (sd / "LOG/FXP_LOG.ADI").write_text(
        "<CALL:5>JA1AA <BAND:3>20M <MODE:3>FT8 <EOR>\n"
        "<CALL:5>JA1BB <BAND:3>20M <MODE:4>MFSK <SUBMODE:3>FT4 <EOR>\n",
        encoding="ascii",
    )
    if source:
        build_js8_dictionary(sd / "PLUGINS/DATA/ft8/JSC", source)
    sim, app = ctypes.CDLL(str(sim_path)), ctypes.CDLL(str(app_path))
    sim.sim_init.argtypes = [ctypes.c_char_p]
    sim.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
    sim.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
    app.ft8_sim_utc_ms.restype = ctypes.c_uint64
    app.ft8_sim_tx_capture_count.restype = ctypes.c_size_t
    app.ft8_sim_tx_capture_ptr.restype = ctypes.POINTER(ctypes.c_int16)
    app.ft8_sim_worked_check.argtypes = [ctypes.c_char_p, ctypes.c_uint64]
    app.ft8_sim_decode_row.argtypes = [
        ctypes.c_int, ctypes.c_uint, ctypes.c_char_p, ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_uint),
    ]

    def choose_mode(mode: int) -> None:
        tap(sim, 430 + mode * 56, 18)
        assert wait_for(lambda: app.ft8_sim_mode() == mode, sim), "Mode button did not switch"

    def tx(expected: int, period: int, signal_ms: int, parity: int) -> list[int]:
        before = sim.sim_tx_begin_count()
        tap(sim, 195, 456)
        assert wait_for(lambda: sim.sim_tx_begin_count() == before + 1, sim, 650, 50)
        slot, elapsed_ms = divmod(app.ft8_sim_utc_ms(), period)
        assert slot % 2 == parity and signal_ms - 40 <= elapsed_ms < signal_ms + 130
        assert wait_for(
            lambda: app.ft8_sim_tx_capture_count() == expected and app.ft8_sim_tx_phase() == 0,
            sim, 650, 50,
        ), f"Unexpected TX output: {app.ft8_sim_tx_capture_count()} samples"
        return list(app.ft8_sim_tx_capture_ptr()[:expected])

    def feed(pcm: list[int], period: int) -> dict[int, str]:
        sim.sim_advance_ms(period - app.ft8_sim_utc_ms() % period)
        sim.sim_advance_ms(1)
        before = app.ft8_sim_decode_runs()
        for start in range(0, len(pcm), 800):
            block = pcm[start : start + 800]
            sim.sim_push_pcm((ctypes.c_int16 * len(block))(*block), len(block))
            sim.sim_advance_ms(len(block) // 8)
        assert wait_for(lambda: app.ft8_sim_decode_runs() > before, sim), "RX worker did not decode"
        sim.sim_advance_ms(30)
        rows = {}
        for parity in (0, 1):
            for i in range(app.ft8_sim_decode_count(parity)):
                text = ctypes.create_string_buffer(128)
                hz = ctypes.c_uint()
                assert app.ft8_sim_decode_row(parity, i, text, len(text), None, ctypes.byref(hz)) == 0
                rows[hz.value] = text.value.decode("ascii")
        return rows

    def enter_js8_text(text: str) -> None:
        tap(sim, 35, 101)
        tap(sim, 390, 398)  # Clear the editor
        for ch in text:
            for row, keys in enumerate(("1234567890", "QWERTYUIOP", "ASDFGHJKL/", "ZXCVBNM -+")):
                if ch in keys:
                    tap(sim, 75 + keys.index(ch) * 69, 224 + row * 44)
                    break
        tap(sim, 660, 398)

    sim.sim_init(str(sd).encode("utf-8"))
    try:
        assert sim.sim_start_plugin_dll(str(app_path).encode("utf-8")) == 0
        assert wait_for(lambda: sim.sim_flip_count() >= 1, sim)
        assert app.ft8_sim_worked_check(b"JA1AA", 14074000)
        assert not app.ft8_sim_worked_check(b"JA1BB", 14074000)
        choose_mode(1)
        assert not app.ft8_sim_worked_check(b"JA1AA", 14080000)
        assert app.ft8_sim_worked_check(b"JA1BB", 14080000)
        tap(sim, 485, 400)  # TX slot B tests the 7.5-second half-slot boundary.
        sim.sim_set_paced_tx(40)
        ft4_pcm = tx(160 + 105 * 384, FT4_PERIOD, 452, 1)
        sim.sim_set_paced_tx(0)
        ft4_wav = work / "260101_000023.wav"
        write_reference_wav(ft4_wav, ft4_pcm, FT4_PERIOD, FT4_LEAD_SAMPLES)
        ft4_rows = feed([0] * FT4_LEAD_SAMPLES + ft4_pcm + [0] * 6000, FT4_PERIOD)
        assert any("CQ BG5XYZ PM01" in text for text in ft4_rows.values()), ft4_rows
        if wsjtx:
            result = subprocess.check_output(
                [str(wsjtx), "-5", "-p", "7", str(ft4_wav)], cwd=work, text=True,
            )
            assert "CQ BG5XYZ PM01" in result, result
        print("FT4 UI, slot timing, transmit audio and decode passed")

        choose_mode(2)
        if source:
            rows = feed(load_wav_8k(source / "media/tests/A_2_3.wav"), JS8_PERIOD)
            assert "N5RML: K0EIA HEARTBEAT SNR -16" in rows.values(), rows
            rows = feed(load_wav_8k(source / "media/tests/A_2_6.wav"), JS8_PERIOD)
            assert any(abs(hz - 1592) <= 8 and text.rstrip() == "W HIDING OUT IN A"
                       for hz, text in rows.items()), rows
            print("JS8Call upstream directed and JSC-compressed RX recordings passed")
        tap(sim, 332, 456)
        enter_js8_text("HELLO")
        js8_pcm = tx(160 + 79 * 1280, JS8_PERIOD, 500, 1)
        js8_wav = work / "260101_000015.wav"
        write_reference_wav(js8_wav, js8_pcm, JS8_PERIOD, JS8_LEAD_SAMPLES)
        js8_rows = feed([0] * JS8_LEAD_SAMPLES + js8_pcm + [0] * 7000, JS8_PERIOD)
        assert "HELLO" in js8_rows.values(), js8_rows
        if js8call:
            result = subprocess.check_output(
                [str(js8call), "-8", "-b", "A", "-d", "2", str(js8_wav)], cwd=work, text=True,
            )
            # Legacy Huffman data for HELLO, with first+last flags.
            assert "XpFFx+++++++" in result, result
        print("JS8 Normal UI, transmit audio and decode passed")

        enter_js8_text("1234567890123456")
        before = sim.sim_tx_begin_count()
        tap(sim, 195, 456)
        assert wait_for(lambda: sim.sim_tx_begin_count() == before + 1 and app.ft8_sim_tx_phase() == 1,
                        sim, 650, 50), "JS8 first frame did not queue the continuation"
        first_slot = app.ft8_sim_utc_ms() // JS8_PERIOD
        offset = app.ft8_app_tx_offset_hz()
        sim.sim_dial(0, 2)  # FXP_DIAL_MAIN adjusts audio frequency offset
        assert wait_for(lambda: app.ft8_sim_tx_hz() != offset, sim)
        assert app.ft8_app_tx_offset_hz() == offset, "JS8 continuation changed audio frequency"
        assert wait_for(lambda: sim.sim_tx_begin_count() == before + 2 and app.ft8_sim_tx_phase() == 0,
                        sim, 1000, 50), "JS8 continuation did not transmit"
        assert app.ft8_sim_utc_ms() // JS8_PERIOD == first_slot + 1
        print("JS8 continuation sent in two consecutive slots")

        tap(sim, 195, 456)
        tap(sim, 35, 101)  # Open the editor while armed
        tap(sim, 728, 456)
        assert wait_for(lambda: app.ft8_sim_tx_phase() == 0, sim), "HALT TX blocked by keyboard"
    finally:
        sim.sim_stop_plugin()
        unload_dll(app)
        unload_dll(sim)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--js8-source", type=Path, help="Test an upstream recording and JSC data")
    parser.add_argument("--wsjtx", type=Path, help="Optional WSJT-X jt9 decoder executable")
    parser.add_argument("--js8call", type=Path, help="Optional JS8Call js8 decoder executable")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="fxp-ft4-js8-", ignore_cleanup_errors=True) as directory:
        run_modes(Path(directory), args.js8_source, args.wsjtx, args.js8call)
