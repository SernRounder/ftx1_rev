"""Build the paired DISPLAY and MAIN images and FT8, CW, SSTV SD modules."""

import argparse
import os
from pathlib import Path
import re
import struct
import tempfile
import zlib

from elftools.elf.elffile import ELFFile

BENCH = Path(__file__).resolve().parent
ROOT = BENCH.parents[1]
SOURCE = BENCH / "src"
BUILD = ROOT / "patch/build/full-plugins"
CW_SEARCH = SOURCE / "cw_decode.c"

from native import (CODEC, build_vfp_decoder, build_vfp_fft, run,
                    write_native_decoder, write_native_ldpc,
                    write_native_message, write_native_pulse)
from library import prepare_library
from images import pack_display, pack_main, read_stock_display, read_stock_main

SLOT_HEADER = (SOURCE / "mode_plugin_slot.h").read_text(encoding="ascii")
SLOT_BASE, SLOT_END = (int(re.search(rf"#define {name}\s+(0x[0-9a-f]+)", SLOT_HEADER)[1], 16)
                       for name in ("MODE_SLOT_BASE", "MODE_SLOT_END"))
FT8_ABI = int(re.search(r"MODE_PLUGIN_FT8_ABI\s*=\s*(\d+)",
                        (SOURCE / "mode_plugin.h").read_text(encoding="ascii"))[1])
ARM = ("-target", "thumb-linux-musleabi", "-mthumb", "-flto", "-mcpu=cortex_a9")
FLAGS = ("-DFTX_LDPC_FIXED_POINT", "-DFT8_RADIO", "-DFT8_DMA_TX_SLOTS=2", "-DFTX_FT8_ONLY",
         "-DFT8_RADIO_TX_HOOKS", "-DFT8_CUSTOM_MODES", "-DFT8_LIVE", "-DFT8_HOOK_VECTORS",
         "-DFT8_VFP", "-DFT8_VFP_ONLY")
COMPILE = ("-Oz", "-g", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
           "-fno-unwind-tables", "-ffunction-sections", "-fdata-sections")
LINK = ("-static", "-Wl,--gc-sections", "-Wl,--no-undefined")


def link_display(zig, lib, build, name, entry, linker, mode, sources):
    elf = build / name
    run(zig, "cc", *ARM, *FLAGS, mode, *COMPILE, "-nostartfiles", *LINK,
        f"-Wl,-e,{entry}", f"-Wl,-T,{linker}",
        *(f"-D{fn}=ft8_arm_{fn}" for fn in ("malloc", "calloc", "free", "fprintf", "exit")),
        "-DLOG_PRINTF(...)=((void)0)", "-D_GNU_SOURCE",
        "-I", lib, "-I", lib / "ft8", "-I", SOURCE, "-I", build, "-I", lib / "common",
        *sources, "-lm", "-o", elf)
    return elf


def build_host(zig, lib, build):
    files = (
        "ft8_mode_host.c", "mode_plugin.c", "ft8_adif.c", "ft8_radio.c", "ft8_dma_tx.c",
        "ft8_radio_tasks.S", "ft8_radio_dma_hooks.S", "ft8_menu.c", "ft8_live.c",
        "ft8_touch.S", "func_menu_tile.S", "ft8_radio_hooks.S", "ft8_vectors.S",
        "ft8_fft.c", "ft8_vfp.S", "ft8_locator.c",
    )
    return link_display(zig, lib, build, "ft8_rx.elf", "ft8_arm_api",
                        SOURCE / "ft8_radio.ld", "-DFT8_MODE_PLUGINS",
                        [SOURCE / name for name in files])


def pack_plugin(elf_path, entry, mode, abi, table_bytes, callbacks):
    with elf_path.open("rb") as file:
        elf = ELFFile(file)
        section = elf.get_section_by_name(".plugin")
        symbols = elf.get_section_by_name(".symtab")
        table, = symbols.get_symbol_by_name(entry)
        if (section["sh_addr"] != SLOT_BASE or section["sh_type"] != "SHT_PROGBITS" or
                table["st_value"] != SLOT_BASE or table["st_size"] != table_bytes):
            raise ValueError(f"{entry} ABI table must start at {SLOT_BASE:#x}")
        for other in elf.iter_sections():
            if other["sh_size"] and other["sh_flags"] & 2 and other.name != section.name:
                raise ValueError(f"Unexpected loadable plugin section {other.name}")
        code = section.data()
        if len(code) > SLOT_END - SLOT_BASE:
            raise ValueError(f"{entry} exceeds the {SLOT_END - SLOT_BASE}-byte slot")
        entries = {symbol["st_value"] for symbol in symbols.iter_symbols()
                   if symbol["st_info"]["type"] == "STT_FUNC" and symbol["st_size"]}
        for field in callbacks:
            address, = struct.unpack_from("<I", code, field)
            offset = (address & ~1) - SLOT_BASE
            if (address not in entries or not table_bytes <= offset <= len(code) - (2 if address & 1 else 4)
                    or (not address & 1 and address & 3)):
                raise ValueError(f"{entry} callback at byte {field} is invalid: {address:#x}")
    prefix = struct.pack("<4s3I", b"FMP1", abi, mode, len(code))
    return prefix + struct.pack("<I", zlib.crc32(prefix + code)) + code


