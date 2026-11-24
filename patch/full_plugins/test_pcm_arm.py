"""Replay PCM level fixtures against the paired DISPLAY V0110 ARM plugins."""

import struct

import numpy as np
from elftools.elf.elffile import ELFFile
from unicorn import UC_ARCH_ARM, UC_MODE_ARM, Uc
from unicorn.arm_const import (
    UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1,
    UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP, UC_CPU_ARM_CORTEX_A9,
)

from build import BUILD, SLOT_BASE, SLOT_END
from images import IMAGE_BASE, read_stock_display
from test_tuning import at_peak, color_bars, martin_m2_pcm

STOP, STACK, BUFFER = 0x61000000, 0x61009000, 0x6100A000
ARENA, RESULTS, TEXT = 0x609EBE30, 0x6100B000, b"PCM TEST"
FRAME = 768


class DisplayCpu:
    def __init__(self, image, base):
        self.cpu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
        for addr, size in ((0x603D0000, 0x30000), (base, 0x300000),
                           (SLOT_BASE, SLOT_END - SLOT_BASE), (0x609EB000, 0x15000),
                           (STOP, 0x45000)):
            self.cpu.mem_map(addr, size)
        self.cpu.mem_write(base, image)
        self.cpu.reg_write(UC_ARM_REG_CPSR, 0xDF)
        self.cpu.cpr_write(15, 0, 12, 0, 0, 0, False, base)
        self.cpu.cpr_write(15, 0, 1, 1, 2, 3, False, 3 << 10)

    def call(self, entry, *args):
        registers = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
        for register, value in zip(registers, args + (0,) * (4 - len(args)), strict=True):
            self.cpu.reg_write(register, value)
        self.cpu.reg_write(UC_ARM_REG_SP, STACK)
        self.cpu.reg_write(UC_ARM_REG_LR, STOP)
        self.cpu.emu_start(entry, STOP, count=80_000_000)
        pc = self.cpu.reg_read(UC_ARM_REG_PC)
        assert pc == STOP, (hex(entry), hex(pc))
        return self.cpu.reg_read(UC_ARM_REG_R0)

    def load(self, elf, sections):
        for name in sections:
            section = elf.get_section_by_name(name)
            self.cpu.mem_write(section["sh_addr"], section.data())
        return elf.get_section_by_name(".symtab")


def check_ft8(display, build):
    with (build / "ft8_rx.elf").open("rb") as stream:
        symbols = display.load(ELFFile(stream), (".stage1", ".payload"))
        prepare, host, backend = (symbols.get_symbol_by_name(name)[0]["st_value"]
                                  for name in ("ft8_fft_prepare", "ft8_mode_host", "backend"))
    with (build / "ft8_mode.elf").open("rb") as stream:
        display.load(ELFFile(stream), (".plugin",))
    call, cpu = display.call, display.cpu
    call(prepare)
    assert bytes(cpu.mem_read(backend, 4)) == struct.pack("<I", 2), "VFP backend did not start"
    mode_open, close, _, _, size, _, open_rx, begin, _, push_frame, finish, _, _, encode, tx_open, tx_next = (
        struct.unpack("<16I", cpu.mem_read(SLOT_BASE, 64))
    )
    call(mode_open, host)
    tx, tones = STOP + 0x1000, STOP + 0x1800
    cpu.mem_write(BUFFER, TEXT + b"\0")
    assert call(encode, BUFFER, tones) == 1
    assert call(tx_open, tx, 0x800, tones, 1000) == tx
    waveform = bytearray()
    while count := call(tx_next, tx, BUFFER, FRAME):
        waveform.extend(cpu.mem_read(BUFFER, 2 * count))
    assert len(waveform) == 2 * 79 * 2560
    signal = np.pad(np.frombuffer(waveform, dtype="<i2"), (8000, 4960))
    rx = call(open_rx, ARENA, size)
    assert rx, "FT8 receiver initialization failed"

    # Same signed PCM lane and leading header as the stock type-1 RX frame.
    for peak in (0, 4, 64, 32741):
        pcm = at_peak(signal, peak)
        call(begin, rx)
        for pos in range(0, len(pcm), FRAME):
            chunk = pcm[pos:pos + FRAME]
            frame = struct.pack("<HH", len(chunk), 0x8001) + chunk.tobytes()
            cpu.mem_write(BUFFER, frame)
            assert call(push_frame, rx, BUFFER, len(frame)) == len(chunk)
        count = call(finish, rx, RESULTS, 12, 13450)
        rows = bytes(cpu.mem_read(RESULTS, count * 44)) if count else b""
        if peak:
            assert TEXT + b"\0" in rows, (peak, count, rows)
        else:
            assert count == 0, rows
        print(f"PASS: ARM FT8 peak {peak}, {count} decoded messages", flush=True)
    call(close)


def sstv_state_offsets(elf):
    for unit in elf.get_dwarf_info().iter_CUs():
        for die in unit.iter_DIEs():
            name = die.attributes.get("DW_AT_name")
            if die.tag == "DW_TAG_structure_type" and name and name.value == b"sstv_state":
                return {field.attributes["DW_AT_name"].value.decode():
                        field.attributes["DW_AT_data_member_location"].value
                        for field in die.iter_children() if field.tag == "DW_TAG_member"}
    raise ValueError("SSTV plugin is missing the state layout")


def check_sstv(display, build):
    with (build / "sstv.elf").open("rb") as stream:
        elf = ELFFile(stream)
        display.load(elf, (".plugin",))
        offsets = sstv_state_offsets(elf)
    call, cpu = display.call, display.cpu
    start, feed, _, close = struct.unpack("<4I", cpu.mem_read(SLOT_BASE, 16))
    scratch = STOP + 0x15000

    def check_peak(pcm, expected, first=0):
        cpu.mem_write(BUFFER, pcm.tobytes())
        call(feed, BUFFER, len(pcm), first)
        actual = struct.unpack("<I", cpu.mem_read(scratch + offsets["pcm_info"], 4))[0]
        assert actual == (len(pcm) << 16) | expected, (expected, actual & 0xFFFF)

    call(start, scratch, 0x30000)
    for index, sample in enumerate((0, -4, -32741, -32768)):
        check_peak(np.full(FRAME, sample, dtype="<i2"), abs(sample), index * FRAME)
    call(close)
    print("PASS: ARM SSTV reports peaks 0, 4, 32741 and 32768 for 768-sample frames")

    call(start, scratch, 0x30000)
    # Simulate a recording that ends mid-picture with a strong harmonic and
    # a peak just below full scale, as in the reported 768/P32741 case.
    signal = at_peak(martin_m2_pcm(color_bars(114), -180, 0.7), 32741)
    for first in range(0, len(signal), FRAME):
        chunk = signal[first:first + FRAME]
        check_peak(chunk, np.abs(chunk.astype(np.int32)).max(), first)
    mode = cpu.mem_read(scratch + offsets["mode"], 1)[0]
    lines, = struct.unpack("<H", cpu.mem_read(scratch + offsets["lines_decoded"], 2))
    assert mode == 40 and 110 <= lines <= 114, (mode, lines)
    print(f"PASS: ARM Martin M2 peak 32741, decoded {lines} rows from a partial frame")
    call(close)


def main():
    _, image = read_stock_display()
    check_ft8(DisplayCpu(image, IMAGE_BASE), BUILD)
    check_sstv(DisplayCpu(image, IMAGE_BASE), BUILD)


if __name__ == "__main__":
    main()
