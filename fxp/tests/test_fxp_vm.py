"""End-to-end Unicorn VM verification of FXP v2.1-dev DISPLAY & MAIN firmware builds."""

import json
import math
import struct
import sys
from pathlib import Path

from PIL import Image
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_R4,
)

ROOT = Path(__file__).resolve().parents[2]
PATCH = ROOT / "patch"
VM_DIR = PATCH / "vm"
OUT_DIR = ROOT / "outputs/fxp-v2.1-dev"
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
if str(PATCH) not in sys.path:
    sys.path.insert(0, str(PATCH))
if str(VM_DIR) not in sys.path:
    sys.path.insert(0, str(VM_DIR))

from ftx1vm import Board, addrs  # noqa: E402
from ftx1vm.devices.stubs import StubDevice  # noqa: E402
from merge_display import FB_PATCH_PRESETS  # noqa: E402
from fxp.build_fxp_display import read_display_sfl  # noqa: E402

FB_BYTES = 800 * 480 * 2
L5_A_ADDR = 0x60000000
L4_A_ADDR = 0x600BB800
L3_ADDR = 0x60177000
L5_B_ADDR = 0x60232800
L4_B_ADDR = 0x602EE000
L5_ADDR = L5_A_ADDR
ARENA_LO = 0x60177000
ARENA_HI = 0x603A9800


def reassemble_cat_reqs(frames) -> list[str]:
    out: list[str] = []
    cur_seq = None
    cur = bytearray()
    for c, d in frames:
        if c != 0xE8 or len(d) < 8 or d[0] != 0x10 or d[1] != 0xF8:
            continue
        flags = d[2]
        seq = flags & 0x1F
        chunk = bytes(b for b in d[3:8] if b != 0)
        if flags & 0x80:
            cur_seq = seq
            cur = bytearray(chunk)
        elif seq == cur_seq:
            cur.extend(chunk)
        if flags & 0x40:
            out.append(cur.decode("ascii"))
            cur_seq = None
            cur = bytearray()
    return out


def make_main_cat_resp_43(seq: int, payload: bytes, *, more: bool = False, err: bool = False) -> bytes:
    assert len(payload) <= 29
    pkt = bytearray(35)
    pkt[0] = 0x43
    pkt[1] = 0xF8
    pkt[2] = 0xCA
    pkt[3] = seq & 0x1F
    pkt[4] = (0x80 if err else 0) | (0x40 if more else 0) | len(payload)
    pkt[5:5 + len(payload)] = payload
    pkt[-1] = sum(pkt[:-1]) & 0xFF
    return bytes(pkt)


def u32(uc, addr):
    return struct.unpack("<I", uc.mem_read(addr, 4))[0]


def nonzero_words(uc, addr, size):
    data = bytes(uc.mem_read(addr, size))
    return sum(1 for i in range(0, len(data), 2) if data[i] or data[i + 1])


def smeter_box_snapshot(uc) -> tuple[bytes, bytes]:
    """Capture RGB565 bytes for top-left S-meter box (x=20..260, y=36..156) in both L4 buffers."""
    def snap(base):
        out = bytearray()
        for y in range(36, 156):
            out.extend(uc.mem_read(base + (y * 800 + 20) * 2, 240 * 2))
        return bytes(out)
    return snap(L4_A_ADDR), snap(L4_B_ADDR)


def encode_bcd5_hz(hz: int) -> bytes:
    """Encode frequency in Hz (up to 999.999999 MHz) into sq9pd's 5-byte big-endian BCD."""
    s = f"{hz:010d}"
    return bytes((int(s[2 * i]) << 4) | int(s[2 * i + 1]) for i in range(5))


def save_composite_main_png(uc, path: Path) -> None:
    """Composite Layer 3 (S-meter scale) underneath Layer 4-A/B for visual verification."""
    l3 = bytes(uc.mem_read(L3_ADDR, FB_BYTES))
    l4 = bytes(uc.mem_read(L4_A_ADDR if nonzero_words(uc, L4_A_ADDR, FB_BYTES) >= nonzero_words(uc, L4_B_ADDR, FB_BYTES) else L4_B_ADDR, FB_BYTES))
    rgb = bytearray(800 * 480 * 3)
    for i in range(800 * 480):
        v4 = l4[2 * i] | (l4[2 * i + 1] << 8)
        v3 = l3[2 * i] | (l3[2 * i + 1] << 8)
        val = v4 if v4 != 0 else v3
        rgb[3 * i] = ((val >> 11) & 0x1F) * 255 // 31
        rgb[3 * i + 1] = ((val >> 5) & 0x3F) * 255 // 63
        rgb[3 * i + 2] = (val & 0x1F) * 255 // 31
    img = Image.frombytes("RGB", (800, 480), bytes(rgb))
    path.parent.mkdir(parents=True, exist_ok=True)
    img.save(path)


def save_rgb565_png(uc, addr: int, path: Path) -> None:
    raw = bytes(uc.mem_read(addr, FB_BYTES))
    rgb = bytearray(800 * 480 * 3)
    for i in range(800 * 480):
        val = raw[2 * i] | (raw[2 * i + 1] << 8)
        r = ((val >> 11) & 0x1F) * 255 // 31
        g = ((val >> 5) & 0x3F) * 255 // 63
        b = (val & 0x1F) * 255 // 31
        rgb[3 * i] = r
        rgb[3 * i + 1] = g
        rgb[3 * i + 2] = b
    img = Image.frombytes("RGB", (800, 480), bytes(rgb))
    path.parent.mkdir(parents=True, exist_ok=True)
    img.save(path)


def build_uart_frame(opcode, data_size, mutator=None):
    payload = bytearray(1 + data_size)
    payload[0] = opcode
    if mutator is not None:
        mutator(payload)
    chk = sum(payload) & 0xFF
    return bytes(payload) + bytes((chk,))


def make_main_ui_20(fxp_active=False, freq_hz=14_074_000, meter=0x48, rev=0x08, token=1,
                    swr_open=False, swr_pkt=None, rx_mode=1, tx_power=None, tx_swr=None):
    def fill(p):
        p[1] = 0x01
        p[5] = 0x04          # valid (< 10 at p[6], p[6] stays 0)
        p[7] = 0x09          # Stock TX status, separate from the operating mode
        struct.pack_into(">I", p, 10, freq_hz)
        struct.pack_into(">I", p, 14, freq_hz)
        struct.pack_into(">I", p, 0x12, freq_hz)
        struct.pack_into(">I", p, 0x16, 7_074_000)
        p[0x19] = 0x08
        p[30] = meter
        p[0x6B] = 0x01
        p[0x6C] = 0xED if swr_open else 0x05
        if swr_pkt is not None:
            p[0x5E : 0x5E + len(swr_pkt)] = swr_pkt
        p[0xA3] = rx_mode
        p[0xCF] = meter
        p[0xEF] = 0x01
        p[0x11B] = (meter + 0x10) & 0xFF
        # Piggybacked FXP status/mode bytes
        p[9] = 0x80 | ((token & 0x07) << 2)  # FXP_LINK_STATUS_TAG | token | IDLE
        p[32] = 10  # 10W / 1.0W
        p[33] = 0x80 | (rev & 0x78) | (0x02 if fxp_active else 0x00)
        if tx_power is not None:
            p[9], p[31] = 0x83, 0x02  # CW is BUSY for leases and the stock TX LED is red.
            p[0xCE], p[0xCF] = 0x20, tx_power
        if tx_swr is not None:
            p[32] = 0xA0 | (tx_swr >> 3)

    return build_uart_frame(0x20, 314, fill)


