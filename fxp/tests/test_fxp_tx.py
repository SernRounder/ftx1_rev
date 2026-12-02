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
TX_STOP, TX_START, TX_RENEW, CAT_REQ = 0, 1, 7, 0x10
CAT_FLAG_FIRST, CAT_FLAG_EXEC, CAT_FLAG_WANT_RESP = 0x80, 0x40, 0x20
CAT_SEQ_MASK, CAT_SEQ_ABORT = 0x1F, 0x1F
CAT_RESP_CMD, CAT_RESP_BYTES = 0x43, 35
CAT_RESP_MAGIC0, CAT_RESP_MAGIC1 = 0xF8, 0xCA
CAT_RFLAG_ERR, CAT_RFLAG_MORE = 0x80, 0x40
KEYED, HANG, DRAINING, FAULT = 3, 4, 5, 7


def _s32(v: int) -> int:
    return v - 0x100000000 if v >= 0x80000000 else v


def _make_cat_resp_pkt(seq: int, payload: bytes, *, more: bool = False, err: bool = False) -> bytes:
    assert len(payload) <= 29
    pkt = bytearray(CAT_RESP_BYTES)
    pkt[0] = CAT_RESP_CMD
    pkt[1] = CAT_RESP_MAGIC0
    pkt[2] = CAT_RESP_MAGIC1
    pkt[3] = seq & CAT_SEQ_MASK
    pkt[4] = (CAT_RFLAG_ERR if err else 0) | (CAT_RFLAG_MORE if more else 0) | len(payload)
    pkt[5:5 + len(payload)] = payload
    pkt[-1] = sum(pkt[:-1]) & 0xFF
    return bytes(pkt)


def _reassemble_cat_cmds(sent: list[bytes]) -> list[tuple[int, str]]:
    out: list[tuple[int, str]] = []
    cur_seq = None
    cur_buf = bytearray()
    for p in sent:
        if p[1] != CAT_REQ:
            continue
        flags = p[3]
        seq = flags & CAT_SEQ_MASK
        chunk = bytes(b for b in p[4:9] if b != 0)
        if flags & CAT_FLAG_FIRST:
            cur_seq = seq
            cur_buf = bytearray(chunk)
        elif seq == cur_seq:
            cur_buf.extend(chunk)
        if flags & CAT_FLAG_EXEC:
            out.append((seq, cur_buf.decode("ascii")))
            cur_seq = None
            cur_buf = bytearray()
    return out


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

    def report(self, status, *, mode_a=1, mode_b=3, focus_b=False, tx_leds=0,
               meter_page=False, power=0, swr=0, meters=((7, 0), (7, 0)),
               telemetry=0, retired_meter=0, frame_type=0x20):
        packet = bytearray({0x20: 0x13C, 0x60: 0x14D, 0x62: 0x23B}[frame_type])
        packet[0], packet[9], packet[33] = frame_type, status, 0x82
        packet[1] = 3 if meter_page else 1
        packet[29], packet[31], packet[32] = retired_meter, tx_leds, telemetry
        packet[0x9C], packet[0xA1] = power, swr
        packet[0xA3], packet[0xEF] = mode_a, mode_b
        packet[0xA4] = 0x80 if focus_b else 0
        packet[0xCE:0xD0], packet[0x11A:0x11C] = map(bytes, meters)
        packet[-1] = sum(packet) & 0xFF
        self.cpu.mem_write(SCRATCH, bytes(packet))
        self.call("fxp_on_uart_packet", SCRATCH, len(packet))
        return bytes(self.cpu.mem_read(SCRATCH, len(packet)))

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


    def send_cat(self, cmd: str, resp_addr: int = 0, resp_cap: int = 0, timeout_ms: int = 0) -> int:
        self.cpu.mem_write(SCRATCH, cmd.encode("ascii") + b"\x00")
        return _s32(self.call("radio_cat_cmd", SCRATCH, resp_addr, resp_cap, timeout_ms))

    def inject_uart(self, pkt: bytes) -> int:
        buf = SCRATCH + 0x400
        self.cpu.mem_write(buf, pkt)
        return _s32(self.call("fxp_on_uart_packet", buf, len(pkt)))


