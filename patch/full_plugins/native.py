"""Generate and compile the FT8 fixed-point and VFP backend."""

import math
from pathlib import Path
import struct
import subprocess

SOURCE = Path(__file__).resolve().parent / "src"
CODEC = ("constants", "crc", "decode", "encode", "ldpc", "message", "text")


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def write_native_pulse(build):
    # The even GFSK pulse is sampled every 16 PCM samples and interpolated.
    def erf(x):
        # The Windows CRT returns exactly +-1.0 from |x| = 5.86 on, while
        # glibc keeps the correctly rounded 1 - 1 ulp. Saturate explicitly so
        # both platforms emit the same float32 table.
        return math.copysign(1.0, x) if abs(x) >= 5.86 else math.erf(x)

    samples = []
    for index in range(241):
        t = index / 160
        samples.append((erf(10.672892 * (t + 0.5)) -
                        erf(10.672892 * (t - 0.5))) / 2)
    # Elide constant bins without changing any float32 interpolation inputs.
    assert all(struct.pack("<f", value) == struct.pack("<f", 1.0) for value in samples[:23])
    assert not any(samples[168:])
    samples = samples[22:169]
    rows = [", ".join(f"{value:.9e}f" for value in samples[i:i + 8])
            for i in range(0, len(samples), 8)]
    (build / "ft8_native_pulse.h").write_text(",\n".join(rows) + "\n", encoding="ascii")


def write_native_decoder(lib, build):
    # Keep the pinned library intact and bound its existing Costas search for native AUTO RX.
    source = (lib / "ft8/decode.c").read_text(encoding="utf-8")
    changes = (
        ("ftx_find_candidates(const ftx_waterfall_t* wf, int num_candidates, ftx_candidate_t heap[], int min_score)",
         "ftx_find_candidates_in_band(const ftx_waterfall_t* wf, int num_candidates, ftx_candidate_t heap[], "
         "int min_score, int first_bin, int last_bin, int first_time, int last_time, "
         "int heap_size, int finish)"),
        ("    int heap_size = 0;", "    if (last_bin > wf->num_bins - num_tones)\n"
         "        last_bin = wf->num_bins - num_tones;"),
        ("candidate.time_offset = -10; candidate.time_offset < 20;",
         "candidate.time_offset = first_time; candidate.time_offset < last_time;"),
        ("candidate.freq_offset = 0; (candidate.freq_offset + num_tones - 1) < wf->num_bins;",
         "candidate.freq_offset = first_bin; candidate.freq_offset <= last_bin;"),
        ("                    candidate.score = sync_fun(wf, &candidate);",
         "                    if (!(candidate.freq_offset & 31) && ft8_radio_decode_expired())\n"
         "                        goto sort;\n"
         "                    if (finish && candidate.freq_offset && !(candidate.freq_offset & 255) &&\n"
         "                        ft8_radio_decode_pause(1))\n"
         "                        goto sort;\n"
         "                    candidate.score = sync_fun(wf, &candidate);"),
        ("    int len_unsorted = heap_size;", "sort:\n    if (!finish) return heap_size;\n    int len_unsorted = heap_size;"),
    )
    for old, new in changes:
        if source.count(old) != 1:
            raise ValueError(f"Unexpected ft8_lib decoder source around {old}")
        source = source.replace(old, new)
    stages = (
        ("        ft8_extract_likelihood(wf, cand, log174);",
         "        PROFILE_START(llr);\n        ft8_extract_likelihood(wf, cand, log174);\n"
         "        PROFILE_END(llr, PROF_LLR, 0);"),
        ("    ftx_normalize_logl(log174);",
         "    PROFILE_START(normalize);\n    ftx_normalize_logl(log174);\n"
         "    PROFILE_END(normalize, PROF_NORMALIZE, 0);"),
        ("    uint8_t a91[FTX_LDPC_K_BYTES];",
         "    PROFILE_START(crc);\n    uint8_t a91[FTX_LDPC_K_BYTES];"),
        ("    if (status->crc_extracted != status->crc_calculated)",
         "    PROFILE_END(crc, PROF_CRC, status->crc_extracted == status->crc_calculated);\n"
         "    if (status->crc_extracted != status->crc_calculated)"),
        ("    int len_unsorted = heap_size;",
         "    PROFILE_START(sort_time);\n    int len_unsorted = heap_size;"),
        ("    return heap_size;\n}",
         "    PROFILE_END(sort_time, PROF_SORT, heap_size);\n    return heap_size;\n}"),
    )
    for old, new in stages:
        if source.count(old) != 1:
            raise ValueError(f"Unexpected ft8_lib profiling entry around {old}")
        source = source.replace(old, new)
    path = build / "ft8_native_decode.c"
    path.write_text('#include "ft8_profile.h"\nint ft8_radio_decode_expired(void);\n'
                    "int ft8_radio_decode_pause(unsigned sleep);\n" + source, encoding="utf-8")
    return path