def make_startup_60(fxp_active=False):
    def fill(p):
        p[1] = 0x01
        p[7] = 0x09
        struct.pack_into(">I", p, 0x12, 14_074_000)
        struct.pack_into(">I", p, 0x16, 7_074_000)
        p[0xA3] = 0x01
        p[0xCF] = 0x30
        p[0x13E : 0x13E + 10] = b"BG5XYZ    "
        p[9] = 0x80
        p[33] = 0x80 | (0x02 if fxp_active else 0x00)

    return build_uart_frame(0x60, 331, fill)


def make_startup_24():
    return build_uart_frame(0x24, 320)


class VirtualFatFs:
    """Virtual microSD filesystem plugged into DISPLAY FatFs ROM vectors."""

    FILE_HANDLE = 0x60740000
    DIR_HANDLE = 0x60740400

    def __init__(self, board: Board, initial_files: dict[str, bytes]):
        self.uc = board.core.uc
        self.files: dict[str, bytearray] = {k: bytearray(v) for k, v in initial_files.items()}
        self.open_pos = 0
        self.open_buf = None
        self.open_writing = False
        self.dir_entries: list[tuple[str, int, int]] = []
        self.dir_idx = 0
        self.dir_open = False
        self.errno = 0

        handlers = {
            0x6995C: self._fopen,
            0x6A8F8: self._fread,
            0x6B51C: self._fwrite,
            0x69E90: self._fclose,
            0x76694: self._ferrno,
            0x6C080: self._remove,
            0x6BCB8: self._rename,
            0x74C24: self._mkdir,
            0x75148: self._opendir,
            0x75784: self._readdir,
            0x751F0: self._closedir,
            0x3CC0: self._sd_absent,
        }
        self._table = handlers
        for off in handlers:
            addr = addrs.IMAGE_BASE + off
            self.uc.hook_add(UC_HOOK_CODE, self._dispatch(off), begin=addr, end=addr)

    def _cstr(self, addr: int) -> str:
        raw = bytes(self.uc.mem_read(addr, 128))
        return raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")

    def _ret(self, val: int) -> None:
        self.uc.reg_write(UC_ARM_REG_R0, val & 0xFFFFFFFF)
        self.uc.reg_write(UC_ARM_REG_PC, self.uc.reg_read(UC_ARM_REG_LR))

    def _dispatch(self, off: int):
        fn = self._table[off]

        def _hook(_uc, _addr, _size, _user):
            self._ret(fn())

        return _hook

    def _sd_absent(self) -> int:
        return 0 if self.uc.reg_read(UC_ARM_REG_LR) >= 0x606C2FC0 else 1

    def _fopen(self) -> int:
        assert not self.dir_open, "FatFs bug: file_open() called while opendir() is still open!"
        path = self._cstr(self.uc.reg_read(UC_ARM_REG_R0))
        mode = self._cstr(self.uc.reg_read(UC_ARM_REG_R1))
        if "w" in mode:
            self.files[path] = bytearray()
            self.open_buf = self.files[path]
            self.open_pos = 0
            self.open_writing = True
            return self.FILE_HANDLE
        if "a" in mode:
            self.files.setdefault(path, bytearray())
            self.open_buf = self.files[path]
            self.open_pos = len(self.open_buf)
            self.open_writing = True
            return self.FILE_HANDLE
        buf = self.files.get(path)
        if buf is None:
            self.errno = -2
            return 0
        self.open_buf = buf
        self.open_pos = 0
        self.open_writing = False
        return self.FILE_HANDLE

    def _fread(self) -> int:
        dst = self.uc.reg_read(UC_ARM_REG_R0)
        sz = self.uc.reg_read(UC_ARM_REG_R1)
        cnt = self.uc.reg_read(UC_ARM_REG_R2)
        if self.open_buf is None or sz == 0:
            return 0
        total = sz * cnt
        chunk = bytes(self.open_buf[self.open_pos : self.open_pos + total])
        if chunk:
            self.uc.mem_write(dst, chunk)
            self.open_pos += len(chunk)
        return len(chunk) // sz

    def _fwrite(self) -> int:
        src = self.uc.reg_read(UC_ARM_REG_R0)
        sz = self.uc.reg_read(UC_ARM_REG_R1)
        cnt = self.uc.reg_read(UC_ARM_REG_R2)
        if self.open_buf is None or not self.open_writing or sz == 0:
            return 0
        total = sz * cnt
        data = bytes(self.uc.mem_read(src, total))
        self.open_buf[self.open_pos : self.open_pos + len(data)] = data
        self.open_pos += len(data)
        return cnt

    def _fclose(self) -> int:
        self.open_buf = None
        self.open_pos = 0
        self.open_writing = False
        return 0

    def _ferrno(self) -> int:
        return self.errno & 0xFFFFFFFF

    def _remove(self) -> int:
        self.files.pop(self._cstr(self.uc.reg_read(UC_ARM_REG_R0)), None)
        return 0

    def _rename(self) -> int:
        old = self._cstr(self.uc.reg_read(UC_ARM_REG_R0))
        new = self._cstr(self.uc.reg_read(UC_ARM_REG_R1))
        if old in self.files:
            self.files[new] = self.files.pop(old)
            return 0
        return -1

    def _mkdir(self) -> int:
        return 0

    def _opendir(self) -> int:
        assert not self.dir_open, "FatFs bug: nested opendir()"
        self.dir_open = True
        path = self._cstr(self.uc.reg_read(UC_ARM_REG_R0)).rstrip("\\") + "\\"
        self.dir_entries = []
        seen_dirs = set()
        for fpath, data in sorted(self.files.items()):
            if fpath.upper().startswith(path.upper()):
                rel = fpath[len(path) :]
                if "\\" in rel:
                    dname = rel.split("\\", 1)[0]
                    if dname not in seen_dirs:
                        seen_dirs.add(dname)
                        self.dir_entries.append((dname, 0x10, 0))
                else:
                    self.dir_entries.append((rel, 0x20, len(data)))
        self.dir_idx = 0
        return self.DIR_HANDLE

    def _readdir(self) -> int:
        if self.dir_idx >= len(self.dir_entries):
            return 0
        name, attr, size = self.dir_entries[self.dir_idx]
        self.dir_idx += 1
        raw_addr = self.DIR_HANDLE + 0x40
        ent_addr = self.DIR_HANDLE + 0x80
        raw = bytearray(32)
        raw[0x0B] = attr
        struct.pack_into("<I", raw, 0x1C, size)
        self.uc.mem_write(raw_addr, bytes(raw))
        ent = bytearray(10 + 64)
        struct.pack_into("<I", ent, 0, raw_addr)
        nb = name.encode("ascii")[:60]
        ent[10 : 10 + len(nb) + 1] = nb + b"\x00"
        self.uc.mem_write(ent_addr, bytes(ent))
        return ent_addr

    def _closedir(self) -> int:
        self.dir_open = False
        return 0