def verify_cw_cancel(elf):
    for busy_at_cancel in (True, False):
        display = Display(elf)
        display.uart_busy(True)
        assert display.send_cat("FA007040000;") == 0
        assert display.send_cat("KM1TEST;") == 0
        assert display.send_cat("KY01;") == 0
        assert display.send_cat("TX1;") == 0
        assert display.send_cat("FB007041000;") == 0
        display.uart_busy(busy_at_cancel)
        display.call("radio_cw_abort")
        display.uart_busy(False)
        display.call("fxp_link_pump")
        cmds = _reassemble_cat_cmds(display.sent)
        assert [c for _, c in cmds] == ["KY00;", "TX0;", "FA007040000;", "FB007041000;"], cmds
        assert cmds[0][0] == CAT_SEQ_ABORT and cmds[1][0] == CAT_SEQ_ABORT


def verify_cat_rpc(elf):
    # 1) Invalid arguments -> -3
    display = Display(elf)
    assert _s32(display.call("radio_cat_cmd", 0, 0, 0, 0)) == -3
    assert display.send_cat("A;") == -3
    assert display.send_cat("FA014074000") == -3
    assert display.send_cat("FA0;TX0;") == -3
    assert display.send_cat("A" * 55 + ";") == -3
    assert display.send_cat("SS05;", SCRATCH + 0x100, 0, 50) == -3
    assert display.sent == []

    # 2) Single-chunk & multi-chunk fire-and-forget TX framing
    assert display.send_cat("SS05;") == 0
    assert len(display.sent) == 1
    assert display.sent[0][1] == CAT_REQ
    assert (display.sent[0][3] & (CAT_FLAG_FIRST | CAT_FLAG_EXEC | CAT_FLAG_WANT_RESP)) == (CAT_FLAG_FIRST | CAT_FLAG_EXEC)
    assert display.sent[0][4:9] == b"SS05;"
    display.sent.clear()
    assert display.send_cat("FA014074000;") == 0
    assert len(display.sent) == 3
    assert _reassemble_cat_cmds(display.sent)[0][1] == "FA014074000;"

    # 3) Stock 0x43 (no magic) passes through (returns 0); magic 0x43 is consumed (returns 1)
    stock_43 = bytearray(CAT_RESP_BYTES)
    stock_43[0] = CAT_RESP_CMD
    stock_43[1] = 0x11
    stock_43[2] = 0x22
    stock_43[-1] = sum(stock_43[:-1]) & 0xFF
    assert display.inject_uart(bytes(stock_43)) == 0
    assert display.inject_uart(_make_cat_resp_pkt(7, b"STRAY;")) == 1

    # 4) Sync timeout (-2) when no matching 0x43 arrives
    d_to = Display(elf)
    resp_addr = SCRATCH + 0x200
    d_to.cpu.mem_write(resp_addr, b"ZZZZ")
    assert d_to.send_cat("SS05;", resp_addr, 32, 50) == -2
    assert d_to.cpu.mem_read(resp_addr, 1) == b"\x00"
    assert _reassemble_cat_cmds(d_to.sent)[0][1] == "SS05;"
    assert (d_to.sent[-1][3] & (CAT_FLAG_EXEC | CAT_FLAG_WANT_RESP)) == (CAT_FLAG_EXEC | CAT_FLAG_WANT_RESP)

    # Now test full single-chunk, wrong-seq, multi-chunk, and error reassembly through the
    # compiled fxp_on_uart_packet + radio_cat_cmd path by arming a tiny ARM stub at 0x6041669C
    #? No! We can drive the REAL compiled functions in Unicorn by hooking fxp_link_pump's first
    # call inside the wait loop: simply save/restore nothing needed if we patch a 4-instruction
    # ARM callback at 0x6041669C? Even cleaner: at 0x6041669C, Unicorn lets us call
    # fxp_on_uart_packet directly from ARM! Write a 20-byte ARM stub at 0x61004000 that calls
    # fxp_on_uart_packet(pkt_buf, 35) once on the first 0x6041669C call inside the wait loop!
    # Wait: even simpler, test both:
    # (A) Call radio_cat_cmd with a tiny ARM hook at 0x61004000 that invokes fxp_on_uart_packet
    #     for each scripted 0x43 frame when time_now_ms is called inside the wait loop!
    def run_sync_scripted(cmd: str, make_pkts, *, resp_cap: int = 64):
        d = Display(elf)
        on_uart = d.symbols["fxp_on_uart_packet"]
        pkt_base = 0x61005000
        rc_base = 0x61005F00
        scripted: list[bytes] = []
        seq_seen = [0]
        injected = [0]
        stub_addr = 0x61004000
        # ARM stub at stub_addr:
        #   push {r1-r3, r12, lr}
        #   ldr r0, [pc, #20]    ; pkt ptr
        #   mov r1, #35
        #   ldr r12, [pc, #16]   ; fxp_on_uart_packet (Thumb bit set!)
        #   blx r12
        #   ldr r1, [pc, #12]    ; rc store ptr
        #   str r0, [r1]
        #   mov r0, #0           ; return 0 us
        #   pop {r1-r3, r12, pc}
        #   .word pkt_ptr
        #   .word on_uart
        #   .word rc_ptr
        stub_words = [
            0xE92D500E,  # push {r1-r3, r12, lr}
            0xE59F0018,  # ldr r0, [pc, #24]
            0xE3A01023,  # mov r1, #35
            0xE59FC014,  # ldr r12, [pc, #20]
            0xE12FFF3C,  # blx r12
            0xE59F1010,  # ldr r1, [pc, #16]
            0xE5810000,  # str r0, [r1]
            0xE3A00000,  # mov r0, #0
            0xE8BD900E,  # pop {r1-r3, r12, pc}
            pkt_base,
            on_uart,
            rc_base,
        ]
        d.cpu.mem_write(stub_addr, struct.pack(f"<{len(stub_words)}I", *stub_words))

        def on_stock2(cpu, address, _size, _data):
            if address == 0x60414A1C:
                pkt = bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_R0), 9))
                d.sent.append(pkt)
                if pkt[1] == CAT_REQ and (pkt[3] & (CAT_FLAG_EXEC | CAT_FLAG_WANT_RESP)) == (CAT_FLAG_EXEC | CAT_FLAG_WANT_RESP):
                    seq_seen[0] = pkt[3] & CAT_SEQ_MASK
                    scripted.extend(make_pkts(seq_seen[0]))
            elif address == 0x6041669C:
                if injected[0] < len(scripted):
                    idx = injected[0]
                    injected[0] += 1
                    d.cpu.mem_write(pkt_base, scripted[idx])
                    d.cpu.mem_write(stub_addr + 9 * 4, struct.pack("<I", pkt_base))
                    d.cpu.mem_write(stub_addr + 11 * 4, struct.pack("<I", rc_base + 4 * idx))
                    cpu.reg_write(UC_ARM_REG_PC, stub_addr)
                else:
                    d.now_ms += 10
                    cpu.reg_write(UC_ARM_REG_R0, d.now_ms * 1000)

        # Replace hooks with on_stock2 on a fresh Display? No, hook_add runs after default stock_call;
        # clear d.sent and override PC when injecting:
        d.cpu.hook_add(UC_HOOK_CODE, on_stock2, begin=0x60414A1C, end=0x60414A1C)
        d.cpu.hook_add(UC_HOOK_CODE, on_stock2, begin=0x6041669C, end=0x6041669C)
        resp_buf = SCRATCH + 0x200
        d.cpu.mem_write(resp_buf, b"\xAA" * resp_cap)
        rc = d.send_cat(cmd, resp_buf, resp_cap, 200)
        reply = bytes(d.cpu.mem_read(resp_buf, resp_cap)).split(b"\x00", 1)[0].decode("ascii")
        uart_rcs = [struct.unpack("<I", d.cpu.mem_read(rc_base + 4 * i, 4))[0] for i in range(injected[0])]
        return rc, reply, uart_rcs

    # Single-chunk reply + wrong-seq frame ignored beforehand
    rc, reply, urcs = run_sync_scripted(
        "SS05;",
        lambda seq: [
            _make_cat_resp_pkt((seq % 30) + 1, b"WRONG;"),
            _make_cat_resp_pkt(seq, b"SS0550000;"),
        ],
    )
    assert rc == len("SS0550000;") and reply == "SS0550000;" and urcs == [1, 1], (rc, reply, urcs)

    # Multi-chunk reply (29 + 13 = 42 bytes)
    part1 = b"EX030101ABCDEFGHIJKLMNOPQRSTU"
    part2 = b"VWXYZ0123456;"
    assert len(part1) == 29
    rc, reply, urcs = run_sync_scripted(
        "EX030101;",
        lambda seq: [
            _make_cat_resp_pkt(seq, part1, more=True),
            _make_cat_resp_pkt(seq, part2, more=False),
        ],
    )
    expected = (part1 + part2).decode("ascii")
    assert rc == len(expected) and reply == expected and urcs == [1, 1], (rc, reply, urcs)

    # Error response -> -1
    rc, reply, urcs = run_sync_scripted(
        "PB01;",
        lambda seq: [_make_cat_resp_pkt(seq, b"", err=True)],
    )
    assert rc == -1 and reply == "" and urcs == [1], (rc, reply, urcs)


