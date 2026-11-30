"""Host C11 unit, equivalence, multi-channel, narrow-IF, and WAV verification for CW Skimmer 2.1."""

from __future__ import annotations

import argparse
from array import array
import ctypes
import math
import random
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

import numpy as np

from build_ft8_menu import ZIG
from test_cw import RATE, audio as cw_audio, dash_fade_audio, raw_audio


PATCH = Path(__file__).resolve().parent
PAYLOAD = PATCH / "payload"
ROOT = PATCH.parent


WRAPPER_C = r"""
#define CW_SKIMMER_HOST 1
#include "cw_skimmer.h"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

EXPORT unsigned cw_host_sizeof_skimmer(void) { return (unsigned)sizeof(struct cw_skimmer); }
EXPORT unsigned cw_host_sizeof_snapshot(void) { return (unsigned)sizeof(struct cw_display_snapshot); }
EXPORT void cw_host_init(struct cw_skimmer *sk) { cw_skimmer_init(sk); }
EXPORT void cw_host_disc(struct cw_skimmer *sk) { cw_skimmer_discontinuity(sk); }
EXPORT void cw_host_pref(struct cw_skimmer *sk, unsigned hz) { cw_skimmer_set_preferred(sk, hz); }
EXPORT void cw_host_feed(struct cw_skimmer *sk, const int16_t *pcm, unsigned count,
                         struct cw_display_snapshot *snap) {
    cw_skimmer_feed(sk, pcm, count, snap);
}
EXPORT int cw_host_frame_cnt(const struct cw_skimmer *sk) { return sk->frame_cnt; }
EXPORT float cw_host_win_enbw(const struct cw_skimmer *sk) {
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < CW_SKIMMER_FFT_N; ++i) {
        int wi = i <= CW_SKIMMER_FFT_N / 2 ? i : (CW_SKIMMER_FFT_N - i);
        double w = (double)sk->win_half[wi];
        s1 += w;
        s2 += w * w;
    }
    return (float)((double)CW_SKIMMER_FS * (s2 / (s1 * s1)));
}
EXPORT int cw_host_active_channels(const struct cw_skimmer *sk) {
    int n = 0;
    for (int i = 0; i < CW_SKIMMER_MAX_CH; ++i)
        if (sk->ch[i].used && sk->ch[i].state != 3)
            ++n;
    return n;
}
EXPORT void cw_host_channel_info(const struct cw_skimmer *sk, int idx, int *used, int *state,
                                 int *hz, int *msg_len) {
    const struct cw_channel *c = &sk->ch[idx];
    *used = c->used;
    *state = c->state;
    *hz = (int)(c->matcher.ibin * ((double)CW_SKIMMER_FS / CW_SKIMMER_FFT_N) + 0.5);
    *msg_len = c->msg_count;
}
EXPORT float cw_host_expf(float x) { return cw_test_expf(x); }
EXPORT float cw_host_logf(float x) { return cw_test_logf(x); }
EXPORT float cw_host_tanhf(float x) { return cw_test_tanhf(x); }
EXPORT float cw_host_sinf(float x) { return cw_test_sinf(x); }
EXPORT float cw_host_cosf(float x) { return cw_test_cosf(x); }
"""


class DisplayOther(ctypes.Structure):
    _fields_ = [
        ("hz", ctypes.c_uint16),
        ("wpm", ctypes.c_uint8),
        ("len", ctypes.c_uint8),
        ("text", ctypes.c_char * 28),
    ]


class DisplaySnapshot(ctypes.Structure):
    _fields_ = [
        ("primary_hz", ctypes.c_uint16),
        ("primary_wpm", ctypes.c_uint16),
        ("level", ctypes.c_uint16),
        ("main_count", ctypes.c_uint8),
        ("active_count", ctypes.c_uint8),
        ("other_count", ctypes.c_uint8),
        ("main_done", ctypes.c_uint8),
        ("main_time", ctypes.c_uint16 * 3),
        ("main_written", ctypes.c_uint32 * 3),
        ("main_len", ctypes.c_uint8 * 3),
        ("pad0", ctypes.c_uint8),
        ("main_text", (ctypes.c_char * 53) * 3),
        ("pad1", ctypes.c_uint8),
        ("others", DisplayOther * 7),
    ]