def build_ft8(zig, lib, build, card):
    write_native_pulse(build)
    decoder = write_native_decoder(lib, build)
    generated = {"decode": decoder, "ldpc": write_native_ldpc(lib, build),
                 "message": write_native_message(lib, build)}
    fft = build_vfp_fft(zig, lib, build)
    *vfp, monitor = build_vfp_decoder(zig, lib, build, decoder)
    files = ("ft8_arm.c", "ft8_ui.c", "ft8_vfp.S", "ft8_rx.c", "ft8_tx.c",
             "ft8_locator.c", "ft8_distance.c")
    sources = [*(SOURCE / name for name in files[:3]), *fft, *vfp,
               *(SOURCE / name for name in files[3:]), monitor,
               lib / "fft/kiss_fft.c", lib / "fft/kiss_fftr.c",
               *(generated.get(name, lib / f"ft8/{name}.c") for name in CODEC)]
    script = (SOURCE / "ft8_mode.ld").read_text(encoding="ascii")
    linker = build / "ft8_mode_link.ld"
    linker.write_text(script.replace("MODE_SLOT_BASE", f"{SLOT_BASE:#x}")
                      .replace("MODE_SLOT_SIZE", f"{SLOT_END - SLOT_BASE:#x}"), encoding="ascii")
    entry = "ft8_mode_plugin"
    elf = link_display(zig, lib, build, "ft8_mode.elf", entry, linker, "-DFT8_MODE_MODULE", sources)
    callbacks = (*range(0, 8, 4), *range(24, 72, 4), *range(80, 100, 4))
    (card / "FT8.BIN").write_bytes(pack_plugin(elf, entry, 2, FT8_ABI, 104, callbacks))


def build_rx(zig, build, card, name, mode, decoder):
    entry = f"{name}_plugin"
    linker = build / f"{name}.ld"
    linker.write_text(
        f"ENTRY({entry})\nSECTIONS {{\n"
        f"  .plugin {SLOT_BASE:#x} : {{ KEEP(*(.mode_rx_api))\n"
        "    *(.text* .rodata* .data* .bss*) *(COMMON) . = ALIGN(4); }\n"
        "  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }\n"
        "}\n", encoding="ascii")
    elf = build / f"{name}.elf"
    run(zig, "cc", "-target", "thumb-freestanding-eabi", "-mcpu=cortex_a9", "-mthumb",
        "-mfloat-abi=soft", *COMPILE, "-nostdlib", *LINK,
        f"-Wl,-e,{entry}", f"-Wl,-T,{linker}", "-I", SOURCE, "-I", decoder.parent,
        SOURCE / f"{entry}.c", decoder, "-o", elf)
    (card / f"{name.upper()}.BIN").write_bytes(pack_plugin(elf, entry, mode, 1, 16, range(0, 16, 4)))


def build_main(rx_bin, build):
    suffix = ".exe" if os.name == "nt" else ""
    asm = build / "main.s"
    obj = build / "main.o"
    hooks = build / "hooks.o"
    run(rx_bin / f"rx-elf-gcc{suffix}", "-S", "-Os", "-fno-tree-tail-merge",
        "-fno-tree-dominator-opts", "-fno-tree-reassoc", "-Wall", "-Wextra", "-Werror",
        "-ffreestanding", "-fno-unwind-tables", "-DFT8_MODE_PLUGINS",
        SOURCE / "ft8_main.c", "-o", asm)
    run(rx_bin / f"rx-elf-as{suffix}", asm, "-o", obj)
    run(rx_bin / f"rx-elf-as{suffix}", "--defsym", "FT8_MODE_PLUGINS=1",
        SOURCE / "ft8_main_hooks.S", "-o", hooks)
    run(rx_bin / f"rx-elf-ld{suffix}", "--relax", "-T", SOURCE / "ft8_main.ld",
        hooks, obj, "-o", build / "ft8_main.elf")


def build_kit(zig, rx_bin, checkout, build):
    display_blob, display_stock = read_stock_display()
    main_stock = read_stock_main()
    card = build / "FTX-1"
    card.mkdir(parents=True)
    with tempfile.TemporaryDirectory(prefix="ft8-lib-", dir=build) as directory:
        lib = Path(directory)
        prepare_library(checkout, lib)
        build_host(zig, lib, build)
        build_ft8(zig, lib, build, card)
    build_rx(zig, build, card, "cw", 4, CW_SEARCH)
    build_rx(zig, build, card, "sstv", 6, SOURCE / "sstv_robot36.c")
    build_main(rx_bin, build)
    pack_display(display_blob, display_stock, build)
    pack_main(main_stock, build)


def publish_kit(candidate):
    """Replace the completed kit as a directory, rolling back a failed rename."""
    lock = BUILD.with_suffix(".lock")
    lock.mkdir()
    try:
        previous = candidate.with_name("previous")
        if BUILD.exists():
            if BUILD.resolve() != BUILD:
                raise ValueError(f"Build output is a link: {BUILD}")
            BUILD.rename(previous)
        try:
            candidate.rename(BUILD)
        except OSError:
            if previous.exists():
                previous.rename(BUILD)
            raise
    finally:
        lock.rmdir()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", type=Path, required=True)
    parser.add_argument("--rx-bin", type=Path, required=True)
    parser.add_argument("--ft8-lib", type=Path, default=ROOT / "work/ft8_lib",
                        help="checkout containing the pinned upstream commit")
    args = parser.parse_args()
    BUILD.parent.mkdir(parents=True, exist_ok=True)
    os.environ.setdefault("ZIG_GLOBAL_CACHE_DIR", str(BUILD.parent / "zig-global"))
    os.environ.setdefault("ZIG_LOCAL_CACHE_DIR", str(BUILD.parent / "zig-local"))
    with tempfile.TemporaryDirectory(prefix="plugins-", dir=BUILD.parent) as directory:
        candidate = Path(directory) / "candidate"
        build_kit(args.zig.resolve(), args.rx_bin.resolve(), args.ft8_lib.resolve(), candidate)
        publish_kit(candidate)
    print(BUILD.relative_to(ROOT))


if __name__ == "__main__":
    main()
