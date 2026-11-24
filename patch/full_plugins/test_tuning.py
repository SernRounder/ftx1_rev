"""Check CW and SSTV decoding at receiver PCM levels with synthetic signals."""

import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

import numpy as np

from cw_fixture import audio, quiet_noise


BENCH = Path(__file__).resolve().parent
SSTV_HARNESS = r"""
#include "sstv_robot36.h"
#include <stdio.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static uint16_t stats[6];
static uint8_t image[SSTV_M2_HEIGHT][SSTV_R36_WIDTH * 3];

static void row(uint16_t y, const uint8_t *rgb, uint32_t flags, void *user)
{
    (void)user;
    if (rgb && y < SSTV_M2_HEIGHT) {
        for (size_t i = 0; i < sizeof(image[y]); ++i)
            image[y][i] = rgb[i];
        ++stats[0];
    }
    stats[1] += !!(flags & SSTV_R36_FLAG_FRAME_DONE);
    stats[2] += !!(flags & SSTV_R36_FLAG_BAD_VIS);
    stats[3] += !!(flags & SSTV_R36_FLAG_LATE_LOCK);
    stats[4] += !!(flags & SSTV_R36_FLAG_FRAME_PARTIAL);
}

int main(void)
{
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1 || _setmode(_fileno(stdout), _O_BINARY) == -1)
        return 1;
#endif
    sstv_r36_rx_t decoder;
    int16_t samples[768];
    uint64_t seq = 0;
    size_t count;
    sstv_r36_rx_init(&decoder, row, NULL);
    while ((count = fread(samples, sizeof(*samples), sizeof(samples) / sizeof(*samples), stdin)) != 0) {
        sstv_r36_rx_feed(&decoder, samples, count, seq);
        seq += count;
    }
    stats[5] = decoder.vis_code;
    return ferror(stdin) || fwrite(stats, sizeof(stats), 1, stdout) != 1 ||
           fwrite(image, sizeof(image), 1, stdout) != 1;
}
"""


def at_peak(pcm, peak):
    signal = pcm.astype(np.float64)
    return np.rint(signal * (peak / np.abs(signal).max())).astype("<i2")


def check_cw(build):
    exe = build / ("cw.exe" if os.name == "nt" else "cw")
    subprocess.run(["gcc", "-O2", "-I", BENCH / "src", BENCH / "decode_pcm.c",
                    BENCH / "src/cw_decode.c", "-o", exe], check=True)
    for hz in (425, 600, 775, 950):
        pcm = audio([("CQ TEST 599", 20)], hz, noise=240)
        speech = subprocess.check_output([exe], input=pcm.tobytes()).decode().splitlines()
        assert speech == ["CQ TEST 599"], (hz, speech)
    print("PASS: CW searched and decoded the same message at 425, 600, 775 and 950 Hz")
    signal = np.asarray(audio([("CQ TEST 599", 18)], 707, noise=150))
    for peak in (1, 3, 4, 32741):
        pcm = at_peak(signal, peak)
        speech = subprocess.check_output([exe], input=pcm.tobytes()).decode().splitlines()
        assert speech == ["CQ TEST 599"], (peak, speech)
    assert subprocess.check_output([exe], input=quiet_noise().tobytes()) == b""
    print("PASS: 707 Hz CW at peaks 1, 3, 4 and 32741, low-level noise stayed silent")


def color_bars(height):
    colors = [[255, 255, 255], [255, 255, 0], [0, 255, 255], [0, 255, 0],
              [255, 0, 255], [255, 0, 0], [0, 0, 255], [0, 0, 0]]
    row = np.repeat(np.array(colors, dtype=np.uint8), 40, axis=0)
    image = np.repeat(row[None], height, axis=0)
    ramp_start, ramp_end = height * 75 // 100, height * 88 // 100
    image[ramp_start:ramp_end] = np.linspace(0, 255, 320, dtype=np.uint8)[None, :, None]
    image[ramp_end:] = row[::-1]
    return image


def vis_tones(code, flip_parity=False):
    bits = [(code >> index) & 1 for index in range(7)]
    parity = (sum(bits) & 1) ^ flip_parity
    return np.repeat([1900, 1200, 1900, 1200, *(1300 - 200 * bit for bit in (*bits, parity)), 1200],
                     [4800, 160, 4800] + [480] * 10)