def write_native_ldpc(lib, build):
    source = (lib / "ft8/ldpc.c").read_text(encoding="utf-8")
    loop = "    for (int iter = 0; iter < max_iters; ++iter)\n    {\n"
    if source.count(loop) != 2:
        raise ValueError("Unexpected ft8_lib LDPC iteration loop")
    source = source.replace(loop, "    int iter = 0;\n    for (; iter < max_iters; ++iter)\n    {\n"
                            "        if (ft8_radio_decode_expired())\n"
                            "            break;\n", 1)
    source = source.replace("    int16_t channel[FTX_LDPC_N];",
                            "    PROFILE_START(ldpc);\n    int16_t channel[FTX_LDPC_N];", 1)
    source = source.replace("        if (!errors)\n            return;",
                            "        if (!errors)\n            break;", 1)
    source = source.replace("\n}\n#else\nvoid bp_decode", "\n"
                            "    PROFILE_END(ldpc, PROF_LDPC, (iter << 8) | *ok);\n"
                            "}\n#else\nvoid bp_decode", 1)
    path = build / "ft8_native_ldpc.c"
    path.write_text('#include "ft8_profile.h"\nint ft8_radio_decode_expired(void);\n' + source,
                    encoding="utf-8")
    return path


def write_native_message(lib, build):
    source = (lib / "ft8/message.c").read_text(encoding="utf-8")
    old = """        c11[i] = charn(n58 % 38, FT8_CHAR_TABLE_ALPHANUM_SPACE_SLASH);
        if (i == 0)
            break;
        n58 /= 38;"""
    # Long division in base 65536 keeps each limb within uint32_t and
    # avoids linking the generic 64-bit division runtime.
    new = """        const uint32_t high = (uint32_t)(n58 >> 32);
        const uint32_t middle = (high % 38 << 16) | ((uint32_t)n58 >> 16);
        const uint32_t low = (middle % 38 << 16) | (uint16_t)n58;
        c11[i] = charn(low % 38, FT8_CHAR_TABLE_ALPHANUM_SPACE_SLASH);
        if (i == 0)
            break;
        n58 = ((uint64_t)(high / 38) << 32) | ((middle / 38) << 16) | (low / 38);"""
    if source.count(old) != 1:
        raise ValueError("Unexpected nonstandard FT8 callsign decoder")
    path = build / "ft8_native_message.c"
    path.write_text(source.replace(old, new), encoding="utf-8")
    return path


def build_vfp_fft(zig, lib, build):
    # Deliberately emit native object files, with no LTO across this boundary.
    names = ("kiss_fft", "kiss_fft_alloc", "kiss_fft_stride", "kiss_fft_cleanup",
             "kiss_fft_next_fast_size", "kiss_fftr", "kiss_fftr_alloc", "kiss_fftr_packed", "kiss_fftri")
    renames = [f"-D{name}=ft8_hw_{name[5:]}" for name in names]
    objects = []
    for name in ("kiss_fft", "kiss_fftr"):
        obj = build / f"ft8_hw_fft_{name}.o"
        subprocess.run([str(zig), "cc", "-target", "thumb-linux-musleabi", "-mthumb", "-mcpu=cortex_a9",
                        "-mfpu=vfpv3-d16", "-mfloat-abi=softfp", "-Oz", "-ffp-contract=off", "-ffreestanding",
                        "-ffunction-sections", "-fdata-sections", "-fno-unwind-tables", "-fno-stack-protector",
                        "-DFT8_RADIO", "-Dmalloc=ft8_arm_malloc", "-Dfree=ft8_arm_free",
                        "-Dfprintf=ft8_arm_fprintf", "-Dexit=ft8_arm_exit", *renames,
                        "-c", str(lib / f"fft/{name}.c"), "-o", str(obj)], check=True)
        objects.append(obj)
    return objects


def build_vfp_decoder(zig, lib, build, decoder):
    marker = "void monitor_process(monitor_t* me, const float* frame)"
    init, process = (lib / "common/monitor.c").read_text(encoding="utf-8").split(marker)
    process = process.split("\n#ifdef WATERFALL_USE_PHASE\nvoid monitor_resynth", 1)[0]
    hw = build / "ft8_hw_monitor.c"
    hw.write_text('#include <common/monitor.h>\n#include <math.h>\n'
                  'void ft8_hw_fftr_packed(kiss_fftr_cfg, const kiss_fft_cpx *, kiss_fft_cpx *);\n'
                  'void ft8_hw_monitor(monitor_t* me, const int16_t* frame)'
                  + process.replace("kiss_fftr_packed(", "ft8_hw_fftr_packed(")
                  .replace("frame[frame_pos];", "frame[frame_pos] * (1.0f / 32768.0f);"),
                  encoding="utf-8")
    hard_decode = build / "ft8_hw_decode.c"
    hard_decode.write_text(decoder.read_text(encoding="utf-8")
                           .replace("ftx_find_candidates_in_band(", "ft8_hw_unused_search(")
                           .replace("ftx_decode_candidate(", "ft8_hw_candidate("), encoding="utf-8")
    monitor = build / "ft8_native_monitor.c"
    monitor.write_text(init, encoding="utf-8")
    objects = []
    for unit in (hw, hard_decode):
        obj = unit.with_suffix(".o")
        run(zig, "cc", "-target", "thumb-linux-musleabi", "-mthumb", "-mcpu=cortex_a9",
            "-mfpu=vfpv3-d16", "-mfloat-abi=softfp", "-Oz", "-ffp-contract=off",
            "-ffunction-sections", "-fdata-sections", "-DFTX_FT8_ONLY",
            "-I", lib, "-I", lib / "ft8", "-I", SOURCE, "-c", unit, "-o", obj)
        objects.append(obj)
    return (*objects, monitor)
