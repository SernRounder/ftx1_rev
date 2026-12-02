#!/usr/bin/env python3
"""Benchmark the FT8 DEEP decoder in the FXP simulator against WSJT-X deep mode.

Feeds one 15-second recording through the plugin as the radio would (slot-aligned,
80 ms audio blocks) and reports the decoded list, per-phase wall-clock cost and
the difference to the reference list produced by ``jt9 -8 -d 3``.
"""

from __future__ import annotations

import argparse
import ctypes
import math
import random
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

from test_ft8_fxp import compile_sim_and_plugin, load_wav_8k, unload_dll, wait_for

ROOT = Path(__file__).resolve().parents[2]
PERIOD = 15000
PHASES = ("fft_tail", "find_cands", "quick_decode", "deep_scan", "subtract", "refft")
STAT_NAMES = ("acquires", "demods", "pass_a", "pass_d", "osd_runs", "bp_runs", "post_gate_demods")
PHASE_CONSTS = {"fft_tail": None, "find_cands": 1, "quick_decode": 2, "deep_scan": 3,
                "subtract": 4, "refft": 5}
FFT_TAIL, FIND, QUICK, DEEP, SUB, REFFT = range(6)


def load_reference(path: Path) -> dict[str, tuple[int, int]]:
    rows: dict[str, tuple[int, int]] = {}
    for line in path.read_text().splitlines():
        parts = line.split("~")
        if len(parts) != 2:
            continue
        head = parts[0].split()
        rows[parts[1].strip()] = (int(head[1]), int(head[3]))
    return rows


def run(build_dir: Path, wav: Path, deep: int, trace: bool) -> tuple[dict[str, tuple[int, int]], dict, list[str]]:
    sim_path, app_path = compile_sim_and_plugin(build_dir)
    sd = build_dir / "sd"
    sd.mkdir(exist_ok=True)
    (sd / "LOG").mkdir(exist_ok=True)
    (sd / "LOG/FXP_LOG.ADI").write_text("", encoding="ascii")
    sim, app = ctypes.CDLL(str(sim_path)), ctypes.CDLL(str(app_path))
    sim.sim_init.argtypes = [ctypes.c_char_p]
    sim.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
    sim.sim_start_plugin_dll.restype = ctypes.c_int
    sim.sim_stop_plugin.restype = ctypes.c_int
    sim.sim_advance_ms.argtypes = [ctypes.c_uint32]
    sim.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
    sim.sim_flip_count.restype = ctypes.c_uint32
    app.ft8_sim_utc_ms.restype = ctypes.c_uint64
    app.ft8_sim_decode_runs.restype = ctypes.c_uint32
    app.ft8_sim_worker_busy.restype = ctypes.c_int
    app.ft8_sim_set_deep.argtypes = [ctypes.c_int]
    app.ft8_sim_trace_set.argtypes = [ctypes.c_int, ctypes.c_int]
    app.ft8_sim_trace_take.argtypes = [ctypes.c_char_p, ctypes.c_int]
    app.ft8_sim_trace_take.restype = ctypes.c_int
    app.ft8_sim_deep_stats.argtypes = [ctypes.POINTER(ctypes.c_int)]
    for name in ("ft8_sim_phase_ms", "ft8_sim_job_ms"):
        fn = getattr(app, name)
        fn.argtypes = [ctypes.c_int]
        fn.restype = ctypes.c_double
    app.ft8_sim_decode_row.argtypes = [
        ctypes.c_int, ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_uint),
    ]
    app.ft8_sim_decode_row.restype = ctypes.c_int

    try:
        sim.sim_init(str(sd).encode("utf-8"))
        assert sim.sim_start_plugin_dll(str(app_path).encode("utf-8")) == 0
        assert wait_for(lambda: sim.sim_flip_count() >= 1, sim, 200, 16)
        app.ft8_sim_set_deep(deep)
        app.ft8_sim_trace_set(1 if trace else 0, 1)
        pcm = load_wav_8k(wav)
        # Start the recording exactly on a slot boundary, as the radio would.
        sim.sim_advance_ms(PERIOD - app.ft8_sim_utc_ms() % PERIOD)
        sim.sim_advance_ms(1)
        runs_before = app.ft8_sim_decode_runs()
        arr_t = ctypes.c_int16 * 800
        for start in range(0, PERIOD * 8, 800):
            block = pcm[start : start + 800]
            block = block + [0] * (800 - len(block))
            sim.sim_push_pcm(arr_t(*block), 800)
            sim.sim_advance_ms(100)
        wall0 = time.perf_counter()
        assert wait_for(lambda: app.ft8_sim_decode_runs() > runs_before and app.ft8_sim_worker_busy() == 0, sim, 400, 25), "decode did not finish"
        feed_wall = time.perf_counter() - wall0
        rows: dict[str, tuple[int, int]] = {}
        for parity in (0, 1):
            count = app.ft8_sim_decode_count(parity)
            for i in range(count):
                text = ctypes.create_string_buffer(128)
                hz = ctypes.c_uint()
                snr = ctypes.c_int()
                if app.ft8_sim_decode_row(parity, i, text, 128, ctypes.byref(snr), ctypes.byref(hz)) == 0:
                    rows[text.value.decode("ascii").strip()] = (snr.value, hz.value)
        timing = {
            "first_batch_ms": app.ft8_sim_job_ms(0),
            "total_ms": app.ft8_sim_job_ms(1),
            "phases_ms": {name: app.ft8_sim_phase_ms(idx) for idx, name in enumerate(PHASES)},
            "feed_wall_s": feed_wall,
        }
        stats = (ctypes.c_int * 8)()
        app.ft8_sim_deep_stats(stats)
        timing["stats"] = dict(zip(STAT_NAMES, list(stats)))
        buf = ctypes.create_string_buffer(1 << 17)
        n = app.ft8_sim_trace_take(buf, len(buf))
        trace_lines = buf.raw[:n].decode("ascii", "replace").splitlines() if n else []
        return rows, timing, trace_lines
    finally:
        sim.sim_stop_plugin()
        unload_dll(app)
        unload_dll(sim)


