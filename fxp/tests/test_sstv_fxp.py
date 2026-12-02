#!/usr/bin/env python3
"""Build and exercise the FXP v2 SSTV plugin without radio hardware."""

from __future__ import annotations

import ctypes
import _ctypes
import math
import struct
import subprocess
import sys
import tempfile
import wave
import zlib
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
FXP_DIR = ROOT / "fxp"
SDK_RT = FXP_DIR / "sdk_rt"
SSTV_DIR = FXP_DIR / "plugins/sstv"
ZIG = ROOT / "work/tools/zig-x86_64-windows-0.14.1/zig.exe"
DECODER = ROOT / "work/tools/sstv-interop/bin/sstv-decode.exe"

sys.path[:0] = [str(FXP_DIR), str(FXP_DIR / "tools")]
from build_fxp_release import build_sstv_v2, build_static_sdk_libs  # noqa: E402
import fxp_pack  # noqa: E402

FXP_TOUCH_UP = 0
FXP_TOUCH_DOWN = 1
FXP_KEY_PRESS = 1
FXP_KEY_RELEASE = 0
FXP_KEY_BACK = 0x030A
FXP_DIAL_SUB = 2
FXP_MODE_USB = 1
FXP_MODE_CW_U = 3

CODEC_TEST_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sstv_app.h"

const struct fxp_v2_ctx *K = NULL;

typedef struct {
    uint8_t *buf;
    uint16_t w;
    uint16_t h;
    uint16_t rows;
    int done;
    int late;
} rx_cap_t;

static void on_line(uint16_t line_idx, const uint8_t *rgb, uint32_t flags, void *user) {
    rx_cap_t *c = (rx_cap_t *)user;
    if (flags & SSTV_FLAG_LATE_LOCK) c->late = 1;
    if (rgb && line_idx < c->h) {
        memcpy(c->buf + (size_t)line_idx * c->w * 3u, rgb, (size_t)c->w * 3u);
        c->rows++;
    }
    if (flags & SSTV_FLAG_FRAME_DONE) c->done++;
}

typedef struct { const uint8_t *rgb; uint16_t w; uint16_t h; } tx_src_t;

static int fetch_row(uint16_t row, uint8_t *rgb_out, void *user) {
    const tx_src_t *src = (const tx_src_t *)user;
    if (row >= src->h) return -1;
    memcpy(rgb_out, src->rgb + (size_t)row * src->w * 3u, (size_t)src->w * 3u);
    return 0;
}

static void make_bars(uint8_t *rgb, uint16_t w, uint16_t h) {
    static const uint8_t cols[8][3] = {
        {255,255,255},{255,255,0},{0,255,255},{0,255,0},
        {255,0,255},{255,0,0},{0,0,255},{0,0,0}
    };
    for (uint16_t y = 0; y < h; ++y) {
        for (uint16_t x = 0; x < w; ++x) {
            unsigned b = ((unsigned)x * 8u) / w;
            if (b > 7u) b = 7u;
            uint8_t *p = rgb + ((size_t)y * w + x) * 3u;
            p[0] = cols[b][0]; p[1] = cols[b][1]; p[2] = cols[b][2];
        }
    }
}

static int check_bars(const rx_cap_t *c) {
    int y = (int)c->h / 2;
    int bw = (int)c->w / 8;
    for (int b = 0; b < 8; ++b) {
        int x = b * bw + bw / 2;
        const uint8_t *p = c->buf + ((size_t)y * c->w + (size_t)x) * 3u;
        uint8_t er = (b == 0 || b == 1 || b == 4 || b == 5);
        uint8_t eg = (b == 0 || b == 1 || b == 2 || b == 3);
        uint8_t eb = (b == 0 || b == 2 || b == 4 || b == 6);
        if (er ? (p[0] < 140) : (p[0] > 100)) return -(b * 10 + 1);
        if (eg ? (p[1] < 140) : (p[1] > 100)) return -(b * 10 + 2);
        if (eb ? (p[2] < 140) : (p[2] > 100)) return -(b * 10 + 3);
    }
    return 0;
}

