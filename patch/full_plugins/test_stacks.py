"""Exercise plugin stacks on the original DISPLAY allocator and scheduler."""

from pathlib import Path
import struct
import sys

from elftools.elf.elffile import ELFFile
from keystone import KS_ARCH_ARM, KS_MODE_ARM, Ks
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1,
    UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4,
)

from build import BUILD
from images import DISPLAY, decode_display, sfl_codec

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "vm"))
from ftx1vm import Board  # noqa: E402
from ftx1vm.devices.stubs import StubDevice  # noqa: E402


SHIM = 0x61080000
COMMAND, STATUS, PACKET, FILE, BLOCKS = (SHIM + off for off in (0x800, 0x804, 0x900, 0xB00, 0xC00))
CREATED, RUNNING = SHIM + 0x808, SHIM + 0x80C
STOCK_TASK, TCB_TABLE = 0x60415FC8, 0x608BF828
SLOT, SLOT_END = 0x607B8000, 0x607C0000
FILES = ("FT8.BIN", "CW.BIN", "SSTV.BIN")


def run(board_type, card_detect, image):
    # Reuse the stock bootstrap and boot-created tasks. The fixture task
    # substitutes inputs from MAIN and the SD card, not kernel operations.
    assert struct.unpack_from("<I", image, 0xD1428) == (STOCK_TASK,)
    struct.pack_into("<I", image, 0xD1428, SHIM)
    board = board_type(bytes(image), log=lambda _: None)
    board.bus.attach(card_detect("sd-card-detect", 0xFCFE322C, 2, 0x10))
    board.core.map_ram(SHIM, 0x4000, quiet=True)
    cpu = board.core.uc
    cpu.reg_write(UC_ARM_REG_PC, 0x6040002C)
    cpu.cpr_write(15, 0, 1, 1, 2, 3, False, 3 << 10)
    with (BUILD / "ft8_rx.elf").open("rb") as stream:
        elf = ELFFile(stream)
        table = elf.get_section_by_name(".symtab")
        names = ("vector_ft8_ui_worker", "ft8_radio_report_packet", "worker_stack", "watchdog_stack",
                 "workspace", "loaded", "wanted", "unavailable")
        ui, report, worker, watchdog, workspace, loaded, wanted, unavailable = (
            table.get_symbol_by_name(name)[0]["st_value"] for name in names
        )

    def word(address):
        return struct.unpack("<I", board.read_mem(address, 4))[0]

    def store(address, value):
        cpu.mem_write(address, struct.pack("<I", value))

    payloads = {fr"I:\FTX-1\{filename}".encode(): (BUILD / "FTX-1" / filename).read_bytes()
                for filename in FILES}
    active_file = b""

    def sd(uc, address, _size, _data):
        nonlocal active_file
        r0, r1, r2, r3 = (uc.reg_read(reg) for reg in (
            UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
        ))
        if address == 0x6046995C:
            name = bytes(uc.mem_read(r0, 32)).split(b"\0", 1)[0]
            active_file = payloads.get(name, b"")
            result = 0
            if active_file:
                uc.mem_write(FILE + 0x28, struct.pack("<II", 0, len(active_file)))
                result = FILE
        elif address == 0x6046A8F8 and r3 == FILE:
            assert r1 == 1
            pos = word(FILE + 0x28)
            chunk = active_file[pos:pos + r2]
            uc.mem_write(r0, chunk)
            store(FILE + 0x28, pos + len(chunk))
            result = len(chunk)
        elif address == 0x60469E90 and r0 == FILE:
            active_file = b""
            result = 0
        else:
            return
        uc.reg_write(UC_ARM_REG_R0, result)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def lcd_complete(uc, _address, _size, _data):
        uc.mem_write(uc.reg_read(UC_ARM_REG_R1) + 0x10, bytes(4))

    def observe_heap(uc, _address, _size, _data):
        limit = word(0x606E0004)
        if uc.reg_read(UC_ARM_REG_R4) == 0x606E0000 and not heap_sizes:
            heap_sizes.append(limit)

    def observe_stack_free(uc, _address, _size, _data):
        if word(worker) and uc.reg_read(UC_ARM_REG_R0) == word(worker):
            retired_workers.append(word(worker))

    heap_sizes = []
    retired_workers = []
    cpu.hook_add(UC_HOOK_CODE, observe_heap, begin=0x6047C44C, end=0x6047C44C)
    cpu.hook_add(UC_HOOK_CODE, observe_stack_free, begin=0x60476F80, end=0x60476F80)
    cpu.hook_add(UC_HOOK_CODE, lcd_complete, begin=0x60444F84, end=0x60444F84)
    for address in (0x6046995C, 0x6046A8F8, 0x60469E90):
        cpu.hook_add(UC_HOOK_CODE, sd, begin=address, end=address)

    assembler = Ks(KS_ARCH_ARM, KS_MODE_ARM)

    def assemble(address, program):
        code, _ = assembler.asm(program, address, as_bytes=True)
        cpu.mem_write(address, code)

    assemble(SHIM, f"""
        push {{r0,lr}}
        mov r0,#0
        ldr r1,={SHIM + 0x700}
        ldr r2,=0x60478fb0
        blx r2
        ldr r1,={CREATED}
        str r0,[r1]
        pop {{r0,lr}}
        ldr pc,={STOCK_TASK}
    """)
    # A ready stock task can monopolize priority 6 in the boot VM. Keep the
    # input driver above it and sleep between calls so the workers can run.
    cpu.mem_write(SHIM + 0x700, struct.pack("<7I", 2, 0, SHIM + 0x100, 4, 0x1400, SHIM + 0x1800, 0))
    assemble(SHIM + 0x100, f"""
        ldr r4,=0x604797c8
        ldr r5,={COMMAND}
        ldr r6,=0x60476f24
        ldr r7,=0x60476f80
        mov r8,#0
        ldr r9,={BLOCKS}
        mov r0,#30
        blx r4
        ldr r0,={RUNNING}
        mov r1,#1
        str r1,[r0]
    loop:
        ldr r0,[r5]
        cmp r0,#1
        beq selection
        cmp r0,#2
        beq exhaust
        cmp r0,#3
        moveq r10,#0
        beq release
        cmp r0,#4
        subeq r10,r8,#3
        beq release
    update:
        ldr r0,={ui}
        blx r0
        mov r0,#2
        blx r4
        b loop
    selection:
        ldr r0,=0x60935bb4
        mov r1,#0x20
        strb r1,[r0]
        ldr r0,={PACKET}
        movw r1,#0x13c
        ldr r2,={report}
        blx r2
        b handled
    exhaust:
        mov r0,#0x4000
        blx r6
        cmp r0,#0
        beq handled
        str r0,[r9,r8,lsl #2]
        add r8,r8,#1
        b exhaust
    release:
        cmp r8,r10
        beq handled
        sub r8,r8,#1
        ldr r0,[r9,r8,lsl #2]
        blx r7
        b release
    handled:
        str r8,[r5,#4]
        mov r0,#0
        str r0,[r5]
        b update
    """)

    def advance(ms):
        board.run(ms)
        assert not board.core.stop_reason, (board.core.stop_reason, board.regs())

    def settle():
        for _ in range(15):
            advance(100)
            if not word(COMMAND):
                advance(100)
                return
        raise AssertionError(("fixture task did not consume input", board.regs(),
                              word(CREATED), word(worker), word(watchdog),
                              board.read_mem(0x608BFE10, 1).hex(), board.core.invalid_sites,
                              [board.read_mem(word(TCB_TABLE + 4 * i), 0x1C).hex()
                               for i in (60, 61, 62) if word(TCB_TABLE + 4 * i)]))

    def snapshot():
        tasks = []
        for i in range(64):
            tcb = word(TCB_TABLE + 4 * i)
            if tcb:
                fields = board.read_mem(tcb, 0x1c)
                params = word(tcb + 0x18)
                tasks.append((i + 1, fields[4], fields[5], hex(word(params + 8))))
        return tuple(hex(word(address)) for address in (loaded, wanted, workspace, worker, watchdog)), tasks

    def select(mode, ready):
        packet = bytearray(0x13C)
        packet[0], packet[9], packet[33] = 0x20, 0x80, mode
        packet[-1] = sum(packet) & 255
        cpu.mem_write(PACKET, bytes(packet))
        store(COMMAND, 1)
        settle()
        for _ in range(15):
            if ready():
                return
            advance(100)
        raise AssertionError((hex(mode), snapshot()))

    def task_for(block):
        for slot in range(64):
            tcb = word(TCB_TABLE + 4 * slot)
            if tcb and word(tcb + 0x14) == (block + 7) & ~7:
                return tcb
        raise AssertionError(f"Missing NORTi stack {block:#x}")

    def dormant(tcb):
        assert board.read_mem(tcb + 5, 1) == bytes(1)
        assert word(tcb) == word(tcb + 0x14) == word(word(tcb + 0x18) + 0x14) == 0

    def hit(routine, x, y):
        detail = SHIM + 0xD00
        store(detail, 0xABCD)
        event = board.call_debug(routine, x, y, detail, stack=SHIM + 0x3F00)
        return event, word(detail)

    for _ in range(12):
        advance(200)
        if word(RUNNING):
            break
    assert word(RUNNING), (word(CREATED), board.reached, board.regs())
    assert heap_sizes == [0xD8000], (heap_sizes, board.reached, board.regs())
    assert word(worker) == word(watchdog) == 0
    select(0x8A, lambda: word(workspace) and word(worker) and word(watchdog))
    assert word(workspace) and word(worker) and word(watchdog), board.regs()
    worker_block = word(worker)
    worker_tcb, watchdog_tcb = task_for(worker_block), task_for(word(watchdog))
    select(0x94, lambda: word(loaded) & 0xFF == 0x94 and not word(watchdog))
    assert word(loaded) & 0xFF == 0x94 and word(worker) == worker_block
    assert word(watchdog) == word(workspace) == 0
    dormant(watchdog_tcb)
    select(0x9E, lambda: word(loaded) & 0xFF == 0x9E)
    assert word(loaded) & 0xFF == 0x9E and word(worker) == worker_block and word(watchdog) == 0
    assert hit(0x2387C, 66, 450) == (0x1134, 0)
    assert hit(0x2387C, 200, 419) == (0x1135, 0)
    for x in (133, 200, 333, 466, 600, 733):
        assert hit(0x2387C, x, 450) == hit(0xC61E0, x, 450), x
    select(0xA0, lambda: not word(worker))
    assert word(worker) == word(loaded) == 0
    dormant(worker_tcb)
    assert board.read_mem(SLOT, SLOT_END - SLOT) == bytes(SLOT_END - SLOT)

    # Native allocations, rather than a simulated allocator error, exhaust the
    # stock pool. Closing this selection and releasing the held memory permits retry.
    store(COMMAND, 2)
    settle()
    assert word(STATUS) > 0
    select(0xAC, lambda: word(unavailable) == word(wanted))
    assert word(unavailable) == word(wanted) and word(worker) == word(loaded) == 0

    # Make room for the worker but leave too little for the FT8 workspace.
    assert word(STATUS) >= 3
    store(COMMAND, 4)
    settle()
    retired_before = len(retired_workers)
    select(0xB2, lambda: word(unavailable) == word(wanted) and not word(worker))
    assert len(retired_workers) == retired_before + 1
    assert word(workspace) == word(watchdog) == word(loaded) == 0
    dormant(worker_tcb)
    store(COMMAND, 3)
    settle()
    select(0xBA, lambda: word(workspace) and word(watchdog))
    assert word(workspace) and task_for(word(worker)) == worker_tcb
    assert task_for(word(watchdog)) == watchdog_tcb
    select(0xC0, lambda: not word(worker) and not word(watchdog))
    assert word(worker) == word(watchdog) == word(workspace) == word(loaded) == 0
    dormant(worker_tcb)
    dormant(watchdog_tcb)
    print("PASS: FT8 to CW to SSTV, stock SSTV softkeys, pool exhaustion, retry, and dormant stack release")


def main():
    blob = (BUILD / "FTX-1" / DISPLAY).read_bytes()
    image = bytearray(decode_display(blob, sfl_codec()))
    run(Board, StubDevice, image)


if __name__ == "__main__":
    main()