def compile_host_lib(tmpdir: Path):
    wrap_c = tmpdir / "host_wrap.c"
    wrap_c.write_text(WRAPPER_C, encoding="ascii")
    ext = ".dll" if sys.platform == "win32" else ".so"
    lib_path = tmpdir / f"cw_skimmer_host{ext}"
    flags = ["-O2", "-shared", "-fPIC"] if sys.platform != "win32" else ["-O2", "-shared"]
    subprocess.run([
        str(ZIG), "cc", *flags, "-DCW_SKIMMER_HOST=1",
        "-I", str(PAYLOAD), str(PAYLOAD / "cw_skimmer.c"), str(wrap_c),
        "-o", str(lib_path),
    ], check=True)
    lib = ctypes.CDLL(str(lib_path))
    lib.cw_host_sizeof_skimmer.restype = ctypes.c_uint
    lib.cw_host_sizeof_snapshot.restype = ctypes.c_uint
    lib.cw_host_init.argtypes = [ctypes.c_void_p]
    lib.cw_host_disc.argtypes = [ctypes.c_void_p]
    lib.cw_host_pref.argtypes = [ctypes.c_void_p, ctypes.c_uint]
    lib.cw_host_feed.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int16), ctypes.c_uint,
                                  ctypes.POINTER(DisplaySnapshot)]
    lib.cw_host_frame_cnt.argtypes = [ctypes.c_void_p]
    lib.cw_host_frame_cnt.restype = ctypes.c_int
    lib.cw_host_win_enbw.argtypes = [ctypes.c_void_p]
    lib.cw_host_win_enbw.restype = ctypes.c_float
    lib.cw_host_active_channels.argtypes = [ctypes.c_void_p]
    lib.cw_host_active_channels.restype = ctypes.c_int
    lib.cw_host_channel_info.argtypes = [
        ctypes.c_void_p, ctypes.c_int,
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
    ]
    for fn in ("expf", "logf", "tanhf", "sinf", "cosf"):
        f = getattr(lib, f"cw_host_{fn}")
        f.argtypes = [ctypes.c_float]
        f.restype = ctypes.c_float
    assert lib.cw_host_sizeof_snapshot() == ctypes.sizeof(DisplaySnapshot)
    return lib


def run_pcm(lib, samples, preferred_hz=0, chunk_size=768):
    sz = lib.cw_host_sizeof_skimmer()
    assert sz <= 180000, f"skimmer too large: {sz}"
    buf = ctypes.create_string_buffer(sz)
    snap = DisplaySnapshot()
    lib.cw_host_init(buf)
    if preferred_hz:
        lib.cw_host_pref(buf, preferred_hz)
    pcm_arr = np.asarray(samples, dtype=np.int16)
    for off in range(0, len(pcm_arr), chunk_size):
        chunk = pcm_arr[off:off + chunk_size]
        ptr = chunk.ctypes.data_as(ctypes.POINTER(ctypes.c_int16))
        lib.cw_host_feed(buf, ptr, len(chunk), ctypes.byref(snap))
    return buf, snap


def snap_summary(snap):
    segs = [snap.main_text[i][:snap.main_len[i]].decode("ascii", "replace")
            for i in range(snap.main_count)]
    others = [(snap.others[i].hz, snap.others[i].wpm,
               snap.others[i].text[:snap.others[i].len].decode("ascii", "replace"))
              for i in range(snap.other_count)]
    return {
        "primary_hz": snap.primary_hz,
        "primary_wpm": snap.primary_wpm,
        "active_count": snap.active_count,
        "segs": segs,
        "others": others,
    }


