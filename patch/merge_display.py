#!/usr/bin/env python
# merge_display.py — 无源码向 DISPLAY 固件打包新功能(FT8 项目)
#
# 流程: 解包后的 display.bin ← 注入 payload 到 0xFF 空洞 + 可选钩子补丁
#       → decode_sfl.py pack 重编码(该工具写的头 CRC 有 bug, 本脚本重算覆盖)
#       → 输出可经官方 microSD 更新流程刷写的 .SFL
#
# 用法: python -I merge_display.py [--payload stage1.bin@0x12c670] [--hook file off orig... new...] -o out.sfl
# 安全: 拒绝覆盖原厂 SFL; 注入前校验目标区全为 0xFF; 钩子补丁前校验原字节; 产出后做往返复验。

import argparse, hashlib, pathlib, struct, subprocess, sys, tempfile, zlib

PATCH_DIR = pathlib.Path(__file__).resolve().parent
if str(PATCH_DIR) not in sys.path:
    sys.path.insert(0, str(PATCH_DIR))
from sq9pd_apply import apply_sq9pd_display_payload

ROOT = PATCH_DIR.parent
DEC = ROOT / 'work/dec'
DISPLAY_DIR = DEC / 'display'          # decode_sfl.py extract 的目录
PACKER = ROOT / 'work/tools/ft710-internals/decode_sfl.py'
SFL_MAGIC = bytes.fromhex('8f93c635')
CRC_FIELD = 0x220                       # 8 字节 ASCII 大写 hex
HOLE1 = (0x12c66c, 0x12f14a)            # FUNC 菜单白色像素，仅重定向绘制后可用
FUNC_TILE_CALL = 0x38868
TAIL_TILE_VECTOR = 0x2c3040
DISPLAY_COPY_LIMIT = 0x2d0000           # supported image window ends at 0x606d0000

_STOCK_448B8 = (0x60177000, 0x600BB800, 0x602EE000, 0x60000000, 0x60232800)
_STOCK_44D40 = (0x60177000, 0x602EE000, 0x600BB800, 0x60232800, 0x60000000)

_JT_448B8 = {0x60177000: 'd8484460', 0x600BB800: 'e4484460', 0x602EE000: 'f4484460', 0x60000000: '00494460', 0x60232800: '08494460'}
_JT_44D40 = {0x60177000: '604d4460', 0x602EE000: '7c4d4460', 0x600BB800: '6c4d4460', 0x60232800: '904d4460', 0x60000000: '884d4460'}
_JT_44DA4 = {0x60177000: 'c84d4460', 0x600BB800: 'd04d4460', 0x602EE000: 'd84d4460', 0x60000000: 'e04d4460', 0x60232800: 'e84d4460'}


def _fb_table_patches(l3, l4_a, l4_b, l5):
    draw_map = (l3, l4_a, l4_b, l5, l5)
    snap_map = (l3, l4_b, l4_a, l5, l5)
    return (
        (0x448c4, ''.join(_JT_448B8[a] for a in _STOCK_448B8), ''.join(_JT_448B8[a] for a in draw_map)),
        (0x44d4c, ''.join(_JT_44D40[a] for a in _STOCK_44D40), ''.join(_JT_44D40[a] for a in snap_map)),
        (0x44db4, ''.join(_JT_44DA4[a] for a in _STOCK_448B8), ''.join(_JT_44DA4[a] for a in draw_map)),
    )


# Shared single-buffered L5 patches (skip L5 flip/memcpy in screenshot swap & BMP toast)
_L5_SINGLE_COMMON = (
    # FUN_60460cf0 (screenshot swap param!=0): skip L5 flip/memcpy
    (0x60d04, '040094e5', '7080bde8'),
    # FUN_604616ec (BMP screenshot): nop out bl 0x60443c1c temporary capture toast
    (0x61740, '3589ffeb', '0000a0e1'),
)
# Shared 3-FB (single-buffered L4 + L5) swap skip patches
_THREE_FB_SWAP_COMMON = (
    # FUN_60460b44 (swap_fn): return via pop {r4-r8, pc} after VDC5 L4/L5 latch & 0x200 check
    (0x60bd4, '0200a0e3', 'f081bde8'),
    *_L5_SINGLE_COMMON,
    # FUN_60460cf0 (screenshot swap param==0): skip L4 flip/DMA
    (0x60d94, '000094e5', '7080bde8'),
)