def verify_radio_mode_and_meters(elf):
    display = Display(elf)
    stock_select_vfo = 0x60425838
    display.cpu.mem_write(stock_select_vfo, struct.pack("<I", 0xE12FFF1E))  # bx lr
    calls = []

    def select_vfo(cpu, _address, _size, _data):
        layout, focus = (cpu.reg_read(reg) for reg in (UC_ARM_REG_R0, UC_ARM_REG_R0 + 1))
        calls.append((layout, focus))
        cpu.reg_write(UC_ARM_REG_R0, focus)

    display.cpu.hook_add(UC_HOOK_CODE, select_vfo, begin=stock_select_vfo, end=stock_select_vfo)

    def state():
        display.call("radio_get_state", SCRATCH)
        return bytes(display.cpu.mem_read(SCRATCH, 80))

    # Byte 7 stays zero across real changes to the pane mode and selected VFO.
    display.cpu.mem_write(0x60939947, b"\x00")
    display.report(0x80, mode_a=0x81, mode_b=3)
    assert state()[42:44] == bytes([0, 1])  # A, USB
    display.cpu.mem_write(0x60939947, b"\x07")
    display.report(0x80, mode_a=1, mode_b=3, focus_b=True)
    assert state()[42:44] == bytes([1, 3])  # B, CW-U
    assert calls == [(0, 0), (7, 1)]

    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 0
    display.report(0x83, mode_a=1, mode_b=3, tx_leds=0x02, meter_page=True, power=97, swr=56)
    assert state()[47] == 1  # RF active even with the FXP status byte reporting BUSY.
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
    assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4)) == (97, 150)
    display.cpu.mem_write(0x60935BB4 + 0x1F, b"\x02")  # Stock UI still has the previous TX indicator.
    display.report(0x80)
    assert state()[47] == 0
    display.report(0x83, mode_a=3, tx_leds=0x02, meters=((0x20, 96), (7, 0)))
    assert state()[47] == 1  # Manual CW keying: BUSY for leases, but real RF is ON.
    display.report(0x83, mode_a=3)
    assert state()[47] == 0  # BUSY persists in CW mode even after RF ends.