def synth_ft8_tones(app, text: str, freq_hz: float, snr_db: float, seed: int, sigma: float = 3500.0) -> list[int]:
    """Synthesize a 15-second 8 kHz FT8 GFSK frame + white Gaussian noise at WSJT-X 2.5 kHz SNR."""
    tones = (ctypes.c_uint8 * 79)()
    rc = app.ft8_dsp_tx_encode(0, text.encode("ascii"), 0, tones)
    assert rc == 0, f"ft8_dsp_tx_encode failed for {text!r}"
    rng = random.Random(seed)
    n_total = PERIOD * 8
    sps = 1280
    lead = 4000  # 0.5 s
    amp = sigma * math.sqrt(1.25 * (10.0 ** (snr_db / 10.0)))
    pcm = [max(-32768, min(32767, int(rng.gauss(0.0, sigma)))) for _ in range(n_total)]
    phase = rng.uniform(0.0, 2.0 * math.pi)
    k_phase = 2.0 * math.pi / 8000.0
    frame_len = 79 * sps
    for n in range(frame_len):
        sym = n // sps
        f_inst = freq_hz + tones[sym] * 6.25
        phase += f_inst * k_phase
        env = 1.0
        if n < 160:
            env = 0.5 * (1.0 - math.cos(math.pi * n / 160.0))
        elif n >= frame_len - 160:
            env = 0.5 * (1.0 + math.cos(math.pi * (n - (frame_len - 160)) / 160.0))
        v = pcm[lead + n] + int(amp * env * math.sin(phase) + 0.5)
        pcm[lead + n] = max(-32768, min(32767, v))
    return pcm


