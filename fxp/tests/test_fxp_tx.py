"""Exercise FXP v2 TX queues and DMA on a built DISPLAY ELF under Unicorn."""

import argparse
import struct
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM, Uc
from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP


ROOT = Path(__file__).resolve().parents[2]
SCRATCH = 0x61001000
RETURN = 0x61000000
STOCK_SILENCE = 0x6095C500
DMA_STATUS = 0xE82000E4
DMA_BUSY = 1 << 2
DMA_ERROR = 1 << 4
TX_STOP, TX_START, SET_FREQ, TX_RENEW, CW_CTRL = 0, 1, 3, 7, 11
KEYED, HANG, DRAINING, FAULT = 3, 4, 5, 7


class Display:
    def __init__(self, path: Path):
        self.cpu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.cpu.mem_map(0x60200000, 0x100000)
        self.cpu.mem_map(0x60400000, 0x600000)
        self.cpu.mem_map(0x61000000, 0x20000)
        self.cpu.mem_map(0xE8200000, 0x1000)
        with path.open("rb") as stream:
            elf = ELFFile(stream)
            self.symbols = {s.name: s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols()}
            for section in elf.iter_sections():
                if section["sh_flags"] & 2 and section["sh_size"]:
                    self.cpu.mem_write(section["sh_addr"], section.data())

        self.now_ms = 0
        self.sent = []
        for address in (0x60414A1C, 0x6041669C, 0x60402FA8):
            self.cpu.mem_write(address, struct.pack("<I", 0xE12FFF1E))  # bx lr
            self.cpu.hook_add(UC_HOOK_CODE, self.stock_call, begin=address, end=address)
        self.report(0x80)  # MAIN reports RX and FXP mode.
        self.cpu.mem_write(0x607BF004, b"\x01")  # FXP took ownership of VRAM.
        self.cpu.mem_write(0x607C4012, struct.pack("<H", 500))  # DSP PCM credit.

    def stock_call(self, cpu, address, _size, _data):
        if address == 0x6041669C:
            cpu.reg_write(UC_ARM_REG_R0, self.now_ms * 1000)
        if address == 0x60414A1C:
            self.sent.append(bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_R0), 9)))

    def call(self, name, *args):
        self.cpu.reg_write(UC_ARM_REG_CPSR, 0x13)
        self.cpu.reg_write(UC_ARM_REG_SP, 0x61010000)
        self.cpu.reg_write(UC_ARM_REG_LR, RETURN)
        for i in range(4):
            self.cpu.reg_write(UC_ARM_REG_R0 + i, args[i] if i < len(args) else 0)
        self.cpu.emu_start(self.symbols[name], RETURN, count=200_000)
        assert self.cpu.reg_read(UC_ARM_REG_PC) == RETURN, name
        return self.cpu.reg_read(UC_ARM_REG_R0)

    def report(self, status):
        packet = bytearray(0x13C)
        packet[0], packet[9], packet[33] = 0x20, status, 0x82
        packet[-1] = sum(packet) & 0xFF
        self.cpu.mem_write(SCRATCH, bytes(packet))
        self.call("fxp_on_uart_packet", SCRATCH, len(packet))

    def uart_busy(self, busy):
        self.cpu.mem_write(0x607C02BD, bytes([busy]))

    def start_tx(self, hang_ms=0, lease_ms=30_000):
        self.cpu.mem_write(SCRATCH, struct.pack("<QHHIHH", 0, 0, hang_ms, lease_ms, 0, 0))
        assert self.call("audio_tx_start", SCRATCH, 0, 0) == 0
        assert self.sent[-1][1] == TX_START
        self.report(0x81 | (self.sent[-1][4] << 2))
        self.call("fxp_tx_service")
        assert self.call("audio_tx_state") == KEYED
        self.sent.clear()

    def write_pcm(self, samples):
        self.cpu.mem_write(SCRATCH, struct.pack("<h", 123) * samples)
        assert self.call("audio_tx_write", SCRATCH, samples) == samples

    def dma_source(self):
        return self.call("fxp_radio_dma_source", STOCK_SILENCE)

    def dma_done(self, status=0):
        self.cpu.mem_write(DMA_STATUS, struct.pack("<I", status))
        self.call("fxp_radio_dma_done")