def verify_stock_shutdown_request(elf):
    display = Display(elf)
    assert display.call("fxp_on_hw_key", 0x031F, 2) == 0
    assert display.call("v2_exit_requested") == 0
    display.cpu.mem_write(0x607C07C8, b"\x01")
    assert display.call("v2_exit_requested") == 1
    display.cpu.mem_write(0x607C07C7, b"\x10\x00")
    assert display.call("v2_exit_requested") == 1


def verify_plugin_rf_meters(elf):
    for status, mode, frame_type in ((0x83, 3, 0x20), (0x83, 2, 0x60), (0x81, 1, 0x62)):
        display = Display(elf)
        assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 0
        packet = display.report(status, mode_a=mode, tx_leds=0x02, meters=((0x20, 96), (7, 0)),
                                retired_meter=0xFF, frame_type=frame_type)
        assert packet[29] == 0 and packet[-1] == sum(packet[:-1]) & 0xFF
        assert packet[0xCE:0xD0] == b"\x20\x60"
        assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
        assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4)) == (96, 0)
        display.now_ms += 50
        display.report(status, mode_a=mode, tx_leds=0x02, meters=((0x20, 96), (7, 0)),
                       telemetry=0xA0 | (56 >> 3), frame_type=frame_type)
        assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
        assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4)) == (96, 150)

        # Short carrier breaks between CW elements retain the last real reading.
        display.now_ms += 80
        display.report(0x83)
        assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
        display.now_ms += 1200
        assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 0

    # The transmitting pane can differ from the selected receive pane during split.
    display = Display(elf)
    display.report(0x83, tx_leds=0x20, meters=((0x20, 210), (0x25, 85)), telemetry=0xA0)
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
    assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4)) == (0, 200)
    display.report(0x83, tx_leds=0x20, meters=((0x20, 210), (0x20, 63)), telemetry=0xA0)
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
    assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4)) == (63, 200)

    # RX S-meter, RX SWR telemetry, and a previous MAIN's byte 29 cannot start TX.
    display = Display(elf)
    display.report(0x83, tx_leds=0x11, meters=((7, 210), (7, 63)), telemetry=0xA7, retired_meter=0xFF)
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 0

    # MAIN live PO telemetry (101..126) populates PO even when stock meter is set to SWR,
    # leaves tx_power_deciwatts untouched, and peak-holds through short CW dit spaces (<=250ms).
    display = Display(elf)
    display.cpu.mem_write(0x60425838, struct.pack("<I", 0xE12FFF1E))  # bx lr (stock_select_vfo)
    display.report(0x80, tx_leds=0x00, telemetry=50)  # 5.0W (50 deciwatts in Field mode)
    display.call("radio_get_state", SCRATCH)
    assert struct.unpack_from("<H", display.cpu.mem_read(SCRATCH, 48), 36)[0] == 50
    display.now_ms += 20
    display.report(0x83, tx_leds=0x02, meters=((0x25, 56), (7, 0)), telemetry=101 + 15)
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
    po_live, swr_live = struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4))
    assert po_live == 153 and swr_live == 150
    display.call("radio_get_state", SCRATCH)
    assert struct.unpack_from("<H", display.cpu.mem_read(SCRATCH, 48), 36)[0] == 50
    # Transient 0 PO reading within 250ms (e.g. CW keying space) retains recent peak PO.
    display.now_ms += 100
    display.report(0x83, tx_leds=0x02, meters=((0x25, 56), (7, 0)), telemetry=101)
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
    assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4))[0] == 153
    # Sustained 0 PO beyond 250ms drops cleanly to 0.
    display.now_ms += 300
    display.report(0x83, tx_leds=0x02, meters=((0x25, 56), (7, 0)), telemetry=101)
    assert display.call("radio_get_tx_meter", SCRATCH, SCRATCH + 2) == 1
    assert struct.unpack("<BxH", display.cpu.mem_read(SCRATCH, 4))[0] == 0