def run_stress(build_dir: Path, wav: Path, reference: dict[str, tuple[int, int]]) -> None:
    """Verify: (1) 0 false decodes on 20 pure-noise slots, (2) AWGN weak-signal + QSO AP,
    (3) cross-slot T + T+1 delayed streaming with zero dropped slots."""
    sim_path, app_path = compile_sim_and_plugin(build_dir)
    sd = build_dir / "sd_stress"
    sd.mkdir(exist_ok=True)
    (sd / "LOG").mkdir(exist_ok=True)
    (sd / "LOG/FXP_LOG.ADI").write_text("", encoding="ascii")
    sim, app = ctypes.CDLL(str(sim_path)), ctypes.CDLL(str(app_path))
    sim.sim_init.argtypes = [ctypes.c_char_p]
    sim.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
    sim.sim_start_plugin_dll.restype = ctypes.c_int
    sim.sim_stop_plugin.restype = ctypes.c_int
    sim.sim_advance_ms.argtypes = [ctypes.c_uint32]
    sim.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
    sim.sim_flip_count.restype = ctypes.c_uint32
    app.ft8_sim_utc_ms.restype = ctypes.c_uint64
    app.ft8_sim_decode_runs.restype = ctypes.c_uint32
    app.ft8_sim_worker_busy.restype = ctypes.c_int
    app.ft8_sim_set_deep.argtypes = [ctypes.c_int]
    app.ft8_sim_set_qso.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint, ctypes.c_uint]
    app.ft8_dsp_tx_encode.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_uint8)]
    app.ft8_dsp_tx_encode.restype = ctypes.c_int
    app.ft8_sim_decode_row.argtypes = [
        ctypes.c_int, ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_uint),
    ]
    app.ft8_sim_decode_row.restype = ctypes.c_int

    def read_col(col: int) -> list[str]:
        out = []
        buf = ctypes.create_string_buffer(128)
        snr, hz = ctypes.c_int(), ctypes.c_uint()
        for i in range(app.ft8_sim_decode_count(col)):
            if app.ft8_sim_decode_row(col, i, buf, 128, ctypes.byref(snr), ctypes.byref(hz)) == 0:
                out.append(buf.value.decode("ascii").strip())
        return out

    def feed_slot(pcm: list[int], wait_done: bool = True) -> tuple[int, list[str]]:
        rem = PERIOD - (app.ft8_sim_utc_ms() % PERIOD)
        if rem < PERIOD:
            sim.sim_advance_ms(rem)
        sim.sim_advance_ms(1)
        col = int((app.ft8_sim_utc_ms() // PERIOD) & 1)
        runs_before = app.ft8_sim_decode_runs()
        step = 800  # 100 ms @ 8 kHz (fits rx_audio_tmp[1024])
        arr_t = ctypes.c_int16 * step
        for start in range(0, PERIOD * 8, step):
            blk = pcm[start : start + step]
            if len(blk) < step:
                blk = blk + [0] * (step - len(blk))
            sim.sim_push_pcm(arr_t(*blk), step)
            sim.sim_advance_ms(100)
        if wait_done:
            assert wait_for(lambda: app.ft8_sim_decode_runs() > runs_before and app.ft8_sim_worker_busy() == 0, sim, 400, 25)
            sim.sim_advance_ms(32)
        return col, read_col(col)

    try:
        sim.sim_init(str(sd).encode("utf-8"))
        assert sim.sim_start_plugin_dll(str(app_path).encode("utf-8")) == 0
        assert wait_for(lambda: sim.sim_flip_count() >= 1, sim, 200, 16)
        app.ft8_sim_set_deep(1)

        # 1) Pure Gaussian noise: 20 slots -> MUST have 0 false decodes!
        false_decodes: list[str] = []
        for s in range(20):
            rng = random.Random(1000 + s)
            noise = [max(-32768, min(32767, int(rng.gauss(0.0, 3500.0)))) for _ in range(PERIOD * 8)]
            _, rows = feed_slot(noise)
            false_decodes.extend(rows)
        print(f"[STRESS 1/3] Pure Gaussian noise (20 slots): {len(false_decodes)} false decodes")
        assert len(false_decodes) == 0, f"False decodes on pure noise: {false_decodes}"

        # 2) AWGN weak-signal sensitivity + QSO AP boost
        app.ft8_sim_set_qso(b"BG5XYZ", b"K1JT", 1500, 1)
        for snr_db, msg in ((-18.0, "CQ K1JT FN20"), (-20.0, "CQ K1JT FN20"),
                            (-22.0, "BG5XYZ K1JT R-15"), (-23.0, "BG5XYZ K1JT RR73")):
            ok_cnt = 0
            trials = 5
            for t in range(trials):
                pcm = synth_ft8_tones(app, msg, 1500.0, snr_db, seed=5000 + int(-snr_db * 100) + t)
                _, rows = feed_slot(pcm)
                if msg in rows:
                    ok_cnt += 1
            print(f"[STRESS 2/3] AWGN {snr_db:+.0f} dB ({msg!r}): {ok_cnt}/{trials} decoded")
            if snr_db >= -20.0:
                assert ok_cnt == trials, f"Expected 5/5 at {snr_db} dB, got {ok_cnt}/{trials}"
            elif snr_db == -22.0:
                assert ok_cnt >= 4, f"Expected >=4/5 at -22 dB QSO AP, got {ok_cnt}/{trials}"
            elif snr_db == -23.0:
                assert ok_cnt >= 3, f"Expected >=3/5 at -23 dB QSO AP RR73, got {ok_cnt}/{trials}"

        # 3) Back-to-back cross-slot delayed streaming (Slot T = 21-station WAV, Slot T+1 = synthetic CQ)
        wav_pcm = load_wav_8k(wav)
        next_pcm = synth_ft8_tones(app, "CQ BG5XYZ PM01", 1200.0, -14.0, seed=9001)
        rem = PERIOD - (app.ft8_sim_utc_ms() % PERIOD)
        if rem < PERIOD:
            sim.sim_advance_ms(rem)
        sim.sim_advance_ms(1)
        col_t = int((app.ft8_sim_utc_ms() // PERIOD) & 1)
        col_t1 = col_t ^ 1
        runs0 = app.ft8_sim_decode_runs()
        arr_t = ctypes.c_int16 * 800
        # Feed Slot T completely (15.0 s) WITHOUT pausing for decode completion, then immediately feed Slot T+1!
        seen_intermediate = False
        for start in range(0, PERIOD * 8, 800):
            blk = wav_pcm[start : start + 800]
            if len(blk) < 800:
                blk = blk + [0] * (800 - len(blk))
            sim.sim_push_pcm(arr_t(*blk), 800)
            sim.sim_advance_ms(100)
            cnt_now = app.ft8_sim_decode_count(col_t)
            if 0 < cnt_now < len(reference):
                seen_intermediate = True
        for start in range(0, PERIOD * 8, 800):
            blk = next_pcm[start : start + 800]
            sim.sim_push_pcm(arr_t(*blk), 800)
            sim.sim_advance_ms(100)
        assert wait_for(lambda: app.ft8_sim_decode_runs() >= runs0 + 2 and app.ft8_sim_worker_busy() == 0, sim, 400, 25)
        sim.sim_advance_ms(32)
        rows_t = read_col(col_t)
        rows_t1 = read_col(col_t1)
        print(f"[STRESS 3/3] Back-to-back T (col {col_t})={len(rows_t)}/{len(reference)} | "
              f"T+1 (col {col_t1})={rows_t1} | incremental_stream_seen={seen_intermediate}")
        assert set(reference).issubset(set(rows_t)), f"Missing in T: {set(reference) - set(rows_t)}"
        assert "CQ BG5XYZ PM01" in rows_t1, f"Slot T+1 dropped or missed: {rows_t1}"
        print("[PASS] All FT8 Deep stress tests passed!")
    finally:
        sim.sim_stop_plugin()
        unload_dll(app)
        unload_dll(sim)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wav", type=Path, default=ROOT / "downloads/210703_133430.wav")
    parser.add_argument("--jt9", type=Path, help="WSJT-X jt9.exe; runs -8 -d 3 for the reference list")
    parser.add_argument("--reference", type=Path, help="Saved jt9 deep output (skips --jt9)")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "work/fxp_build/ft8-deep-sim")
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--quick", action="store_true", help="Also run with DEEP off")
    parser.add_argument("--stress", action="store_true", help="Run noise/AWGN/QSO-AP/cross-slot stress suite")
    parser.add_argument("--trace", action="store_true")
    parser.add_argument("--trace-out", type=Path)
    args = parser.parse_args()

    reference_path = args.reference
    if args.jt9 and not reference_path:
        with tempfile.TemporaryDirectory(prefix="jt9ref-", ignore_cleanup_errors=True) as tmp:
            tmp_path = Path(tmp)
            (tmp_path / args.wav.name).write_bytes(args.wav.read_bytes())
            out = subprocess.check_output(
                [str(args.jt9), "-8", "-d", "3", "-p", "15", "-q", args.wav.name],
                cwd=tmp_path, text=True,
            )
            reference_path = ROOT / "work/fxp_build/ft8-deep-ref/deep.out"
            reference_path.parent.mkdir(parents=True, exist_ok=True)
            reference_path.write_text(out, encoding="ascii")
    reference = load_reference(reference_path) if reference_path else {}
    print(f"reference (jt9 -8 -d 3): {len(reference)} decodes")

    for mode, flag in ([(0, "--quick")] if args.quick else []) + [(1, "DEEP")] * args.repeat:
        rows, timing, trace = run(args.build_dir, args.wav, mode, args.trace)
        label = "QUICK" if mode == 0 else "DEEP"
        print(f"\n=== {label}: {len(rows)} decodes | first batch {timing['first_batch_ms']:.1f} ms | "
              f"total {timing['total_ms']:.1f} ms (PC wall) ===")
        print("  phases: " + ", ".join(f"{k}={v:.1f}" for k, v in timing["phases_ms"].items()))
        print("  calls:  " + ", ".join(f"{k}={v}" for k, v in timing["stats"].items()))
        missing = sorted(set(reference) - set(rows))
        extra = sorted(set(rows) - set(reference))
        for text in sorted(rows, key=lambda t: rows[t][1]):
            snr, hz = rows[text]
            mark = " " if text in reference else "!"
            print(f" {mark} {hz:5d} Hz  snr {snr:4d}  {text}")
        if missing:
            print(f"  missing vs reference ({len(missing)}):")
            for text in missing:
                snr, hz = reference[text]
                print(f"    - {hz:5d} Hz  {snr:3d} dB  {text}")
        if extra:
            print(f"  NOT in reference ({len(extra)}): {extra}")
        if args.trace_out:
            args.trace_out.write_text("\n".join(trace), encoding="ascii")
            print(f"  trace: {len(trace)} lines -> {args.trace_out}")
    if args.stress:
        print()
        run_stress(args.build_dir, args.wav, reference)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