def verify_cw_cancel(elf):
    for busy_at_cancel in (True, False):
        display = Display(elf)
        display.uart_busy(True)
        display.call("radio_set_freq_hz", 0, 0, 7_040_000, 0)
        display.cpu.mem_write(SCRATCH, b"TEST\x00")
        assert display.call("radio_cw_send_text", SCRATCH, 0) == 0
        display.call("radio_cw_key", 1, 0)
        display.call("radio_set_freq_hz", 1, 0, 7_041_000, 0)
        display.uart_busy(busy_at_cancel)
        display.call("radio_cw_abort")
        display.uart_busy(False)
        display.call("fxp_link_pump")
        assert [(p[1], p[3]) for p in display.sent] == [(CW_CTRL, 4), (SET_FREQ, 0), (SET_FREQ, 1)]


def verify_dma_fault(elf):
    display = Display(elf)
    display.start_tx()
    display.write_pcm(800)
    assert display.dma_source() != STOCK_SILENCE
    display.uart_busy(True)
    display.now_ms = 16_000
    display.call("fxp_tx_service")  # TX_RENEW is now queued behind the busy UART.
    display.dma_done(DMA_ERROR | DMA_BUSY)
    display.uart_busy(False)
    display.call("fxp_link_pump")  # The ISR latched the fault before the next TX service pass.
    assert display.sent == []
    assert display.call("audio_tx_state") == FAULT
    assert display.dma_source() == STOCK_SILENCE
    display.call("fxp_tx_service")
    assert [p[1] for p in display.sent] == [TX_STOP]
    display.report(0x80)
    display.call("fxp_tx_service")
    display.now_ms += 200
    display.call("fxp_tx_service")
    assert not display.call("audio_tx_available")  # The outstanding DMA frame is still borrowed.
    display.dma_done()
    display.call("fxp_tx_service")
    display.now_ms += 200
    display.call("fxp_tx_service")
    assert display.call("audio_tx_available")
    display.start_tx()  # A fresh attempt clears the reported fault.


def verify_dma_fault_before_borrow(elf):
    display = Display(elf)
    display.start_tx()
    display.cpu.mem_write(0x607C4012, bytes(2))  # DSP is out of PCM credit.
    display.cpu.mem_write(DMA_STATUS, struct.pack("<I", DMA_ERROR))
    assert display.dma_source() == STOCK_SILENCE
    assert display.call("audio_tx_state") == FAULT
    display.call("audio_tx_end")  # Plugin cleanup must queue STOP before further radio commands.
    display.call("radio_set_freq_hz", 0, 0, 7_040_000, 0)
    assert [p[1] for p in display.sent] == [TX_STOP, SET_FREQ]


def verify_hang(elf):
    for hang_ms in (0, 500):
        display = Display(elf)
        display.start_tx(hang_ms)
        display.write_pcm(801)
        assert display.call("audio_tx_end") == 0
        assert display.call("audio_tx_space") == 0
        display.call("fxp_tx_service")
        assert display.dma_source() != STOCK_SILENCE
        display.dma_done()
        assert display.dma_source() != STOCK_SILENCE  # Final PCM frame is padded and sent.
        display.now_ms = 800
        display.call("fxp_tx_service")
        assert display.call("audio_tx_state") == KEYED and display.sent == []
        display.dma_done()
        display.call("fxp_tx_service")
        if hang_ms:
            assert display.call("audio_tx_state") == HANG and display.sent == []
            display.now_ms += hang_ms - 1
            display.call("fxp_tx_service")
            assert display.sent == []
            display.now_ms += 1
            display.call("fxp_tx_service")
        assert display.call("audio_tx_state") == DRAINING
        assert [p[1] for p in display.sent] == [TX_STOP]


def verify_long_sstv_lease(elf):
    display = Display(elf)
    display.start_tx(lease_ms=300_000)
    for elapsed_ms in range(30_000, 300_000, 30_000):
        display.now_ms = elapsed_ms
        display.call("fxp_tx_service")
        assert display.sent[-1][1] == TX_RENEW and display.sent[-1][8] == 180
        assert display.call("audio_tx_state") == KEYED
    assert len(display.sent) == 9
    display.call("audio_tx_abort")
    assert display.sent[-1][1] == TX_STOP


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path, nargs="?", default=ROOT / "work/fxp_build/display/fxp_display.elf")
    args = parser.parse_args()
    verify_cw_cancel(args.elf)
    verify_dma_fault(args.elf)
    verify_dma_fault_before_borrow(args.elf)
    verify_hang(args.elf)
    verify_long_sstv_lease(args.elf)
    print("PASS: FXP v2 TX cancellation, DMA fault stop/recovery, drained PCM and long SSTV lease renewal")
