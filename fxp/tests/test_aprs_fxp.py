#!/usr/bin/env python3
"""Build and exercise the HF APRS plugin, including the FXP v2 simulator."""

from __future__ import annotations

import argparse
import ctypes as C
import math
import random
import subprocess
import tempfile
import wave
from pathlib import Path

from test_fxp_platform import FXP_DIR, ZIG, build_sim_dlls, load_sim

PLUGIN = FXP_DIR / "plugins/aprs_hf"
SAMPLE_RATE = 16000
CALL = "BG5XYZ"
STATUS = b">TEST 73"


def frame(source, payload, via=(), corrupt=False):
    """Independent AX.25 wire vector, including reflected CRC-16/X-25."""
    def address(call, extend=False):
        name, _, ssid = call.partition("-")
        assert 1 <= len(name) <= 6
        return bytes(ord(c) << 1 for c in name.ljust(6)) + bytes([0x60 | (int(ssid or "0") << 1) | extend])

    calls = ("APRS", source, *via)
    body = b"".join(address(call, i == len(calls) - 1) for i, call in enumerate(calls))
    body = bytes([*body[:6], body[6] | 0x80, *body[7:]]) + b"\x03\xf0" + payload
    crc = 0xffff
    for byte in body:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x8408 if crc & 1 else 0)
    fcs = crc ^ (0xfffe if corrupt else 0xffff)
    return body + fcs.to_bytes(2, "little")


def pcm_for(packets, offset=0, inverted=False, noise=0, lead=16):
    def bits(byte):
        return [(byte >> n) & 1 for n in range(8)]

    def stuffed(data):
        ones = 0
        for byte in data:
            for bit in bits(byte):
                yield bit
                ones = ones + 1 if bit else 0
                if ones == 5:
                    yield 0
                    ones = 0

    flag = bits(0x7e)
    bitstream = flag * lead
    for packet in packets:
        bitstream.extend(stuffed(packet))
        bitstream.extend(flag * 3)

    phase = 0.17
    tone = int(inverted)
    rng = random.Random(563)
    samples = [0] * 837
    for i, bit in enumerate(bitstream):
        if bit == 0:
            tone ^= 1
        step = math.tau * (1600 + tone * 200 + offset) / SAMPLE_RATE
        n = ((i + 1) * SAMPLE_RATE + 299) // 300 - (i * SAMPLE_RATE + 299) // 300
        for _ in range(n):
            samples.append(round(9000 * math.sin(phase)) + rng.randint(-noise, noise))
            phase = (phase + step) % math.tau
    return samples + [0] * 737