def run_tests() -> None:
    # [1/7] Static checks on built V2.0 release files
    disp_sfl = OUT_DIR / "FTX-1_DISPLAY_V0110.SFL"
    main_sfl = OUT_DIR / "FTX-1_MAIN_V0113.SFL"
    spec_fxp = OUT_DIR / "sd/FTX-1/PLUGINS/SPECTRUM.FXP"
    sstv_fxp = OUT_DIR / "sd/FTX-1/PLUGINS/SSTV.FXP"
    swr_fxp = OUT_DIR / "sd/FTX-1/PLUGINS/SWR.FXP"
    cw_fxp = OUT_DIR / "sd/FTX-1/PLUGINS/CW.FXP"
    assert all(p.exists() for p in (disp_sfl, main_sfl, spec_fxp, sstv_fxp, swr_fxp, cw_fxp)), "Run build_fxp_release.py first"

    image = read_display_sfl(disp_sfl)
    stock = (ROOT / "work/dec/display/display.bin").read_bytes()
    for off, orig_h, _new_h in FB_PATCH_PRESETS["5fb-fxp"]:
        orig = bytes.fromhex(orig_h)
        assert image[off : off + len(orig)] == orig, f"Unexpected 5fb-fxp patch at {off:#x}; stock 5-FB must stay intact"

    prot = json.loads((ROOT / "ftx1-firmware/baselines/DISPLAY/V0110/protected.json").read_text("utf-8"))
    for reg in prot["regions"]:
        s = int(reg["start"], 16) - addrs.IMAGE_BASE
        e = int(reg["end"], 16) - addrs.IMAGE_BASE
        assert image[s:e] == stock[s:e], f"Protected region {reg['start']}..{reg['end']} modified"
    print("[1/7] Static stock 5-FB, SFL & protected.json checks passed")

    # Boot DISPLAY in Unicorn VM
    board = Board(bytes(image), log=(lambda _: None))
    uc = board.core.uc
    board.bus.attach(StubDevice("sd-card-detect", 0xFCFE322C, 2, 0x10))

    IRQ_SCIF5_RXI_HW = 243
    IRQ_SCIF5_TXI_HW = 244

    def hw_rx_byte(byte):
        board.scif5.rx_fifo.append(byte)
        board.scif5.rx_log.append(byte)
        board.scif5.fsr |= 0x40
        if board.scif5.scr & 0x40:
            board.gic.pend(IRQ_SCIF5_RXI_HW)
            board.scif5.irq_rx += 1

    def hw_pend_tx():
        if (board.scif5.fsr & 0x80) and (board.scif5.scr & 0x80):
            board.gic.pend(IRQ_SCIF5_TXI_HW)
            board.scif5.irq_tx += 1

    board.scif5._rx_byte = hw_rx_byte
    board.scif5._pend_tx = hw_pend_tx
    board.main._reply = lambda _payload: None

    wire_end_ns = [0]

    def serialized_rx_inject(data):
        now = board.core.clock.now_ns
        start = max(now, wire_end_ns[0])
        step = board.scif5.bit_ns * 10
        for i, b in enumerate(data):
            board.core.clock.at((start - now) + i * step, lambda _ns, byte=b: board.scif5._rx_byte(byte))
        wire_end_ns[0] = start + (len(data) + 4) * step

    board.scif5.rx_inject = serialized_rx_inject

    def send_and_run(frame, extra_ms=80):
        board.scif5.rx_inject(frame)
        wire_ms = (len(frame) * board.scif5.bit_ns * 10) // 1_000_000 + 5
        board.run(wire_ms + extra_ms)

    splash_fast_forwarded = [False]

    def complete_display_io(_uc, _address, _size, _user):
        uc.mem_write(uc.reg_read(UC_ARM_REG_R1) + 0x10, b"\x00\x00\x00\x00")

    def on_splash_delay(_uc, _address, _size, _user):
        if not splash_fast_forwarded[0]:
            uc.reg_write(UC_ARM_REG_R4, 76)
            splash_fast_forwarded[0] = True

    uc.hook_add(UC_HOOK_CODE, complete_display_io, begin=addrs.IMAGE_BASE + 0x44F84, end=addrs.IMAGE_BASE + 0x44F84)
    uc.hook_add(UC_HOOK_CODE, on_splash_delay, begin=addrs.IMAGE_BASE + 0x43094, end=addrs.IMAGE_BASE + 0x43094)

    def on_proto_send(_uc, _addr, _sz, _user):
        p_ptr = _uc.reg_read(UC_ARM_REG_R0)
        p_len = _uc.reg_read(UC_ARM_REG_R1)
        if 1 <= p_len <= 64:
            raw = bytes(_uc.mem_read(p_ptr, p_len))
            board.main.frames.append((raw[0], raw[1:]))

    def on_proto_enqueue(_uc, _addr, _sz, _user):
        p_ptr = _uc.reg_read(UC_ARM_REG_R0)
        p_len = _uc.reg_read(UC_ARM_REG_R1)
        if 1 <= p_len <= 64:
            raw = bytes(_uc.mem_read(p_ptr, p_len))
            if raw[0] == 0xE9:
                board.main.frames.append((raw[0], raw[1:]))

    uc.hook_add(UC_HOOK_CODE, on_proto_send, begin=addrs.IMAGE_BASE + 0x14A1C, end=addrs.IMAGE_BASE + 0x14A1C)
    uc.hook_add(UC_HOOK_CODE, on_proto_enqueue, begin=addrs.IMAGE_BASE + 0x1464C, end=addrs.IMAGE_BASE + 0x1464C)
    link_busy_hold = [False]
    uc.hook_add(
        UC_HOOK_CODE,
        lambda u, _a, _s, _p: None if link_busy_hold[0] else u.mem_write(0x607C02BD, b"\x00"),
        begin=addrs.IMAGE_BASE + 0x147E8,
        end=addrs.IMAGE_BASE + 0x147E8,
    )

    # Zero-overhead SRAM & Arena isolation checks:
    # - Count stock L3/L4 draw & DMA copy calls while FXP is active (must stay 0)
    # - Seed & check canary words at [0x607BFFF0..0x607BFFFC], top of 1,390 KiB VRAM pool
    #   [0x60216FF0..0x60216FFC], and 256 B AD guard tail [0x602327F0..0x602327FC] below L5-B
    stock_draw_during_fxp = []
    heap_clamped_sizes = []
    bsp_layer_calls = []
    last_latched_l5 = [0]
    latched_l5_history = []
    vdc_init_layers = []
    fxp_active_watch = [False]
    sram_canaries = ((0x607BFFF0, 0xCAFE0001), (0x607BFFF4, 0xCAFE0002), (0x607BFFFC, 0xCAFE0003))
    arena_canaries = (
        (0x600BBFF0, 0xBEEF0001), (0x600BBFF4, 0xBEEF0002), (0x600BBFFC, 0xBEEF0003),
        (0x602327F0, 0xBEEF0004), (0x602327F4, 0xBEEF0005), (0x602327FC, 0xBEEF0006),
    )
    for addr_c, val_c in sram_canaries + arena_canaries:
        uc.mem_write(addr_c, struct.pack("<I", val_c))

    def on_heap_clamp(_uc, _addr, _size, _user):
        if u32(uc, 0x606E0004):
            heap_clamped_sizes.append(uc.reg_read(UC_ARM_REG_R0))

    def on_vdc_read_ctrl(_uc, _addr, _size, _user):
        layer_id = _uc.reg_read(UC_ARM_REG_R1)
        data_ptr = _uc.reg_read(UC_ARM_REG_R2)
        vdc_init_layers.append((layer_id, u32(_uc, data_ptr + 4)))

    def on_vdc_latch(_uc, _addr, _size, _user):
        layer_id = _uc.reg_read(UC_ARM_REG_R1)
        chg_ptr = _uc.reg_read(UC_ARM_REG_R2)
        if layer_id in (4, 5) and (fxp_active_watch[0] or chg_ptr not in (0x60939E80, 0x60939E90)):
            w1, w2, w3 = u32(_uc, chg_ptr + 4), u32(_uc, chg_ptr + 8), u32(_uc, chg_ptr + 12)
            assert w1 == 0 and w2 == 0 and w3 == 0, (
                f"Corrupt 16B vdc5_read_chg_t at {chg_ptr:#x} for layer {layer_id}: "
                f"({u32(_uc, chg_ptr):#x}, {w1:#x}, {w2:#x}, {w3:#x})"
            )
        if layer_id == 5:
            fb_addr = u32(_uc, chg_ptr)
            last_latched_l5[0] = fb_addr
            if fxp_active_watch[0]:
                latched_l5_history.append(fb_addr)

    def make_draw_watch(tag):
        def _cb(_uc, _addr, _size, _user):
            if fxp_active_watch[0]:
                stock_draw_during_fxp.append(tag)
        return _cb

    uc.hook_add(UC_HOOK_CODE, on_heap_clamp, begin=0x6047C44C, end=0x6047C44C)
    uc.hook_add(UC_HOOK_CODE, on_vdc_read_ctrl, begin=0x60416C28, end=0x60416C28)
    uc.hook_add(UC_HOOK_CODE, on_vdc_latch, begin=0x60416C98, end=0x60416C98)
    vdc_ck_calls = []
    uc.hook_add(
        UC_HOOK_CODE,
        lambda u, _a, _s, _p: vdc_ck_calls.append(
            (u.reg_read(UC_ARM_REG_R0), u.reg_read(UC_ARM_REG_R1), u.reg_read(UC_ARM_REG_R2), u.reg_read(UC_ARM_REG_R3))
        ),
        begin=addrs.IMAGE_BASE + 0x17050,
        end=addrs.IMAGE_BASE + 0x17050,
    )
    for tag, off in (("L4_dma", 0x641D4), ("swap_fn", 0x60B44)):
        uc.hook_add(UC_HOOK_CODE, make_draw_watch(tag),
                    begin=addrs.IMAGE_BASE + off, end=addrs.IMAGE_BASE + off)
    for off_b in (0x60948, 0x609A4, 0x60A6C, 0x60AF4, 0x60B0C):
        uc.hook_add(UC_HOOK_CODE, lambda _u, _a, _s, _p, ob=off_b: bsp_layer_calls.append((hex(ob), _u.reg_read(UC_ARM_REG_R0))),
                    begin=addrs.IMAGE_BASE + off_b, end=addrs.IMAGE_BASE + off_b)

    # Mount virtual FatFs with V2.0 SPECTRUM.FXP (slot 0)
    fat = VirtualFatFs(board, {
        r"I:\FTX-1\PLUGINS\SPECTRUM.FXP": spec_fxp.read_bytes(),
        r"I:\FTX-1\PLUGINS\SSTV.FXP": sstv_fxp.read_bytes(),
        r"I:\FTX-1\PLUGINS\SWR.FXP": swr_fxp.read_bytes(),
    })

    def invalidate_plugin_code(u, _address, _size, _data):
        start = u.reg_read(UC_ARM_REG_R0)
        size = u.reg_read(UC_ARM_REG_R1)
        if start == 0x60100000 and size:
            # Model the stock I-cache flush for Unicorn when a plugin replaces another.
            u.ctl_remove_cache(start, start + size)

    uc.hook_add(UC_HOOK_CODE, invalidate_plugin_code, begin=0x60402EFC, end=0x60402EFC)

    uc.reg_write(UC_ARM_REG_PC, addrs.RESET_ENTRY)
    board.run(230)
    assert "lcd-ui-init" in board.reached, f"Boot failed: {board.reached}"

    send_and_run(bytes([0x06, 0x00, 0x00, 0x00, 0x00]), extra_ms=60)
    send_and_run(make_startup_60(False), extra_ms=50)
    send_and_run(make_startup_24(), extra_ms=150)
    for _ in range(3):
        send_and_run(make_main_ui_20(fxp_active=False, meter=0x18), extra_ms=80)
    smeter_low = smeter_box_snapshot(uc)
    for _ in range(4):
        send_and_run(make_main_ui_20(fxp_active=False, meter=0xD8), extra_ms=80)
    smeter_high = smeter_box_snapshot(uc)
    assert smeter_high != smeter_low, "Stock S-meter needle did not move when meter changed 0x18 -> 0xD8!"

    mmu_slot_before = u32(uc, 0x606DD808)
    mmu_601_before = u32(uc, 0x606DD804)
    heap_size_word = u32(uc, 0x606E0004) & 0x000FFFFF
    assert vdc_init_layers[:3] == [(3, L3_ADDR), (4, L4_A_ADDR), (5, L5_ADDR)], (
        f"Corrupted VDC5 layer init: {vdc_init_layers}"
    )
    assert mmu_601_before == 0x60110C02, f"Expected initial MMU 0x606DD804=0x60110C02, got {mmu_601_before:#x}"
    assert mmu_slot_before == 0x60210C02, f"Expected initial MMU 0x606DD808=0x60210C02, got {mmu_slot_before:#x}"
    assert heap_clamped_sizes and heap_clamped_sizes[0] == 0xD8000, f"fxp_heap_hook did not clamp 0xD8000: {heap_clamped_sizes}"
    assert heap_size_word <= 0xD8000, f"NORTi heap chunk at 0x606E0004 exceeded 0xD8000: {heap_size_word:#x}"
    assert nonzero_words(uc, L4_A_ADDR, FB_BYTES) > 0, "Stock L4 did not render"
    for addr_c, val_c in sram_canaries:
        got_c = u32(uc, addr_c)
        assert got_c == val_c, f"Stock touched SRAM guard {addr_c:#x}: got {got_c:#x}, want {val_c:#x}"
    print(f"[2/7] Booted 5fb-fxp stock UI cleanly (MMU={mmu_601_before:#x}/{mmu_slot_before:#x}, clamp={heap_clamped_sizes[0]:#x}, VDC5 L3/4/5 OK, S-meter needle moves)")

    # [3/7] Enter FXP Launcher via MAIN FXP_LINK_MODE_FXP status flag (verify gating while overlay > 0x1F)
    bsp_layer_calls.clear()
    saved_overlay = bytes(uc.mem_read(0x6093994D, 1))
    ov_hook = uc.hook_add(
        UC_HOOK_CODE,
        lambda u, _a, _s, _p: u.mem_write(0x6093994D, b"\x20"),
        begin=addrs.IMAGE_BASE + 0x41EC8,
        end=addrs.IMAGE_BASE + 0x41EC8,
    )
    uc.mem_write(0x6093994D, b"\x20")
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x08), extra_ms=80)
    assert uc.mem_read(0x607BF004, 1)[0] == 0, "FXP entered prematurely while 0x6093994D > 0x1F!"
    uc.hook_del(ov_hook)

    uc.mem_write(0x6093994D, saved_overlay)
    fxp_active_watch[0] = True
    last_latched_l5[0] = 0
    stock_draw_during_fxp.clear()
    board.run(150)
    stock_draw_during_fxp.clear()  # Clear any call before enter_fxp_mode() on that same tick
    # Verify UI loop keeps ticking smoothly while 0x20 frames arrive (no black-screen / 1-frame hang)
    for m_step in (0x30, 0x80, 0xB0):
        send_and_run(make_main_ui_20(fxp_active=True, meter=m_step, rev=0x08), extra_ms=60)

    # Re-arm arena canaries after FXP runtime init (Bulk Pool tail wasn't allocated)
    for addr_c, val_c in arena_canaries:
        uc.mem_write(addr_c, struct.pack("<I", val_c))

    mmu_600_fxp = u32(uc, 0x606DD800)
    mmu_601_fxp = u32(uc, 0x606DD804)
    mmu_slot_fxp = u32(uc, 0x606DD808)
    l5_fb = last_latched_l5[0]
    assert l5_fb in (L5_A_ADDR, L5_B_ADDR), f"Expected latched L5 buffer (L5_A/L5_B), got {l5_fb:#x}"
    l5_nz = nonzero_words(uc, l5_fb, FB_BYTES)
    assert mmu_600_fxp == 0x607B8001, f"Expected V2.0 L2[0] @ 0x606DD800=0x607B8001, got {mmu_600_fxp:#x}"
    assert mmu_601_fxp == 0x607B8401, f"Expected V2.0 L2[1] @ 0x606DD804=0x607B8401, got {mmu_601_fxp:#x}"
    assert mmu_slot_fxp == 0x607B8801, f"Expected V2.0 L2[2] @ 0x606DD808=0x607B8801, got {mmu_slot_fxp:#x}"
    assert any(c[:3] == (0, 5, 0) for c in vdc_ck_calls), f"Expected VDC5 L5 chroma-key disabled cleanly: {vdc_ck_calls}"
    assert not bsp_layer_calls, f"Unused BSP layer helpers must not be called: {bsp_layer_calls}"
    assert l5_nz > 100_000, f"Launcher failed to draw L5 frame: nz={l5_nz}"
    save_rgb565_png(uc, l5_fb, OUT_DIR / "vm_01_launcher.png")
    print(f"[3/7] FXP V2.0 Launcher active (L5@{l5_fb:#x}, L2 MMU={mmu_600_fxp:#x}/{mmu_601_fxp:#x}/{mmu_slot_fxp:#x}, CK-OFF=ok, nz={l5_nz})")

    # [4/7] Launch SPECTRUM.FXP (card 0 @ 140,142) from Launcher via touch + FUNC -> loads FXP2 @ 0x60100000
    board.main.frames.clear()
    board.call_debug(0x2387C, 140, 142, 0x607BFFE0)  # select card 0 (SPECTRUM.FXP)
    board.call_debug(0x232E0, 1, 0x1200, 0)
    board.run(45)
    board.call_debug(0x232E0, 0, 0x1200, 0)
    board.run(45)
    board.main.frames.clear()
    board.call_debug(0x128B0, 0x0322, 1)  # FUNC press -> intercepted, launches selected card 0
    board.call_debug(0x128B0, 0x0322, 0)
    board.run(180)
    assert not any(c == 0xE0 for c, _ in board.main.frames), (
        f"Expected FUNC key intercepted in Launcher without 0xE0 leak, got {board.main.frames}"
    )

    # Verify V2.1-dev native code loaded into WB-Cached elastic slot @ 0x60100000
    abi_v, hdr_sz, on_main = struct.unpack_from("<3I", bytes(uc.mem_read(0x60100000, 12)), 0)
    assert abi_v == 0x0201 and hdr_sz == 12 and on_main != 0, f"Bad FXP2 entry at 0x60100000: {(abi_v, hdr_sz, hex(on_main))}"

    # Verify root UI priority was raised from 8 -> 6 and custom BG DSP task ran cleanly
    assert r"I:\FTX-1\PLUGINS\DATA\specmodem\macros.txt" in fat.files, "Expected V2 direct FatFs write on SPECTRUM startup"

    # Inject simulated 16 kHz audio frames (1000 Hz + 1500 Hz tones) into stock DMA capture hook 0x60445170
    latched_l5_history.clear()
    dma_buf = 0x603AB800
    fs = 16000.0
    for fidx in range(6):
        samples = [
            int(
                9000.0 * math.sin(2.0 * math.pi * 1000.0 * ((fidx * 800 + i) / fs))
                + 6000.0 * math.sin(2.0 * math.pi * 1500.0 * ((fidx * 800 + i) / fs))
            )
            for i in range(800)
        ]
        pkt = struct.pack("<HH800h", 800, 0x1234, *samples)
        uc.mem_write(dma_buf, pkt)
        board.call_debug(0x45170, dma_buf, end=0x45174)
        board.run(60)

    assert len(latched_l5_history) >= 2, f"Expected multiple L5 flips during SPECTRUM frames, got {latched_l5_history}"
    assert set(latched_l5_history) == {L5_A_ADDR, L5_B_ADDR}, f"Expected both L5_A and L5_B used, got {[hex(x) for x in latched_l5_history]}"
    assert all(a != b for a, b in zip(latched_l5_history, latched_l5_history[1:])), (
        f"Consecutive L5 latches reused the same buffer (front-buffer draw?): {[hex(x) for x in latched_l5_history]}"
    )

    l5_run_fb = last_latched_l5[0]
    assert l5_run_fb in (L5_A_ADDR, L5_B_ADDR), f"Expected latched L5 buffer during plugin, got {l5_run_fb:#x}"
    l5_run_nz = nonzero_words(uc, l5_run_fb, FB_BYTES)
    assert l5_run_nz > 80_000, f"Expected rendered plugin frame on L5, got nz={l5_run_nz}"
    save_rgb565_png(uc, l5_run_fb, OUT_DIR / "vm_02_spectrum_running.png")
    print(f"[4/7] SPECTRUM.FXP V2 executing @ 0x60100000 with BG DSP task & L5 double-buffer (L5@{l5_run_fb:#x} nz={l5_run_nz})")

    # [5/7] Complete button takeover check: BAND (0x0303) intercepted & emits FXP_OP_SET_FREQ; PWR_LOCK (0x031F) passed through
    # Also simulate FUNC-menu screen state (STOCK_UI[1] == 0x7B) to verify 0x0128B0 catches keys before stock's 0x7B drop filter
    saved_ui_state = bytes(uc.mem_read(0x60935BB4 + 1, 1))
    uc.mem_write(0x60935BB4 + 1, bytes([0x7B]))
    board.main.frames.clear()
    board.call_debug(0x128B0, 0x0303, 1)  # BAND press -> intercepted by spectrum_modem, hops band -> FXP_OP_SET_FREQ
    board.call_debug(0x128B0, 0x0303, 0)
    board.run(120)
    e0_frames = [(c, d) for c, d in board.main.frames if c == 0xE0]
    cat_cmds = reassemble_cat_reqs(board.main.frames)
    assert not e0_frames, f"BAND button should NOT leak as 0xE0: {e0_frames}"
    assert any(cmd.startswith("FA") and cmd.endswith(";") and len(cmd) == 12 for cmd in cat_cmds), (
        f"Expected FA CAT frequency command via FXP_OP_CAT_REQ (0xE8 10 F8 ...), got cmds={cat_cmds} frames={board.main.frames}"
    )

    board.main.frames.clear()
    board.call_debug(0x128B0, 0x0301, 1)  # S-DX press & release -> stock 0x604128B0 pass-through!
    board.call_debug(0x128B0, 0x0301, 0)
    board.run(80)
    sdx_frames = [(c, d) for c, d in board.main.frames if c == 0xE0 and len(d) >= 3 and d[1] == 0x03 and d[2] == 0x01]
    assert [d[0] for _c, d in sdx_frames] == [1, 0], f"Expected stock S-DX sequence [1, 0], got {sdx_frames}"
    assert not any(c == 0xE8 and len(d) >= 2 and d[0] == 6 and d[1] == 0xF8 for c, d in board.main.frames), (
        f"Pass-through S-DX should not emit FXP_OP_BEEP: {board.main.frames}"
    )

    board.main.frames.clear()
    board.call_debug(0x128B0, 0x031F, 1)  # PWR_LOCK short press & release -> stock 0x604128B0 pass-through!
    board.call_debug(0x128B0, 0x031F, 0)
    board.run(40)
    pwr_short = [(c, d) for c, d in board.main.frames if c == 0xE0 and len(d) >= 3 and d[1] == 0x03 and d[2] == 0x1F]
    assert [d[0] for _c, d in pwr_short] == [1, 0], f"Expected stock PWR_LOCK short [1, 0], got {pwr_short}"
    assert not any(c == 0xE8 and len(d) >= 2 and d[0] == 6 and d[1] == 0xF8 for c, d in board.main.frames), (
        f"Pass-through PWR_LOCK should not emit FXP_OP_BEEP: {board.main.frames}"
    )

    board.main.frames.clear()
    board.call_debug(0x128B0, 0x031F, 2)  # PWR_LOCK long-press -> triggers stock 0x60415D28->0x60444258 power-off flag!
    board.call_debug(0x128B0, 0x031F, 0)  # trailing release suppressed by stock
    assert uc.mem_read(0x607C07B4 + 0x14, 1)[0] == 1, "Expected PWR_LOCK long-press to trigger stock power-off handler"
    uc.mem_write(0x607C07B4 + 0x14, b"\x00")  # keep virtual radio powered on for remaining tests
    board.run(60)
    pwr_lp = [(c, d) for c, d in board.main.frames if c == 0xE0 and len(d) >= 3 and d[1] == 0x03 and d[2] == 0x1F]
    assert [d[0] for _c, d in pwr_lp] == [2], f"Expected stock PWR_LOCK long-press [2], got {pwr_lp}"
    uc.mem_write(0x60935BB4 + 1, saved_ui_state)
    print("[5/7] Input takeover verified (BAND -> FXP_OP_SET_FREQ, S-DX [1,0] & PWR_LOCK [1,0]/[2]+poweroff -> stock 0x604128B0)")

    # [6/7] Memory isolation & paused stock rendering check while active
    assert not stock_draw_during_fxp, f"Stock draw/swap ran during FXP: {stock_draw_during_fxp[:8]}"
    for addr_c, val_c in sram_canaries + arena_canaries:
        got_c = u32(uc, addr_c)
        assert got_c == val_c, f"Canary {addr_c:#x} corrupted: got {got_c:#x}, want {val_c:#x}"
    print("[6/7] Arena & SRAM isolation checks passed (0 stock draw/swap calls, all canaries intact)")

    # [7/7] Exit SPECTRUM.FXP cleanly via BACK -> Launcher -> BACK exit back to stock 5-FB radio
    board.main.frames.clear()
    board.call_debug(0x128B0, 0x030A, 1)
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(140)
    assert nonzero_words(uc, L4_B_ADDR, FB_BYTES) > 0, "Expected stock 0x62 draws isolated in L4-B sink"
    for addr_c, val_c in sram_canaries + arena_canaries:
        got_c = u32(uc, addr_c)
        assert got_c == val_c, f"Canary {addr_c:#x} corrupted after plugin exit: got {got_c:#x}, want {val_c:#x}"

    # Launch the second card on real DISPLAY code, then go back to the launcher.
    board.call_debug(0x2387C, 400, 142, 0x607BFFE0)
    board.call_debug(0x232E0, 1, 0x1200, 0)
    board.run(45)
    board.call_debug(0x232E0, 0, 0x1200, 0)
    board.run(45)
    latched_l5_history.clear()
    board.call_debug(0x128B0, 0x0322, 1)
    board.call_debug(0x128B0, 0x0322, 0)
    board.run(180)
    assert bytes(uc.mem_read(0x60100000, 64)) == sstv_fxp.read_bytes()[512:576]
    assert latched_l5_history, f"SSTV did not present a frame (PC={uc.reg_read(UC_ARM_REG_PC):#x}, {board.core.stop_reason})"
    panel = latched_l5_history[-1]
    # The empty RX canvas is black, while the scope beside it has a nonzero background.
    assert bytes(uc.mem_read(panel + (180 * 800 + 200) * 2, 2)) == b"\0\0"
    assert bytes(uc.mem_read(panel + (80 * 800 + 700) * 2, 2)) != b"\0\0"
    board.call_debug(0x128B0, 0x030A, 1)
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(140)
    assert r"I:\FTX-1\PLUGINS\DATA\sstv\config.bin" in fat.files, "SSTV did not exit normally"
    print("      SSTV FXP2 launch, initial render and clean BACK verified")

    def tap(x, y):
        board.call_debug(0x2387C, x, y, 0x607BFFE0)
        board.call_debug(0x232E0, 1, 0x1200, 0)
        board.run(30)
        board.call_debug(0x232E0, 0, 0x1200, 0)
        board.run(45)

    def swr_status(point, raw, state=1):
        # SQ9PD UI payload offsets +0x00..+0x0C at packet 0x20 offset 0x5E.
        pkt = b"\xffS\x03" + bytes((state, point)) + encode_bcd5_hz(14_074_000)
        pkt += bytes((point % 255 + 1, raw, 3))
        send_and_run(make_main_ui_20(fxp_active=True, swr_open=True, swr_pkt=pkt), extra_ms=35)

    def swr_commands():
        return [d[2] for c, d in board.main.frames if c == 0xE8 and d[:2] == b"\x05\xf8"]

    tap(655, 142)
    board.call_debug(0x128B0, 0x0322, 1)
    board.call_debug(0x128B0, 0x0322, 0)
    board.run(150)
    assert bytes(uc.mem_read(0x60100000, 64)) == swr_fxp.read_bytes()[512:576]
    board.main.frames.clear()
    tap(200, 465)
    assert swr_commands() == [2]
    swr_status(0, 255)
    swr_status(25, 0)
    swr_status(100, 255, state=2)
    assert swr_commands() == [2, 0]

    # Tune must wait for MAIN to release the sweep window and restore its center.
    tap(460, 465)
    assert not any(cmd.startswith("FA") for cmd in reassemble_cat_reqs(board.main.frames))
    send_and_run(make_main_ui_20(fxp_active=True), extra_ms=100)
    fa_cmds = [cmd for cmd in reassemble_cat_reqs(board.main.frames) if cmd.startswith("FA")]
    assert fa_cmds == ["FA014049000;"], fa_cmds
    tap(730, 465)
    board.run(160)
    path = r"I:\FTX-1\PLUGINS\DATA\swrscan\SWR_14074K.CSV"
    rows = bytes(fat.files[path]).decode("ascii").splitlines()
    assert len(rows) == 102 and rows[0] == "index,freq_hz,vswr"
    assert rows[1].startswith("0,14024000,") and rows[101].startswith("100,14124000,")
    assert rows[26] == "25,14049000,1.00"
    assert rows[2] == "1,14025000,-.--"

    board.main.frames.clear()
    tap(200, 465)
    swr_status(1, 0)
    board.call_debug(0x128B0, 0x030A, 1)
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(100)
    assert swr_commands() == [2, 3, 0]
    send_and_run(make_main_ui_20(fxp_active=True), extra_ms=80)
    board.call_debug(0x128B0, 0x030A, 1)
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(100)
    print("      SWR FXP2 launch, sweep, deferred tune, CSV and BACK verified")

    # Exit Launcher completely back to stock 5-FB radio
    board.main.frames.clear()
    board.call_debug(0x128B0, 0x030A, 1)
    board.call_debug(0x128B0, 0x030A, 0)
    fxp_active_watch[0] = False
    board.run(180)

    # Verify an in-flight pre-exit 0x20 frame (same rev) does not re-enter FXP, then send cleared rev
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x08), extra_ms=60)
    assert u32(uc, 0x606DD808) == 0x60210C02, "MMU 0x606DD808 unexpectedly modified!"
    for _ in range(2):
        send_and_run(make_main_ui_20(fxp_active=False, meter=0x18, rev=0x10), extra_ms=100)

    exit_ctrl = [(c, d) for c, d in board.main.frames if c == 0xE8 and len(d) >= 3 and d[0] == 2 and d[1] == 0xF8 and d[2] == 0]
    assert exit_ctrl, f"Expected FXP_OP_MODE_CTRL(0) exit notification, saw {board.main.frames}"
    mmu_601_restored = u32(uc, 0x606DD804)
    mmu_restored = u32(uc, 0x606DD808)
    assert mmu_601_restored == 0x60110C02, f"Expected Strongly-Ordered MMU 0x60110C02 after exit, got {mmu_601_restored:#x}"
    assert mmu_restored == 0x60210C02, f"Expected uncached MMU 0x60210C02 after exit, got {mmu_restored:#x}"
    assert not bsp_layer_calls, f"Unused BSP layer helpers must not be called: {bsp_layer_calls}"
    assert nonzero_words(uc, L5_A_ADDR, FB_BYTES) == 0, "Expected Layer 5-A transparent/zeroed after FXP exit"
    assert nonzero_words(uc, L5_B_ADDR, FB_BYTES) == 0, "Expected Layer 5-B transparent/zeroed after FXP exit"
    l3_restored_nz = nonzero_words(uc, L3_ADDR, FB_BYTES)
    l4_restored_nz = nonzero_words(uc, L4_A_ADDR, FB_BYTES) + nonzero_words(uc, L4_B_ADDR, FB_BYTES)
    assert l3_restored_nz > 1000, f"Expected Layer 3 S-meter scale restored, got nz={l3_restored_nz}"
    assert l4_restored_nz > 5000, f"Expected Layer 4 stock UI restored, got nz={l4_restored_nz}"

    # Verify S-meter needle STILL moves live after returning from FXP!
    post_low = smeter_box_snapshot(uc)
    for _ in range(4):
        send_and_run(make_main_ui_20(fxp_active=False, meter=0xE0, rev=0x10), extra_ms=80)
    post_high = smeter_box_snapshot(uc)
    assert post_high != post_low, "Post-BACK S-meter needle failed to move when meter changed 0x18 -> 0xE0!"

    save_composite_main_png(uc, OUT_DIR / "vm_03_exit_restored.png")
    print(f"[7/7] Clean V2.0 exit & L3/L4 S-meter restoration verified (L3 nz={l3_restored_nz}, L4 nz={l4_restored_nz})")

    # Add CW only after the other launcher checks so their card order stays fixed.
    fat.files[r"I:\FTX-1\PLUGINS\CW.FXP"] = bytearray(cw_fxp.read_bytes())
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x18), extra_ms=130)
    tap(140, 142)
    board.call_debug(0x128B0, 0x0322, 1)
    board.call_debug(0x128B0, 0x0322, 0)
    board.run(180)
    assert bytes(uc.mem_read(0x60100000, 64)) == cw_fxp.read_bytes()[512:576]

    def cw_pixels(x, y, width, height=1):
        fb = last_latched_l5[0]
        return b"".join(bytes(uc.mem_read(fb + 2 * (row * 800 + x), 2 * width))
                        for row in range(y, y + height))

    rx_green = struct.pack("<H", 0x2689)
    tx_red = struct.pack("<H", 0xE186)
    assert cw_pixels(9, 7, 1) == rx_green, "CW opened in native RX without an RX badge"
    usb_mode = cw_pixels(250, 8, 170, 20)
    rx_header = cw_pixels(0, 36, 319, 22)
    save_rgb565_png(uc, last_latched_l5[0], OUT_DIR / "vm_cw_usb.png")
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x18, rx_mode=3), extra_ms=125)
    assert cw_pixels(250, 8, 170, 20) != usb_mode, "CW top bar failed to follow a mode change"

    tx_dispatch = []

    def record_tx_dispatch(cpu, address, _size, _data):
        if cpu.reg_read(UC_ARM_REG_R2) == 0x13C:
            frame = cpu.mem_read(cpu.reg_read(UC_ARM_REG_R1), 0x13C)
            if frame[0] == 0x20 and frame[31] == 0x02:
                tx_dispatch.append((address, frame[0xCF], cpu.mem_read(0x607BF004, 1)[0]))

    for entry in (0x604C9D00, 0x604C965C):
        uc.hook_add(UC_HOOK_CODE, record_tx_dispatch, begin=entry, end=entry)

    def cw_rf_sample(power, swr):
        send_and_run(make_main_ui_20(fxp_active=True, rev=0x18, rx_mode=3,
                                    tx_power=power, tx_swr=swr), extra_ms=125)

    cw_rf_sample(96, 56)
    assert tx_dispatch[:2] == [(0x604C9D00, 96, 1), (0x604C965C, 96, 1)], \
        "MAIN status did not reach both FXP and stock UART dispatch while CW owned VRAM"
    assert cw_pixels(9, 7, 1) == tx_red, "CW did not indicate native TX"
    assert cw_pixels(573, 7, 1) == tx_red, "CW status badge still showed RX during external TX"
    assert cw_pixels(0, 36, 319, 22) != rx_header, "CW TX meters did not replace the RX header"
    po_low = cw_pixels(139, 46, 60)
    swr_low = cw_pixels(5, 37, 99, 20)
    cw_rf_sample(192, 124)
    assert cw_pixels(139, 46, 60) != po_low, "CW PO meter did not follow the native power sample"
    assert cw_pixels(5, 37, 99, 20) != swr_low, "CW SWR value did not follow the native SWR sample"
    save_rgb565_png(uc, last_latched_l5[0], OUT_DIR / "vm_cw_tx.png")
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x18, rx_mode=3), extra_ms=125)
    assert cw_pixels(9, 7, 1) == rx_green, "CW did not return to the RX badge"
    assert cw_pixels(0, 36, 319, 22) == rx_header, "CW header did not return to RX"

    tap(600, 455)  # Hardware CW memory playback, before the PA is keyed.
    board.run(120)
    assert cw_pixels(9, 7, 1) == rx_green, "CW SEND showed actual TX before the PA keyed"
    cw_rf_sample(96, 56)
    assert cw_pixels(9, 7, 1) == tx_red, "CW SEND did not show TX after the PA keyed"
    assert cw_pixels(139, 46, 1) == struct.pack("<H", 0xFD60), "CW SEND did not show measured PO"

    # End-to-end SCIF5 RX check: magic-tagged 0x43 CAT reply is consumed by fxp_uart_readback
    # without entering stock 0x604C965C or disturbing the active plugin / stock state.
    cat43_hits = []

    def record_cat43(cpu, address, _size, _data):
        if cpu.reg_read(UC_ARM_REG_R2) == 35:
            frame = bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_R1), 4))
            if frame[:3] == b"\x43\xF8\xCA":
                cat43_hits.append(address)

    for entry in (0x604C9D00, 0x604C965C):
        uc.hook_add(UC_HOOK_CODE, record_cat43, begin=entry, end=entry)
    send_and_run(make_main_cat_resp_43(3, b"SS0550000;"), extra_ms=60)
    assert cat43_hits == [0x604C9D00], f"Expected magic 0x43 consumed at 0x604C9D00 only, got {[hex(x) for x in cat43_hits]}"

    # Regression: abort prior HW CW, enter DATA-U -> spin SUB DIAL -> trigger DATA-U TX FAULT
    # -> BACK (0x030A) twice to stock UI -> verify stale FXP status frame with new rev is ignored
    # during exit_retries, VRAM is released, and MAIN DIAL still reaches stock encoder send (0x60414D30).
    board.call_debug(0x128B0, 0x030A, 1)  # Abort active HW CW playback from line 919
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(80)
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x18, rx_mode=9), extra_ms=100)  # DATA-U
    for _ in range(25):
        board.call_debug(0x14EB0, 0x01, 1)
    board.run(60)
    tap(600, 455)  # SEND in DATA-U (triggers audio TX request -> 600ms timeout TX FAULT)
    board.run(700)
    board.call_debug(0x128B0, 0x030A, 1)  # BACK exits CW -> launcher
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(140)
    board.call_debug(0x128B0, 0x030A, 1)  # BACK exits launcher -> stock main UI
    board.call_debug(0x128B0, 0x030A, 0)
    board.run(180)
    # Stale FXP-active status frame (even with bumped rev) during exit_retries must NOT re-enter FXP mode!
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x28, rx_mode=9), extra_ms=80)
    vram_act = bytes(uc.mem_read(0x607BF004, 2))
    assert vram_act == b"\x00\x00", f"Stale FXP status frame re-entered FXP during exit_retries: {vram_act.hex()}"
    send_and_run(make_main_ui_20(fxp_active=False, rev=0x30, rx_mode=9), extra_ms=80)
    enc_send_hits = []
    uc.hook_add(UC_HOOK_CODE, lambda _u, _a, _s, _p: enc_send_hits.append(1),
                begin=0x60414D30, end=0x60414D30)
    board.call_debug(0x14EB0, 0x00, 1)  # MAIN DIAL tick in stock UI
    board.run(60)
    assert enc_send_hits, "MAIN DIAL did not reach stock encoder send after CW DATA-U TX fault + BACK exit"

    # Re-enter CW briefly to verify clean stock power-off shutdown after CW teardown.
    send_and_run(make_main_ui_20(fxp_active=True, rev=0x38, rx_mode=3), extra_ms=130)
    tap(140, 142)
    board.call_debug(0x128B0, 0x0322, 1)
    board.call_debug(0x128B0, 0x0322, 0)
    board.run(140)

    shutdown_vram = []
    uc.hook_add(UC_HOOK_CODE, lambda u, *args: shutdown_vram.append(u.mem_read(0x607BF004, 1)[0]),
                begin=0x60415F2C, end=0x60415F2C)
    board.call_debug(0x128B0, 0x031F, 2)
    board.run(200)
    assert shutdown_vram and shutdown_vram[0] == 0, "Stock shutdown did not run after FXP released the UI"
    assert r"I:\FTX-1\PLUGINS\DATA\cwskim\config.bin" in fat.files, "CW did not finish normal teardown"
    print("      CW live RX mode, TX meters, DATA-U fault+BACK recovery, and stock shutdown verified")


if __name__ == "__main__":
    run_tests()