int main(void) {
    const uint8_t modes[8] = {
        SSTV_MODE_ROBOT36, SSTV_MODE_MARTIN_M1, SSTV_MODE_MARTIN_M2,
        SSTV_MODE_SCOTTIE_S1, SSTV_MODE_SCOTTIE_S2, SSTV_MODE_PD120,
        SSTV_MODE_PD180, SSTV_MODE_PD290
    };
    int16_t *pcm = (int16_t *)malloc(5200000u * sizeof(int16_t));
    sstv_vfp_tx_t *tx = (sstv_vfp_tx_t *)calloc(1, sizeof(*tx));
    sstv_vfp_rx_t *rx = (sstv_vfp_rx_t *)calloc(1, sizeof(*rx));
    uint8_t *src_rgb = (uint8_t *)malloc((size_t)SSTV_IMG_W_MAX * SSTV_IMG_H_MAX * 3u);
    uint8_t *rx_rgb  = (uint8_t *)malloc((size_t)SSTV_IMG_W_MAX * SSTV_IMG_H_MAX * 3u);

    for (int m = 0; m < 8; ++m) {
        uint8_t mid = modes[m];
        uint16_t w = sstv_mode_width_from_id(mid);
        uint16_t h = sstv_mode_height_from_id(mid);
        make_bars(src_rgb, w, h);
        tx_src_t ts = { src_rgb, w, h };
        sstv_dsp_tx_init(tx, mid, fetch_row, &ts);
        size_t total = 0;
        for (;;) {
            size_t n = sstv_dsp_tx_pull(tx, pcm + total, 1600);
            if (!n) break;
            total += n;
        }
        memset(pcm + total, 0, 1600 * sizeof(int16_t));
        total += 1600;

        rx_cap_t cap = { rx_rgb, w, h, 0, 0, 0 };
        memset(rx_rgb, 0, (size_t)w * h * 3u);
        sstv_dsp_rx_init(rx, on_line, &cap);
        sstv_dsp_rx_set_mode_filter(rx, SSTV_MODE_AUTO);
        sstv_dsp_rx_set_late_lock(rx, 1);
        for (size_t off = 0; off < total; off += 513) {
            size_t ch = (total - off < 513) ? (total - off) : 513;
            sstv_dsp_rx_feed(rx, pcm + off, ch, (uint64_t)off);
        }
        sstv_dsp_rx_flush(rx);
        int rc = check_bars(&cap);
        if (!cap.done || cap.rows != h || rc != 0) {
            fprintf(stderr, "Mode %s (%ux%u) failed VIS roundtrip: done=%d rows=%u/%u rc=%d\n",
                    sstv_mode_short_name(mid), w, h, cap.done, cap.rows, h, rc);
            for (int b = 0; b < 8; ++b) {
                int x = b * ((int)w / 8) + ((int)w / 16);
                const uint8_t *p = rx_rgb + ((size_t)(h / 2) * w + (size_t)x) * 3u;
                fprintf(stderr, "  bar%d x=%d RGB=(%u,%u,%u)\n", b, x, p[0], p[1], p[2]);
            }
            return 1;
        }
        printf("PASS codec mode %-5s (%ux%u, %zu samples)\n", sstv_mode_short_name(mid), w, h, total);
    }

    free(rx_rgb); free(src_rgb); free(rx); free(tx); free(pcm);
    return 0;
}
"""


def run(cmd):
    subprocess.run([str(c) for c in cmd], check=True)


def unload_dll(lib) -> None:
    try:
        _ctypes.FreeLibrary(lib._handle)
    except Exception:
        pass


def tap(lib, x: int, y: int) -> None:
    lib.sim_touch(x, y, FXP_TOUCH_DOWN)
    lib.sim_advance_ms(30)
    lib.sim_touch(x, y, FXP_TOUCH_UP)
    lib.sim_advance_ms(30)


def press_key(lib, code: int) -> None:
    lib.sim_key(code, FXP_KEY_PRESS)
    lib.sim_advance_ms(20)
    lib.sim_key(code, FXP_KEY_RELEASE)
    lib.sim_advance_ms(20)


def gen_robot36_colorbar_pcm() -> list[int]:
    sr = 16000.0
    bars = [
        (255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
        (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0),
    ]
    segs = [(1900.0, 4800), (1200.0, 160), (1900.0, 4800), (1200.0, 480)]
    vis, ones = 8, 0
    for b in range(7):
        bit = (vis >> b) & 1
        ones += bit
        segs.append((1100.0 if bit else 1300.0, 480))
    segs.append((1100.0 if (ones & 1) else 1300.0, 480))
    segs.append((1200.0, 480))

    def to_ycbcr(rgb):
        r, g, b = rgb
        return (
            max(0, min(255, round(0.299 * r + 0.587 * g + 0.114 * b))),
            max(0, min(255, round(128 - 0.168736 * r - 0.331264 * g + 0.5 * b))),
            max(0, min(255, round(128 + 0.5 * r - 0.418688 * g - 0.081312 * b))),
        )

    out: list[int] = []
    phase = 0.0
    twopi_sr = 2.0 * math.pi / sr

    def emit(hz: float, n: int):
        nonlocal phase
        inc = hz * twopi_sr
        for _ in range(n):
            out.append(int(round(math.sin(phase) * 20000.0)))
            phase = (phase + inc) % (2.0 * math.pi)

    for hz, n in segs:
        emit(hz, n)
    for row in range(240):
        emit(1200.0, 144)
        emit(1500.0, 48)
        for s in range(1408):
            y_v, _, _ = to_ycbcr(bars[min(7, ((s * 320) // 1408) // 40)])
            emit(1500.0 + (y_v * 800.0 / 255.0), 1)
        is_odd = row & 1
        emit(2300.0 if is_odd else 1500.0, 72)
        emit(1900.0, 24)
        for s in range(704):
            _, cb_v, cr_v = to_ycbcr(bars[min(7, ((s * 320) // 704) // 40)])
            emit(1500.0 + ((cb_v if is_odd else cr_v) * 800.0 / 255.0), 1)
    emit(0.0, 1600)
    return out


def make_test_bmp(path: Path, w: int, h: int) -> None:
    img = Image.new("RGB", (w, h))
    img.putdata([
        ((x * 255) // max(1, w - 1), (y * 255) // max(1, h - 1), 200 if ((x // 40 + y // 40) & 1) else 40)
        for y in range(h) for x in range(w)
    ])
    path.parent.mkdir(parents=True, exist_ok=True)
    img.save(path, format="BMP")


def build_arm_sstv(build_dir: Path) -> None:
    plugin = build_dir / "SSTV.FXP"
    build_sstv_v2(plugin, build_dir, build_static_sdk_libs(build_dir / "sdk"))
    info = fxp_pack.inspect_fxp(plugin)
    assert info["crc_ok"] and info["format_version"] == 3 and info["target_abi"] == "0x0201"
    assert info["code_size"] + info["bss_size"] <= 64 * 1024


def run_vfp_codec_suite(build_dir: Path) -> None:
    print("Checking all eight SSTV codecs...")
    drv_c = build_dir / "sstv_codec_test.c"
    drv_exe = build_dir / "sstv_codec_test.exe"
    drv_c.write_text(CODEC_TEST_C, encoding="utf-8")
    run([
        ZIG, "cc", "-target", "x86_64-windows-gnu", "-O2", "-Wall", "-Wextra", "-Werror",
        "-I", SSTV_DIR, "-I", FXP_DIR / "include", "-I", SDK_RT,
        drv_c, SSTV_DIR / "sstv_dsp.c", SDK_RT / "fxp_sdk_rt.c", "-lm", "-o", drv_exe,
    ])
    run([drv_exe])


def wait_for(lib, condition, steps=80, step_ms=15):
    for _ in range(steps):
        if condition():
            return
        lib.sim_advance_ms(step_ms)
    assert condition(), "Timed out waiting for plugin"


def read_saved_image(path: Path):
    with Image.open(path) as bmp:
        assert bmp.size == (320, 240)
        for i, expected in enumerate(((255, 255, 255), (255, 255, 0), (0, 255, 255),
                                      (0, 255, 0), (255, 0, 255), (255, 0, 0),
                                      (0, 0, 255), (0, 0, 0))):
            actual = bmp.getpixel((20 + 40 * i, 120))
            assert all(abs(a - b) < 85 for a, b in zip(actual, expected)), (i, actual)


def verify_tx_image(build_dir: Path, audio, samples: int, width: int, height: int) -> None:
    wav = build_dir / f"tx_{width}.wav"
    png = wav.with_suffix(".png")
    with wave.open(str(wav), "wb") as out:
        out.setparams((1, 2, 16000, 0, "NONE", "not compressed"))
        out.writeframes(ctypes.string_at(audio, samples * 2))
    result = subprocess.run([str(DECODER), str(wav), str(png)], text=True, capture_output=True, check=True)
    assert "complete: true" in result.stdout, result.stdout
    with Image.open(png) as image:
        assert image.size == (width, height)
        upper_left = image.getpixel((width // 8, height // 8))
        lower_right = image.getpixel((width * 7 // 8, height * 7 // 8))
        assert lower_right[0] - upper_left[0] > 120
        assert lower_right[1] - upper_left[1] > 120


def run_sim_e2e(build_dir: Path) -> None:
    sim_dll = build_dir / "fxp_sim.dll"
    sstv_dll = build_dir / "sstv.dll"
    host = [ZIG, "cc", "-target", "x86_64-windows-gnu", "-shared", "-O2",
            "-Wall", "-Wextra", "-Werror", "-I", FXP_DIR / "include"]
    run([*host, FXP_DIR / "tests/sim_harness.c", FXP_DIR / "sdk_lib/fxp_tlsf.c",
         FXP_DIR / "host/fxp_font.c", FXP_DIR / "host/fxp_gfx.c", FXP_DIR / "dsp/fxp_dsp.c", "-o", sim_dll])
    run([*host, "-ffp-contract=off", "-Wl,--export-all-symbols",
         *(SSTV_DIR / name for name in ("sstv_app.c", "sstv_bmp.c", "sstv_canvas.c", "sstv_dsp.c")),
         SDK_RT / "fxp_sdk_rt.c", "-o", sstv_dll])

    sd = build_dir / "sd"
    data = sd / "PLUGINS/DATA/sstv"
    gallery = data / "SSTV"
    make_test_bmp(gallery / "PHOTO.BMP", 641, 480)
    # Valid header with a short pixel body.
    (gallery / "SHORT.BMP").write_bytes((gallery / "PHOTO.BMP").read_bytes()[:100])
    legacy = struct.pack("<I7B x hh 2B32s xx", 0x53535432, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0, b"LEGACY CALL")
    (data / "config.bin").write_bytes(struct.pack("<IHHI", 0x46434647, 2, len(legacy), zlib.crc32(legacy)) + legacy)

    lib = ctypes.CDLL(str(sim_dll))
    lib.sim_init.argtypes = [ctypes.c_char_p]
    lib.sim_start_plugin_dll.argtypes = [ctypes.c_char_p]
    lib.sim_push_pcm.argtypes = [ctypes.POINTER(ctypes.c_int16), ctypes.c_int]
    lib.sim_tx_samples.restype = ctypes.c_size_t
    lib.sim_tx_pcm.restype = ctypes.POINTER(ctypes.c_int16)
    lib.sim_front_fb.restype = ctypes.POINTER(ctypes.c_uint16)
    lib.sim_set_radio_mode.argtypes = [ctypes.c_uint8]
    lib.sim_set_paced_tx.argtypes = [ctypes.c_uint32]

    lib.sim_init(str(sd).encode())
    lib.sim_set_radio_mode(FXP_MODE_USB)
    lib.sim_set_paced_tx(180)
    assert lib.sim_start_plugin_dll(str(sstv_dll).encode()) == 0
    try:
        wait_for(lib, lambda: lib.sim_flip_count() > 0)
        tap(lib, 600, 454)  # Setup
        tap(lib, 580, 67)   # Autosave
        press_key(lib, FXP_KEY_BACK)
        pcm = gen_robot36_colorbar_pcm()
        for off in range(0, len(pcm), 2000):
            seg = pcm[off : off + 2000]
            wait_for(lib, lambda: lib.sim_rx_pending() < 6)
            lib.sim_push_pcm((ctypes.c_int16 * len(seg))(*seg), len(seg))
        bmp = gallery / "RX_0001.BMP"
        wait_for(lib, bmp.exists, steps=160)
        read_saved_image(bmp)
        wait_for(lib, lambda: lib.sim_rx_pending() == 0)
        tap(lib, 465, 456)  # Manual save
        wait_for(lib, (gallery / "RX_0002.BMP").exists)
        assert not (gallery / "SSTV.TMP").exists()
        print("PASS: independent Robot 36 PCM, full bitmap, autosave and manual save")

        tap(lib, 330, 454)  # Files
        # The simulator enumerates the directory in filename order.
        tap(lib, 610, 64 + 3 * 42 + 10)  # SHORT.BMP
        tap(lib, 730, 454)
        tap(lib, 730, 454)
        assert lib.sim_tx_begin_count() == 0
        tap(lib, 610, 74)  # PHOTO.BMP
        wait_for(lib, lambda: lib.sim_front_fb()[180 * 800 + 200] != 0)
        lib.sim_set_radio_mode(FXP_MODE_CW_U)
        tap(lib, 730, 454)  # Preview
        tap(lib, 730, 454)  # Confirm, denied in CW
        assert lib.sim_tx_begin_count() == 0
        lib.sim_set_radio_mode(FXP_MODE_USB)
        tap(lib, 730, 454)
        assert lib.sim_tx_begin_count() == 0, "A preview alone keyed TX"
        tap(lib, 730, 454)
        wait_for(lib, lambda: lib.sim_tx_state() == 2)
        assert lib.sim_tx_samples() == 0, "PCM sent before KEYED"
        press_key(lib, FXP_KEY_BACK)
        wait_for(lib, lambda: lib.sim_tx_abort_count() == 1)
        assert lib.sim_tx_samples() == 0 and lib.sim_tx_end_count() == 0

        tap(lib, 730, 454)
        tap(lib, 730, 454)
        wait_for(lib, lambda: lib.sim_tx_samples() >= 4800)
        lib.sim_advance_ms(600)  # Run the ring empty before the encoder can refill it.
        wait_for(lib, lambda: lib.sim_tx_abort_count() == 2)
        assert lib.sim_tx_state() == 0 and lib.sim_tx_end_count() == 0
        print("PASS: invalid BMP, CW guard, explicit confirmation, pre-key and underrun cancellation")

        def send_frame(expected, starts, ends):
            tap(lib, 730, 454)
            tap(lib, 730, 454)
            wait_for(lib, lambda: lib.sim_tx_samples() >= 5800)
            for _ in range(expected // 4800 + 12):
                if lib.sim_tx_state() == 0:
                    break
                lib.sim_advance_ms(300)
            assert lib.sim_tx_begin_count() == starts
            assert lib.sim_tx_end_count() == ends and lib.sim_tx_abort_count() == 2
            assert lib.sim_tx_state() == 0 and lib.sim_tx_samples() == expected, lib.sim_tx_samples()
            audio = lib.sim_tx_pcm()
            assert not any(audio[:1600]) and not any(audio[expected - 1600 : expected])
            leader = audio[1600:3200]
            assert sum(a < 0 <= b for a, b in zip(leader, leader[1:])) in (189, 190)
            return audio

        robot36 = 590560 + 3200
        verify_tx_image(build_dir, send_frame(robot36, 3, 1), robot36, 320, 240)
        for _ in range(7):
            tap(lib, 700, 260)  # Robot 36 -> PD290; re-load the selected image at full resolution.
        # 308 row pairs, each with sync, porch and four color scans.
        full_pd290 = 14560 + ((1310720 + 136315 + 4 * 14994637) * 308) // 4096 + 3200
        verify_tx_image(build_dir, send_frame(full_pd290, 4, 2), full_pd290, 800, 616)
        print("PASS: paced complete Robot 36 and PD290 TX, short writes and final drain")

        press_key(lib, FXP_KEY_BACK)
        wait_for(lib, lambda: (data / "config.bin").read_bytes()[17:20] == b"\x07\x01\x01")
        config = (data / "config.bin").read_bytes()
        magic, schema, size, crc = struct.unpack_from("<IHHI", config)
        assert (magic, schema, size, crc) == (0x46434647, 2, len(config) - 12, zlib.crc32(config[12:]))
        assert config[17] == 7 and config[19] == 1
        assert b"LEGACY CALL" in config
    finally:
        assert lib.sim_stop_plugin() == 0
        unload_dll(lib)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="sstv_v20_", ignore_cleanup_errors=True) as tmp:
        build_dir = Path(tmp)
        build_arm_sstv(build_dir)
        run_vfp_codec_suite(build_dir)
        run_sim_e2e(build_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