def make_cw_real(text: str, wpm: float, freq_hz: float, amp: float = 4000.0,
                 lead_s: float = 0.25, tail_s: float = 2.0, unspaced: bool = False) -> np.ndarray:
    """Synthesize shaped (5 ms cosine ramp) 16 kHz real CW audio."""
    from test_cw import ALPHABET
    dot_s = 1.2 / wpm
    ramp_n = round(0.005 * RATE)
    units: list[tuple[bool, int]] = [(False, round(lead_s / dot_s))]
    words = text.split()
    for wi, word in enumerate(words):
        for li, ch in enumerate(word):
            code = ALPHABET[ch]
            for mi, sym in enumerate(code):
                if mi:
                    units.append((False, 1))
                units.append((True, 1 if sym == "." else 3))
            if li + 1 < len(word):
                units.append((False, 3))
        if wi + 1 < len(words):
            units.append((False, 3 if unspaced else 7))
    units.append((False, max(1, round(tail_s / dot_s))))

    env_parts = []
    for mark, n_u in units:
        n_samp = max(1, round(n_u * dot_s * RATE))
        if not mark:
            env_parts.append(np.zeros(n_samp, dtype=np.float64))
        else:
            e = np.ones(n_samp, dtype=np.float64)
            r = min(ramp_n, n_samp // 2)
            if r > 0:
                t_r = np.arange(r, dtype=np.float64) / r
                ramp = 0.5 * (1.0 - np.cos(math.pi * t_r))
                e[:r] = ramp
                e[-r:] = ramp[::-1]
            env_parts.append(e)
    env = np.concatenate(env_parts)
    t = np.arange(len(env), dtype=np.float64) / RATE
    return amp * env * np.sin(2.0 * math.pi * freq_hz * t)


def add_awgn(sig: np.ndarray, peak_amp: float, snr_db_2500: float, seed: int = 42) -> np.ndarray:
    """Add AWGN referenced to 2500 Hz bandwidth (standard CW Skimmer SNR metric)."""
    rng = np.random.default_rng(seed)
    p_sig = 0.5 * peak_amp * peak_amp
    snr_lin = 10.0 ** (snr_db_2500 / 10.0)
    # 16 kHz real Nyquist = 8000 Hz -> 8000 / 2500 = 3.2x noise power across full Nyquist band
    p_noise_total = (p_sig / snr_lin) * (RATE / 2.0 / 2500.0)
    noise = rng.normal(0.0, math.sqrt(p_noise_total), len(sig))
    return np.clip(np.round(sig + noise), -32767, 32767).astype(np.int16)


def test_math_and_frontend(lib):
    for x in (-10.0, -3.5, -0.1, 0.0, 0.25, 1.0, 5.5):
        assert abs(lib.cw_host_expf(x) - math.exp(x)) <= max(1e-6, 1e-5 * math.exp(x))
        assert abs(lib.cw_host_tanhf(x) - math.tanh(x)) < 2e-5
    for x in (1e-6, 0.05, 0.707, 1.0, 1.999, 12.34, 1000.0):
        assert abs(lib.cw_host_logf(x) - math.log(x)) < 2e-5
    for x in (-6.0, -1.2, 0.0, 0.7, 3.14159, 6.28):
        assert abs(lib.cw_host_sinf(x) - math.sin(x)) < 5e-5
        assert abs(lib.cw_host_cosf(x) - math.cos(x)) < 5e-5

    sz = lib.cw_host_sizeof_skimmer()
    buf = ctypes.create_string_buffer(sz)
    lib.cw_host_init(buf)
    enbw = lib.cw_host_win_enbw(buf)
    assert abs(enbw - 39.15) < 0.15, f"unexpected ENBW={enbw}"
    print(f"PASS: math + ENBW ({enbw:.2f} Hz), sizeof(cw_skimmer)={sz} B")


def test_single_clean_and_two_segments(lib):
    # Matches test_mode_plugins.py clean hard-keyed audio (F14 sidelobe guard test!)
    s1 = np.asarray(cw_audio([("CQ TEST", 20)], 600, pause_units=25), dtype=np.int16)
    s2 = np.asarray(cw_audio([("CQ CQ DE JA1YXP JA1YXP QRZ QRZ 599 599 73 TU K", 20)], 600, pause_units=25), dtype=np.int16)
    sz = lib.cw_host_sizeof_skimmer()

    for pref in (600, 0):
        buf = ctypes.create_string_buffer(sz)
        snap = DisplaySnapshot()
        lib.cw_host_init(buf)
        if pref:
            lib.cw_host_pref(buf, pref)

        for chunk_src, exp_segs, exp_done in (
            (s1, ["CQ TEST"], 0x1),
            (s2, ["CQ TEST", "CQ CQ DE JA1YXP JA1YXP QRZ QRZ 599 599 73 TU K"], 0x3),
        ):
            for off in range(0, len(chunk_src), 768):
                ch = chunk_src[off:off + 768]
                lib.cw_host_feed(buf, ch.ctypes.data_as(ctypes.POINTER(ctypes.c_int16)), len(ch), ctypes.byref(snap))
            info = snap_summary(snap)
            assert info["segs"] == exp_segs, (pref, info)
            assert snap.main_done == exp_done, (pref, snap.main_done, info)
            assert snap.main_written[0] == len("CQ TEST"), (pref, snap.main_written[0])
            assert snap.main_time[0] == 0xFFFE, (pref, hex(snap.main_time[0]))
            if exp_done == 0x3:
                assert snap.main_written[1] == len(exp_segs[1]), (pref, snap.main_written[1])
                assert snap.main_time[1] == 0xFFFE, (pref, hex(snap.main_time[1]))
            assert snap.other_count == 0

    # Continuous segment longer than 52 columns keeps tail 52 chars and exact written count.
    long_msg = "CQ CQ DE W2NT W2NT W2NT QRZ QRZ 599 599 73 TU K1ABC K1ABC K"
    assert len(long_msg) > 52
    s_long = np.asarray(cw_audio([(long_msg, 25)], 600, pause_units=25), dtype=np.int16)
    _, snap_long = run_pcm(lib, s_long, preferred_hz=600)
    assert snap_long.main_count == 1 and snap_long.main_done == 0x1, (snap_long.main_count, snap_long.main_done)
    assert snap_long.main_len[0] == 52, snap_long.main_len[0]
    assert snap_long.main_written[0] == len(long_msg), (snap_long.main_written[0], len(long_msg))
    assert snap_long.main_text[0][:52].decode("ascii", "replace") == long_msg[-52:]
    print("PASS: clean hard-keyed CW-600 + blind USB-0 decoded exact 2 segments + >52-col tail retention")


def test_weak_awgn_qsb_and_narrow_if(lib):
    # 1) -9 dB AWGN (2500 Hz BW) @ 2500 Hz, 20 WPM, blind USB
    clean = make_cw_real("CQ TEST DE VE3NEA VE3NEA K", 20.0, 2500.0, amp=4000.0, lead_s=1.0, tail_s=2.0)
    noisy = add_awgn(clean, 4000.0, snr_db_2500=-9.0, seed=7)
    _, snap = run_pcm(lib, noisy, preferred_hz=0)
    info = snap_summary(snap)
    assert info["segs"] and "VE3NEA" in info["segs"][-1] and "CQ" in info["segs"][-1], info
    assert 2475 <= info["primary_hz"] <= 2525, info

    # 2) QSB mid-dash 28 ms dropout from test_cw.dash_fade_audio() matches CW Skimmer 2.1 ref ('KKKKKE U'),
    # while a realistic 12 ms flutter bridges into 'KKKKKK'.
    fade = np.asarray(dash_fade_audio(), dtype=np.int16)
    _, snap_fade = run_pcm(lib, fade, preferred_hz=600)
    info_fade = snap_summary(snap_fade)
    assert info_fade["segs"] == ["KKKKKE U"], info_fade
    fade12 = np.asarray(dash_fade_audio(), dtype=np.int16)
    # restore center 16 ms to test 12 ms notch bridging
    k_pcm = np.asarray(raw_audio(["-.-"] * 6, 600), dtype=np.int16)
    dot = RATE * 60 // 1000
    dc = (2 + 5 * 12) * dot + 3 * dot // 2
    half6 = 6 * RATE // 1000
    fade12 = k_pcm.copy()
    fade12[dc - half6:dc + half6] = 0
    _, snap_fade12 = run_pcm(lib, fade12, preferred_hz=600)
    assert snap_summary(snap_fade12)["segs"] == ["KKKKKK"], snap_summary(snap_fade12)

    # 3) Narrowband 500 Hz IF filter around 600 Hz (simulates FTX-1 CW WIDTH=500)
    rng = np.random.default_rng(11)
    # Generate 500 Hz narrowband filtered noise + CW @ 600 Hz (stopband attenuated -60 dB!)
    sig = make_cw_real("CQ DE W1AW 599 K", 22.0, 600.0, amp=4000.0, lead_s=0.8, tail_s=2.0)
    noise = rng.normal(0.0, 2000.0, len(sig))
    # Windowed-sinc 129-tap bandpass [350 Hz .. 850 Hz]
    ntap = 129
    idx = np.arange(ntap) - ntap // 2
    safe_idx = np.where(idx == 0, 1, idx)
    def sinc_lp(fc_hz):
        w = 2.0 * fc_hz / RATE
        out = np.where(idx == 0, w, np.sin(2.0 * math.pi * (fc_hz / RATE) * idx) / (math.pi * safe_idx))
        return out * np.hanning(ntap)
    bp = sinc_lp(850.0) - sinc_lp(350.0)
    filtered = np.convolve(sig + noise, bp, mode="same")
    pcm_bp = np.clip(np.round(filtered), -32767, 32767).astype(np.int16)
    _, snap_bp = run_pcm(lib, pcm_bp, preferred_hz=600)
    info_bp = snap_summary(snap_bp)
    assert info_bp["segs"] and "W1AW" in info_bp["segs"][-1] and "599" in info_bp["segs"][-1], info_bp
    print(f"PASS: -9 dB@2500Hz -> {info['segs']}; 28ms fade -> {info_fade['segs']}; 500Hz IF -> {info_bp['segs']}")


def test_multichannel_8_cap_birdie_and_wfst(lib):
    # 1) Unspaced WFST callsign/word segmentation
    unsp = make_cw_real("CQ TEST DE VE3NEA VE3NEA", 24.0, 900.0, amp=4000.0, unspaced=True, tail_s=2.0)
    noisy_u = add_awgn(unsp, 4000.0, snr_db_2500=5.0, seed=19)
    _, snap_u = run_pcm(lib, noisy_u, preferred_hz=0)
    iu = snap_summary(snap_u)
    assert iu["segs"] and iu["segs"][-1] == "CQ TEST DE VE3NEA VE3NEA", iu

    # 2) 3 simultaneous CW stations + steady unkeyed Birdie @ 1800 Hz (must be suppressed!)
    s1 = make_cw_real("CQ TEST DE K1ABC K", 20.0, 700.0, amp=5000.0, lead_s=0.4, tail_s=2.8)
    s2 = make_cw_real("CQ DE JA1YXP 599", 18.0, 1400.0, amp=2500.0, lead_s=0.5, tail_s=2.8)
    s3 = make_cw_real("DE W6XYZ 73 K", 22.0, 2300.0, amp=2200.0, lead_s=0.35, tail_s=2.8)
    max_len = max(len(s1), len(s2), len(s3))
    t = np.arange(max_len, dtype=np.float64) / RATE
    birdie = 4000.0 * np.sin(2.0 * math.pi * 1800.0 * t)
    mix = np.zeros(max_len, dtype=np.float64) + birdie
    mix[:len(s1)] += s1
    mix[:len(s2)] += s2
    mix[:len(s3)] += s3
    pcm3 = add_awgn(mix, 2500.0, snr_db_2500=6.0, seed=31)
    buf3, snap3 = run_pcm(lib, pcm3, preferred_hz=0)
    i3 = snap_summary(snap3)
    assert 680 <= i3["primary_hz"] <= 720, i3
    assert i3["segs"] and "K1ABC" in i3["segs"][-1], i3
    other_freqs = [o[0] for o in i3["others"]]
    other_texts = " | ".join(o[2] for o in i3["others"])
    assert any(1375 <= f <= 1425 for f in other_freqs), i3
    assert any(2275 <= f <= 2325 for f in other_freqs), i3
    assert not any(1775 <= f <= 1825 for f in other_freqs), f"Birdie in others! {i3}"
    # Verify Birdie channel at 1800 Hz was actually killed and stayed masked
    for slot in range(8):
        u, st, fhz, mlen = ctypes.c_int(), ctypes.c_int(), ctypes.c_int(), ctypes.c_int()
        lib.cw_host_channel_info(buf3, slot, ctypes.byref(u), ctypes.byref(st), ctypes.byref(fhz), ctypes.byref(mlen))
        if u.value and st.value != 3:
            assert not (1775 <= fhz.value <= 1825), f"Living birdie slot {slot} @ {fhz.value}Hz state={st.value}"
    assert "JA1YXP" in other_texts and "W6XYZ" in other_texts, i3

    # 3) 10 simultaneous CW signals -> strictly enforce <= 8 cap
    freqs = [350, 650, 950, 1250, 1550, 1850, 2150, 2450, 2750, 3050]
    tracks = [make_cw_real(f"CQ DE N{i}AA K", 22.0, f, amp=3500.0 - 200 * i, lead_s=0.3, tail_s=1.8)
              for i, f in enumerate(freqs)]
    mlen = max(len(tr) for tr in tracks)
    mix10 = np.zeros(mlen, dtype=np.float64)
    for tr in tracks:
        mix10[:len(tr)] += tr
    pcm10 = add_awgn(mix10, 2000.0, snr_db_2500=8.0, seed=55)
    buf10, snap10 = run_pcm(lib, pcm10, preferred_hz=0)
    active10 = lib.cw_host_active_channels(buf10)
    assert 1 <= active10 <= 8 and snap10.active_count <= 8 and snap10.other_count <= 7, (active10, snap10.active_count)
    # Top channels at 350 Hz / 650 Hz must decode cleanly
    i10 = snap_summary(snap10)
    assert i10["segs"] and "N0AA" in i10["segs"][-1], i10
    print(f"PASS: WFST={iu['segs']}; 3-ch+birdie={i3['primary_hz']}Hz+{len(i3['others'])} others; 10-ch capped at {active10}/8")


def test_repo_wavs(lib):
    wav_dir = ROOT / "outputs" / "cw-test-audio"
    if not wav_dir.exists():
        print("SKIP: outputs/cw-test-audio not found")
        return
    checks = [
        ("cw-20wpm-600hz.wav", 600, ["CQ", "TEST", "599"]),
        ("cw-jitter-22percent.wav", 600, ["CQ", "TEST"]),
        ("cw-two-tones-800hz-minus10db-500hz-minus3db-12wpm.wav", 0, None),
    ]
    for name, pref, must_have in checks:
        p = wav_dir / name
        if not p.exists():
            continue
        with wave.open(str(p), "rb") as w:
            assert w.getframerate() == 16000 and w.getnchannels() == 1 and w.getsampwidth() == 2
            raw = array("h")
            raw.frombytes(w.readframes(w.getnframes()))
        pad = np.concatenate([np.asarray(raw, dtype=np.int16), np.zeros(2 * RATE, dtype=np.int16)])
        _, snap = run_pcm(lib, pad, preferred_hz=pref)
        info = snap_summary(snap)
        print(f"  WAV {name}: primary={info['primary_hz']}Hz ({info['primary_wpm']} WPM) segs={info['segs']} others={info['others']}")
        if must_have:
            joined = " ".join(info["segs"])
            for tok in must_have:
                assert tok in joined, (name, info)
        if "two-tones" in name:
            all_freqs = [info["primary_hz"]] + [o[0] for o in info["others"]]
            assert any(480 <= f <= 525 for f in all_freqs), info
            assert any(775 <= f <= 825 for f in all_freqs), info


def main():
    with tempfile.TemporaryDirectory(prefix="cw-sk-host-", ignore_cleanup_errors=True) as td:
        lib = compile_host_lib(Path(td))
        test_math_and_frontend(lib)
        test_single_clean_and_two_segments(lib)
        test_weak_awgn_qsb_and_narrow_if(lib)
        test_multichannel_8_cap_birdie_and_wfst(lib)
        test_repo_wavs(lib)
    print("ALL HOST CW SKIMMER 2.1 TESTS PASSED")


if __name__ == "__main__":
    main()