def decode_tx(pcm):
    """Decode a clean, symbol-aligned TX recording with independent correlations."""
    tones = []
    for i in range(len(pcm) * 300 // SAMPLE_RATE):
        first = (i * SAMPLE_RATE + 299) // 300
        last = ((i + 1) * SAMPLE_RATE + 299) // 300
        powers = []
        for hz in (1600, 1800):
            vector = sum(pcm[n] * complex(math.cos(n * math.tau * hz / SAMPLE_RATE),
                                          math.sin(n * math.tau * hz / SAMPLE_RATE))
                         for n in range(first, last))
            powers.append(abs(vector))
        tones.append(powers[1] > powers[0])
    bits = "".join(str(int(a == b)) for a, b in zip(tones, tones[1:]))
    for body in bits.split("01111110"):
        if len(body) < 144 or "111111" in body:
            continue
        unstuffed = body.replace("111110", "11111")
        if len(unstuffed) % 8 == 0:
            yield bytes(int(unstuffed[i:i + 8][::-1], 2) for i in range(0, len(unstuffed), 8))


def write_wav(path, samples):
    with wave.open(str(path), "wb") as out:
        out.setparams((1, 2, SAMPLE_RATE, 0, "NONE", ""))
        out.writeframes(bytes((C.c_int16 * len(samples))(*samples)))


def save_screen(lib, path):
    from PIL import Image
    import struct
    raw = C.string_at(lib.sim_front_fb(), 800 * 480 * 2)
    img = Image.new("RGB", (800, 480))
    img.putdata([((p >> 11) * 255 // 31, ((p >> 5) & 63) * 255 // 63,
                  (p & 31) * 255 // 31) for (p,) in struct.iter_unpack("<H", raw)])
    img.save(path)


def build_plugin_dll(build):
    dll = build / "aprs.dll"
    subprocess.run([ZIG, "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
                    "-Wall", "-Wextra", "-Werror", "-ffp-contract=off", "-DFXP_APRS_SIM",
                    "-Wl,--export-all-symbols", *(PLUGIN / s for s in
                      ("aprs_app.c", "aprs_ui.c", "aprs_packet.c", "aprs_modem.c")),
                    FXP_DIR / "sdk_rt/fxp_sdk_rt.c", "-o", dll], check=True)
    return dll


def wait_for(sim, condition, steps=100):
    for _ in range(steps):
        sim.sim_advance_ms(10)
        if condition():
            return
    raise AssertionError("timed out waiting for simulated plugin")


def exercise(build, artifacts):
    dll = build_plugin_dll(build)
    harness, _ = build_sim_dlls(build)
    sim = load_sim(harness)
    sim.sim_tx_pcm.restype = C.POINTER(C.c_int16)
    sim.sim_set_paced_tx.argtypes = [C.c_uint32]
    sim.sim_set_radio_mode.argtypes = [C.c_uint8]
    plugin = C.CDLL(str(dll))
    plugin.aprs_sim_monitor.restype = C.c_char_p
    plugin.aprs_sim_status.restype = C.c_char_p
    plugin.aprs_sim_count.restype = C.c_uint32
    sd = build / "sd"
    sd.mkdir()
    sim.sim_init(str(sd).encode())
    sim.sim_set_paced_tx(180)
    assert sim.sim_start_plugin_dll(str(dll).encode()) == 0

    def tap(x, y):
        sim.sim_touch(x, y, 1)
        sim.sim_touch(x, y, 0)
        sim.sim_advance_ms(80)

    def put(pcm):
        for i in range(0, len(pcm), 521):
            seg = pcm[i:i + 521]
            wait_for(sim, lambda: sim.sim_rx_pending() < 5)
            sim.sim_push_pcm((C.c_int16 * len(seg))(*seg), len(seg))
        wait_for(sim, lambda: sim.sim_rx_pending() == 0)

    try:
        wait_for(sim, lambda: sim.sim_flip_count() > 0)
        tap(330, 454)  # SETUP
        tap(195, 104)  # 10.1476 USB preset
        wait_for(sim, lambda: sim.sim_vfo_a_hz() == 10147600)
        tap(60, 454)
        position = b"!2230.12N/11405.67E>PORTABLE"
        payload = b":BG5XYZ   :HELLO{7"
        put(pcm_for([frame("N7HFA-10", position, ("WIDE1-1",)),
                     frame("N7BAD", b">BAD FCS", corrupt=True),
                     frame("N7HFA-9", payload)], offset=75, noise=3500))
        wait_for(sim, lambda: plugin.aprs_sim_count() == 2)
        assert plugin.aprs_sim_monitor() == b"N7HFA-9>APRS:" + payload
        put(pcm_for([frame("N6LSB", b">INVERTED")], offset=-100, inverted=True, noise=2200))
        wait_for(sim, lambda: plugin.aprs_sim_count() == 3)
        assert plugin.aprs_sim_monitor() == b"N6LSB>APRS:>INVERTED"
        if artifacts:
            save_screen(sim, artifacts / "aprs-monitor.png")
            write_wav(artifacts / "aprs-rx-vector.wav", pcm_for([frame("N7HFA-10", position)]))

        tap(734, 454)  # COMPOSE
        tap(160, 163)  # status text -> keyboard
        for x, y in ((360, 225), (213, 225), (139, 275), (360, 225),
                     (595, 454), (508, 178), (213, 178)):
            tap(x, y)
        tap(728, 454)  # APPLY
        tap(732, 454)  # PREVIEW
        assert sim.sim_tx_begin_count() == 0
        if artifacts:
            save_screen(sim, artifacts / "aprs-tx-preview.png")

        sim.sim_set_radio_mode(3)  # CW-U
        tap(732, 454)
        assert sim.sim_tx_begin_count() == 0
        sim.sim_set_radio_mode(1)  # USB
        # Make the channel busy with an in-band tone across the confirmation.
        tone = [round(12000 * math.sin(math.tau * 1600 * n / SAMPLE_RATE)) for n in range(6400)]
        put(tone)
        tap(732, 454)
        assert sim.sim_tx_begin_count() == 0
        assert b"Busy" in plugin.aprs_sim_status()
        tap(60, 454)  # cancel pending TX
        sim.sim_advance_ms(350)
        assert sim.sim_tx_begin_count() == 0

        tap(732, 454)  # re-open preview
        tap(732, 454)
        put([0] * 4800)
        wait_for(sim, lambda: sim.sim_tx_state() == 2)
        assert sim.sim_tx_samples() == 0
        tap(60, 454)  # cancel before KEYED
        wait_for(sim, lambda: sim.sim_tx_abort_count() == 1)
        assert sim.sim_tx_samples() == 0

        tap(732, 454)
        tap(732, 454)
        put([0] * 4800)
        wait_for(sim, lambda: sim.sim_tx_end_count() == 1 and sim.sim_tx_state() == 0, steps=700)
        pcm = list(sim.sim_tx_pcm()[:sim.sim_tx_samples()])
        assert list(decode_tx(pcm)) == [frame(CALL, STATUS)]
        assert sim.sim_tx_begin_count() == 2 and sim.sim_tx_abort_count() == 1
        if artifacts:
            write_wav(artifacts / "aprs-tx.wav", pcm)
        wait_for(sim, lambda: plugin.aprs_sim_status() == b"Packet transmitted")
        put(pcm_for([frame("N7AFT", b">AFTER TX")]))
        wait_for(sim, lambda: plugin.aprs_sim_count() == 4)
        sim.sim_key(0x030a, 1)
        print("PASS: RX/FCS/inverted tones, UI, busy backoff, TX cancel/drain, and independent AX.25 decode")
    finally:
        assert sim.sim_stop_plugin() == 0
        C.windll.kernel32.FreeLibrary(C.c_void_p(plugin._handle))
        C.windll.kernel32.FreeLibrary(C.c_void_p(sim._handle))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path)
    args = parser.parse_args()
    if args.artifacts:
        args.artifacts.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="aprs_fxp_") as tmp:
        exercise(Path(tmp), args.artifacts)


if __name__ == "__main__":
    main()