FB_PATCH_PRESETS = {
    # 3-FB Layout 2: L5=0x60000000, L4=0x60232800, L3=0x602EE000;
    # frees 0x600BB800..0x602327FF (1,500 KiB incl. 1 MiB aligned 0x60100000..0x601FFFFF).
    '3fb-l2': (
        *_fb_table_patches(0x602EE000, 0x60232800, 0x60232800, 0x60000000),
        *_THREE_FB_SWAP_COMMON,
    ),
    # 3-FB Layout 1: L5=0x60000000, L4=0x600BB800, L3=0x60177000;
    # frees contiguous 0x60232800..0x603A97FF (1,500 KiB).
    '3fb-l1': (
        *_fb_table_patches(0x60177000, 0x600BB800, 0x600BB800, 0x60000000),
        *_THREE_FB_SWAP_COMMON,
    ),
    # 4-FB (1+2+1): L5=0x60000000 (1-buf), L4=0x600BB800/0x60177000 (2-buf+DMA), L3=0x60232800 (1-buf);
    # frees contiguous 0x602EE000..0x603A97FF (750 KiB).
    '4fb': (
        *_fb_table_patches(0x60232800, 0x600BB800, 0x60177000, 0x60000000),
        # FUN_60460b44 (swap_fn): return pop {r4-r8, pc} at 0x60460c68 after L4 swap & DMA copy
        (0x60c68, '040094e5', 'f081bde8'),
        *_L5_SINGLE_COMMON,
    ),
    # 5-FB-FXP: stock dual-buffered L4 (0x600BB800/0x602EE000) + L3 (0x60177000) + single-buffered L5 (0x60000000);
    # when FXP hijacks fullscreen L5 (0x60000000), L3/L4/L6 pause and 0x60177000..0x603A97FF (2.25 MB) acts as FXP Arena.
    '5fb-fxp': (
        *_fb_table_patches(0x60177000, 0x600BB800, 0x602EE000, 0x60000000),
        (0x60c68, '040094e5', 'f081bde8'),
        *_L5_SINGLE_COMMON,
    ),
}
THREE_FB_PATCHES = FB_PATCH_PRESETS['3fb-l2']
THREE_FB_SQ9PD_PATCHES = (
    # sq9pd SWR exit clear (0x60492e88 Thumb): return pop {r4, r5, r7, pc} after clearing 0x60000000
    (0x92e96, '0548', 'b0bd'),
)

def crc_ascii(payload: bytes) -> bytes:
    return f'{zlib.crc32(payload + SFL_MAGIC) & 0xFFFFFFFF:08X}'.encode('ascii')