def verify_swr_curve_and_stale_reset(elf):
    # Stale high SWR from an earlier TX must be reset by audio_tx_start(), and
    # FXP_TELEM_CH_SWR must use the exact stock breakpoint curve (v5=14 -> 271, not 310).
    display = Display(elf)
    display.cpu.mem_write(0x60425838, struct.pack("<I", 0xE12FFF1E))  # bx lr (stock_select_vfo)
    display.report(0x80, telemetry=0xA0 | 20)  # Stale high SWR (raw 160 -> >5.0)
    display.start_tx()
    display.now_ms += 400
    display.call("fxp_tx_service")
    assert display.call("audio_tx_state") == KEYED  # Stale SWR did not trip fault!
    # Report v5=14 (raw 112 -> real SWR 2.71 <= 3.00 limit); old linear formula gave 310 -> false fault!
    display.report(0x81 | (1 << 2), tx_leds=0x02, telemetry=0xA0 | 14)
    display.call("radio_get_state", SCRATCH)
    swr_x100 = struct.unpack_from("<H", display.cpu.mem_read(SCRATCH, 48), 38)[0]
    assert swr_x100 == 271, f"Expected exact breakpoint SWR 271, got {swr_x100}"
    display.now_ms += 400
    display.call("fxp_tx_service")
    assert display.call("audio_tx_state") == KEYED
    # True SWR > 3.00 (v5=17 -> raw 136 -> ~3.72) sustained >= 300ms still trips FAULT.
    display.report(0x81 | (1 << 2), tx_leds=0x02, telemetry=0xA0 | 17)
    display.call("fxp_tx_service")
    display.now_ms += 310
    display.call("fxp_tx_service")
    assert display.call("audio_tx_state") == FAULT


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
    assert display.send_cat("FA007040000;") == 0
    assert display.sent[0][1] == TX_STOP
    assert all(p[1] == CAT_REQ for p in display.sent[1:])
    assert _reassemble_cat_cmds(display.sent) == [(1, "FA007040000;")]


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
    verify_radio_mode_and_meters(args.elf)
    verify_stock_shutdown_request(args.elf)
    verify_plugin_rf_meters(args.elf)
    verify_swr_curve_and_stale_reset(args.elf)
    verify_cw_cancel(args.elf)
    verify_cat_rpc(args.elf)
    verify_dma_fault(args.elf)
    verify_dma_fault_before_borrow(args.elf)
    verify_hang(args.elf)
    verify_long_sstv_lease(args.elf)
    print("PASS: RX modes, TX meters, stock shutdown, CAT RPC, TX cancellation, DMA recovery and long SSTV leases")