def robot36_pcm(image, offset, vis=8, flip_parity=False):
    rgb = image.astype(float)
    y = rgb @ [0.299, 0.587, 0.114]
    cb = np.clip(128 + rgb @ [-0.168736, -0.331264, 0.500], 0, 255)
    cr = np.clip(128 + rgb @ [0.500, -0.418688, -0.081312], 0, 255)
    line = np.empty((len(image), 2400), dtype=float)
    line[:, :144] = 1200
    line[:, 144:192] = 1500
    line[:, 192:1600] = 1500 + y[:, np.arange(1408) * 320 // 1408] * (800 / 255)
    line[::2, 1600:1672] = 1500
    line[1::2, 1600:1672] = 2300
    line[:, 1672:1696] = 1900
    chroma = np.empty_like(y)
    chroma[::2] = (cr[::2] + cr[1::2]) * 0.5
    chroma[1::2] = (cb[::2] + cb[1::2]) * 0.5
    line[:, 1696:] = 1500 + chroma[:, np.arange(704) * 320 // 704] * (800 / 255)
    frequencies = np.concatenate((vis_tones(vis, flip_parity), line.ravel()))
    phase = np.cumsum(frequencies + offset) * (2 * np.pi / 16000)
    return np.rint(20000 * np.sin(phase)).astype("<i2")


def martin_m2_pcm(image, offset, harmonic):
    # The line clock and all component boundaries are specified in milliseconds.
    line_ms = 4.862 + 3 * 73.216 + 4 * 0.572
    samples = np.arange(round(line_ms * 16 * len(image))) / 16
    row = np.minimum((samples / line_ms).astype(int), len(image) - 1)
    position = samples - row * line_ms
    scan = np.full(len(samples), 1500.0)
    scan[position < 4.862] = 1200
    for i, channel in enumerate((1, 2, 0)):
        start = 4.862 + 0.572 + i * (73.216 + 0.572)
        use = (position >= start) & (position < start + 73.216)
        x = ((position[use] - start) * (image.shape[1] / 73.216)).astype(int)
        scan[use] = 1500 + image[row[use], x, channel] * (800 / 255)
    tones = np.concatenate((vis_tones(40), scan))
    phase = np.cumsum(tones) * (2 * np.pi / 16000)
    shift = np.arange(len(tones)) * (2 * np.pi * offset / 16000)
    return np.sin(phase + shift) + harmonic * np.sin(2 * phase + shift)


def check_sstv(build):
    harness = build / "decode_sstv.c"
    harness.write_text(SSTV_HARNESS, encoding="ascii")
    exe = build / ("sstv.exe" if os.name == "nt" else "sstv")
    subprocess.run(["gcc", "-O2", "-I", BENCH / "src", harness,
                    BENCH / "src/sstv_robot36.c", "-o", exe], check=True)
    image = color_bars(240)
    # Inspect bar interiors to avoid measuring the codec's edge interpolation.
    columns = (20, 60, 100, 140, 180, 220, 260, 300)
    canvas_shape = (256, 320, 3)
    for offset in (-800, -550, 0, 525, 700):
        pcm = robot36_pcm(image, offset)
        low_level = at_peak(pcm, 4)
        for samples in (pcm, low_level):
            peak = np.abs(samples.astype(int)).max()
            output = subprocess.check_output([exe], input=samples.tobytes())
            stats = struct.unpack_from("=6H", output)
            assert stats == (240, 1, 0, 0, 0, 8), (offset, peak, stats)
            received = np.frombuffer(output, dtype=np.uint8, offset=12).reshape(canvas_shape)[:240]
            error = np.abs(received[:, columns, :].astype(int) - image[:, columns, :]).mean()
            assert error < 15, (offset, peak, error)
            print(f"PASS: Robot 36 {offset:+} Hz, peak {peak}, all 240 rows and mean bar error {error:.1f}")
        # Start five seconds into a weak frame, with the VIS and early lines missing.
        late = np.concatenate((low_level[80000:], np.zeros(16000, dtype=np.int16)))
        output = subprocess.check_output([exe], input=late.tobytes())
        rows, *flags = struct.unpack_from("=6H", output)
        assert 205 <= rows <= 215 and flags == [0, 0, 1, 1, 254], (offset, rows, flags)
        received = np.frombuffer(output, dtype=np.uint8, offset=12).reshape(canvas_shape)
        error = np.abs(received[:200, columns, :].astype(int) - image[30:230, columns, :]).mean()
        assert error < 19, (offset, error)
        print(f"PASS: Robot 36 {offset:+} Hz acquired {rows} rows after missing the VIS")
    pcm = robot36_pcm(image, 525, flip_parity=True)[:16000]
    stats = struct.unpack_from("=6H", subprocess.check_output([exe], input=pcm.tobytes()))
    assert stats == (0, 0, 1, 0, 0, 255), stats
    print("PASS: shifted leader with invalid VIS parity did not start decoding")
    pcm = robot36_pcm(image, 525, vis=95)[:16000]
    stats = struct.unpack_from("=6H", subprocess.check_output([exe], input=pcm.tobytes()))
    assert stats == (0, 0, 1, 0, 0, 95), stats
    print("PASS: valid unsupported VIS 95 was reported without starting a frame")
    noise = np.random.default_rng(197).integers(-4, 5, size=80000, dtype=np.int16)
    repeated = np.tile(np.repeat([1200, 1500], [144, 2256]), 30)
    fake_sync = np.rint(4000 * np.sin(np.cumsum(repeated * (2 * np.pi / 16000)))).astype(np.int16)
    for invalid in (np.zeros_like(noise), noise, fake_sync):
        stats = struct.unpack_from("=6H", subprocess.check_output([exe], input=invalid.tobytes()))
        assert stats == (0, 0, 0, 0, 0, 254), stats
    print("PASS: silence, low-level noise, and sync pulses without alternating separators stayed blank")

    image = color_bars(256)
    for offset, harmonic, peak, max_error in (
        (0, 0, 16000, 5), (-180, 0.7, 32741, 28), (525, 0, 16000, 5), (0, 0, 4, 15)
    ):
        pcm = at_peak(martin_m2_pcm(image, offset, harmonic), peak)
        output = subprocess.check_output([exe], input=pcm.tobytes())
        stats = struct.unpack_from("=6H", output)
        assert stats == (256, 1, 0, 0, 0, 40), (offset, harmonic, peak, stats)
        decoded = np.frombuffer(output, dtype=np.uint8, offset=12).reshape(canvas_shape)
        error = np.abs(decoded[20:230, columns, :].astype(int) - image[20:230, columns, :]).mean()
        assert error < max_error, (offset, harmonic, peak, error)
        print(f"PASS: Martin M2 {offset:+} Hz, harmonic {harmonic}, peak {peak}, all 256 rows, "
              f"mean bar error {error:.1f}")


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    scratch = BENCH.parent / "build"
    scratch.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="plugin-tuning-", dir=scratch) as build:
        check_cw(Path(build))
        check_sstv(Path(build))


if __name__ == "__main__":
    main()