def apply_byte_patch(img: bytearray, off: int, orig: bytes, new: bytes, label: str) -> None:
    assert len(orig) == len(new), f'{label} 补丁长度不一致'
    cur = bytes(img[off:off + len(orig)])
    assert cur == orig, f'{label} {off:#x} 原字节不符: 期望 {orig.hex()} 实际 {cur.hex()}'
    img[off:off + len(orig)] = new

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--payload', default=None, help='payload.bin@fileoff')
    ap.add_argument('--s2', default=None, help='stage2.bin(镜像尾追加, 实验性: 需先验证加载机制)')
    ap.add_argument('--blob', action='append', default=[], help='off:file.bin(数据注入到镜像内 0xFF 空洞, 不改任何代码; 供 hook 跳转目标用)')
    ap.add_argument('--hook', action='append', default=[], help='off:orig_hex:new_hex (原字节校验+替换)')
    ap.add_argument('--no-sq9pd', action='store_true', help='跳过 sq9pd SWR/自定义按钮基础补丁')
    ap.add_argument('--three-fb', action='store_const', const='3fb-l2', dest='fb_layout',
                    help='启用 3 帧单缓冲 Layout-2 补丁 (等价于 --fb-layout 3fb-l2)')
    ap.add_argument('--fb-layout', choices=tuple(FB_PATCH_PRESETS), default=None,
                    help='选择显存缩减布局: 3fb-l2 (释放中间1.5M), 3fb-l1 (释放底部连续1.5M), 4fb (1+2+1保留L4双缓冲,释放750K), 5fb-fxp (保持双缓冲L4, 释放L5影子给FXP全屏劫持)')
    ap.add_argument('-o', '--out', required=True)
    args = ap.parse_args()

    img = bytearray((DISPLAY_DIR / 'display.bin').read_bytes())
    base_len = len(img)
    pristine = bytes(img)
    print(f'[*] 原像 {base_len} 字节  sha256 {hashlib.sha256(img).hexdigest()[:16]}...')

    # 0) 应用 sq9pd DISPLAY 基础补丁 (SWR SCAN + 自定义按钮框架)
    if not args.no_sq9pd:
        apply_sq9pd_display_payload(img)
        print(f'[+] 已应用 sq9pd DISPLAY 补丁  sha256 {hashlib.sha256(img).hexdigest()[:16]}...')

    # 1) payload 注入到空洞
    if args.payload:
        ppath, off = args.payload.split('@')
        off = int(off, 0)
        data = pathlib.Path(ppath).read_bytes()
        lo, hi = HOLE1
        assert lo <= off and off + len(data) <= hi, f'payload 越出空洞 [{lo:#x},{hi:#x})'
        payload_start, payload_end = off, off + len(data)
        hole = img[off:off + len(data)]
        assert all(b == 0xFF for b in hole), '目标区非全 0xFF, 拒绝注入(空洞定位可能失效)'
        img[off:off + len(data)] = data
        print(f'[+] payload {len(data)} 字节 @ {off:#x} (运行时 {0x60400000+off:#x})')

    # 1b) 数据注入到镜像内空洞(hook 载荷用; boot 搬运整个原厂窗口, 无尾追加风险)
    for bl in args.blob:
        off_s, fpath = bl.split(':', 1)
        off = int(off_s, 0)
        data = pathlib.Path(fpath).read_bytes()
        hole = img[off:off + len(data)]
        assert all(b == 0xFF for b in hole), f'blob {off:#x} 目标区非全 0xFF'
        img[off:off + len(data)] = data
        print(f'[+] blob {len(data)} 字节 @ {off:#x} (运行时 {0x60400000+off:#x})')

    # 2) Stage2 镜像尾追加(实验路径: 更新器/boot 是否跟随新长度未验证)
    if args.s2:
        s2 = pathlib.Path(args.s2).read_bytes()
        img += s2
        if len(img) > DISPLAY_COPY_LIMIT:
            ap.error(f'DISPLAY payload exceeds the stock boot copy limit {DISPLAY_COPY_LIMIT:#x}')
        print(f'[+] stage2 {len(s2)} 字节追加至镜像尾(总长 {len(img)}, 实验性)')

    # 3) 钩子补丁(先校验原字节)
    for h in args.hook:
        off_s, orig_s, new_s = h.split(':')
        off, orig, new = int(off_s, 0), bytes.fromhex(orig_s), bytes.fromhex(new_s)
        apply_byte_patch(img, off, orig, new, '钩子')
        print(f'[+] hook {off:#x}: {orig.hex()} -> {new.hex()}')

    # 3b) 可选显存缩减补丁(仅 --three-fb / --fb-layout 启用)
    if args.fb_layout:
        fb_patches = FB_PATCH_PRESETS[args.fb_layout] + (() if args.no_sq9pd else THREE_FB_SQ9PD_PATCHES)
        for off, orig_s, new_s in fb_patches:
            orig, new = bytes.fromhex(orig_s), bytes.fromhex(new_s)
            apply_byte_patch(img, off, orig, new, args.fb_layout)
        print(f'[+] 已应用 --fb-layout {args.fb_layout} 补丁 ({len(fb_patches)} 处)')

    if args.payload:
        call, = struct.unpack_from('<I', img, FUNC_TILE_CALL)
        displacement = ((call & 0xffffff) ^ 0x800000) - 0x800000
        target = FUNC_TILE_CALL + 8 + 4 * displacement
        in_tail = False
        if args.s2 and target == TAIL_TILE_VECTOR and target + 4 <= len(img):
            branch, = struct.unpack_from('<I', img, target)
            delta = ((branch & 0xffffff) ^ 0x800000) - 0x800000
            in_tail = branch >> 24 == 0xea and TAIL_TILE_VECTOR < target + 8 + 4 * delta < len(img)
        if call >> 24 != 0xeb or not (payload_start <= target < payload_end or in_tail):
            ap.error('FUNC tile pixels can only be reused with the stock draw call redirected to a payload entry')

    assert bytes(img) != pristine or not (args.payload or args.s2 or args.hook or args.fb_layout), '无任何改动?'

    # 4) 重封包(在临时目录副本上进行, 不污染 work/dec/display 原始解包)
    out = pathlib.Path(args.out).resolve()
    assert out != (ROOT / 'work/fw/FTX-1_DISPLAY_V0110.SFL').resolve(), '禁止覆盖原厂文件'
    env = dict(__import__('os').environ, PYTHONIOENCODING='utf-8')
    with tempfile.TemporaryDirectory() as workdir:
        wd = pathlib.Path(workdir)
        candidate = wd / 'candidate.sfl'
        for f in DISPLAY_DIR.iterdir():
            if f.is_file():
                (wd / f.name).write_bytes(f.read_bytes())
        # The stock extractor rstrips trailing 0x0D/0x0A from the ciphertext, so
        # an unlucky last byte silently shortens the round-trip by one. Pad the
        # image with harmless zeros and repack until the round-trip is exact.
        for attempt in range(4):
            if len(img) > DISPLAY_COPY_LIMIT:
                ap.error('SFL round-trip padding would exceed the stock DISPLAY boot copy limit')
            (wd / 'display.bin').write_bytes(bytes(img))
            r = subprocess.run([sys.executable, '-I', str(PACKER), 'pack', '--rebuild', str(wd), str(candidate)],
                               capture_output=True, text=True, env=env)
            if r.returncode:
                print(r.stdout, r.stderr); sys.exit('pack 失败')
            rr = subprocess.run([sys.executable, '-I', str(PACKER), 'extract', str(candidate), str(wd / 'verify')],
                                capture_output=True, text=True, env=env)
            if rr.returncode:
                print(rr.stdout, rr.stderr); sys.exit('复验解包失败')
            rb = (wd / 'verify' / 'display.bin').read_bytes()
            if rb == bytes(img):
                break
            if len(rb) < len(img) and len(img) - len(rb) <= 2:
                img += bytes(len(img) - len(rb))  # zero-pad and retry
                continue
            assert False, '往返不一致!'
        else:
            sys.exit('往返复验多次失败')
        # 工具写的头 CRC 有 bug(对 DISPLAY), 重算覆盖
        blob = bytearray(candidate.read_bytes())
        good = crc_ascii(bytes(blob[0x240:]))
        bad = bytes(blob[CRC_FIELD:CRC_FIELD + 8])
        blob[CRC_FIELD:CRC_FIELD + 8] = good
        out.write_bytes(bytes(blob))
        print(f'[*] 头 CRC 工具值 {bad.decode(errors="replace")} -> 正确值 {good.decode()} (crc32(载荷+8F93C635))')

        # 5) 往返复验已在上方重试循环内完成
    final = out.read_bytes()
    print(f'[OK] {out.name}: {len(final)} 字节  sha256 {hashlib.sha256(final).hexdigest()}')
    print('[OK] 往返复验通过')

if __name__ == '__main__':
    main()
